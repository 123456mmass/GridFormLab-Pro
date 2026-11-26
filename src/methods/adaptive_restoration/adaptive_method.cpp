#include "methods/adaptive_restoration/adaptive_method.h"

namespace gfl::methods {

AdaptiveRestorationMethod::AdaptiveRestorationMethod(const MethodConfig& cfg,
                                                     engine::SimulationSession* session)
    : cfg_(cfg), session_(session) {}

void AdaptiveRestorationMethod::on_init(const SystemSnapshotView& view) {
    last_t_s_ = view.t_s;
    last_up_commit_t_ = -1.0;
    commit_settle_until_ = -1.0;

    const int n_sg = static_cast<int>(view.sgs.size());
    const int n_ibr = static_cast<int>(view.ibrs.size());
    const double f0 = session_ ? session_->network().f_base_hz : 60.0;

    if (session_) gra_.reset(*session_);
    recruiter_.init(n_ibr);
    release_.init(n_ibr);
    guard_.init(n_sg);
    redispatch_.init(n_sg);
    freq_restore_.init(n_sg, n_ibr, f0);
    recovery_.init(n_sg, n_ibr);
}

void AdaptiveRestorationMethod::on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) {
    if (!session_) return;

    auto resolve_sg_idx = [&]() -> int {
        int sg_idx = ev.device_index;
        if (sg_idx < 0 || sg_idx >= static_cast<int>(view.sgs.size())) {
            sg_idx = -1;
            for (const auto& sg : view.sgs) {
                if ((!ev.device_id.empty() && sg.id == ev.device_id) ||
                    (ev.bus_ext > 0 && sg.bus_ext == ev.bus_ext)) {
                    sg_idx = sg.index;
                    break;
                }
            }
        }
        return sg_idx;
    };

    if (ev.kind == EventKind::SgTrip) {
        const int sd = resolve_sg_idx();
        if (sd >= 0) guard_.on_sg_trip(sd);
        redispatch_.halt_busy();
        gra_.mark_trip_seen();
        gra_.handle_trip_or_trigger(*session_, cfg_, "sg_trip_transaction", true, commit_settle_until_);
    } else if (ev.kind == EventKind::SgClose) {
        const int sg_idx = resolve_sg_idx();
        if (sg_idx >= 0) guard_.arm_sg_close(sg_idx, view.t_s);
    } else if (ev.kind == EventKind::BusLoadRestore) {
        guard_.on_load_restored();
    } else if (ev.kind == EventKind::BusFault || ev.kind == EventKind::BranchOpen ||
               ev.kind == EventKind::BranchClose) {
        freq_restore_.on_discontinuity();
    }
}

void AdaptiveRestorationMethod::on_step_decision(const SystemSnapshotView& view, ControlActionQueue&) {
    if (!session_) return;
    const double h_s = view.dt_s;
    last_t_s_ = view.t_s;

    // 1. Synchronism-check guard, breaker closing, post-close P0 gate, and load restore scheduling
    int first_accept_sg = -1;
    int p0_rej_sg = -1;
    guard_.step(*session_, cfg_, h_s, first_accept_sg, p0_rej_sg);
    if (p0_rej_sg >= 0) {
        redispatch_.halt_busy();
    }
    if (first_accept_sg >= 0 && cfg_.redispatch.enabled) {
        redispatch_.arm_all_online(*session_, view.t_s + h_s, cfg_.redispatch.delay_s);
        session_->mutable_freq_obs().mark_discontinuity(-1);
    }

    // 2. SG redispatch ramp / integral target tracking
    redispatch_.step(*session_, cfg_, h_s, guard_.load_restore_done());

    // Refresh quality & causal severity after guard & redispatch (matching legacy managed_step cadence)
    session_->refresh_quality_and_severity();

    // 3. Timed trigger / reference-loss guard
    if (cfg_.trigger_t_s > 0.0) {
        gra_.handle_trip_or_trigger(*session_, cfg_, "trigger_elect", false, commit_settle_until_);
    }
    gra_.enforce_reference_loss_guard(*session_, cfg_, commit_settle_until_);

    // 4. Downward severity dwell tracking + upward recruitment or downward release
    release_.update_down_dwell(*session_, cfg_);
    const bool pending_restore = guard_.any_p0_pending(session_->state()) || redispatch_.any_busy();
    const bool up_active = recruiter_.update_and_maybe_recruit(
        *session_, cfg_, pending_restore, last_up_commit_t_, commit_settle_until_);
    if (!up_active) {
        guard_.maybe_open_calm_window(*session_, cfg_, redispatch_.any_busy(), release_.sev_dn_since());
        bool rw = guard_.release_window();
        release_.maybe_release(*session_, cfg_, rw, pending_restore,
                               last_up_commit_t_, guard_.t_close_edge());
        if (!rw) guard_.close_release_window();
    }

    // 5. Recovery ramps & secondary frequency restoration
    const bool fleet_back = guard_.fleet_back(session_->state());
    const bool rd_full = fleet_back && redispatch_.all_full(session_->allocation().n_sg);
    recovery_.step(*session_, cfg_, h_s, fleet_back, rd_full);
    freq_restore_.step(*session_, cfg_, h_s, guard_.load_restore_done(), redispatch_.any_busy());
}

void AdaptiveRestorationMethod::on_finish(const SystemSnapshotView&) {
    if (!session_) return;
    guard_.write_guard_json(session_->out_dir());
    recovery_.write_recovery_json(session_->out_dir(), *session_);
}

} // namespace gfl::methods
