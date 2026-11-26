#include "methods/adaptive_restoration/gra_angle_ref.h"

#include "observers/scr_screener.h"

#include <algorithm>
#include <vector>

namespace gfl::methods::adaptive {

void GraAngleRefCoordinator::reset(const engine::SimulationSession& session) {
    trip_seen_ = false;
    trigger_done_ = false;
    const auto& st = session.state();
    for (int on : st.sg_online) {
        if (!on) { trip_seen_ = true; break; }
    }
}

bool GraAngleRefCoordinator::pick_and_switch_initial_gfm(engine::SimulationSession& session,
                                                         const MethodConfig& mcfg,
                                                         const std::string& evidence,
                                                         double& commit_settle_until) {
    if (mcfg.selector_mode == "off") return false;
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    if (st.ibr_ref_owner >= 0) return false; // reference owner already locked

    const double t = st.t_s;
    std::vector<int> online_gfl;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (st.ibr_online[static_cast<size_t>(q)] && st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFL) {
            online_gfl.push_back(q);
        }
    }
    if (online_gfl.empty()) return false;

    std::vector<int> ordered_candidates;
    if (mcfg.selector_mode == "manual_override" && !mcfg.manual_gfm_set.empty()) {
        for (int idx : mcfg.manual_gfm_set) {
            if (std::find(online_gfl.begin(), online_gfl.end(), idx) != online_gfl.end()) {
                ordered_candidates.push_back(idx);
            }
        }
        for (int idx : online_gfl) {
            if (std::find(ordered_candidates.begin(), ordered_candidates.end(), idx) == ordered_candidates.end()) {
                ordered_candidates.push_back(idx);
            }
        }
    } else if (mcfg.selector_mode == "scr_search") {
        std::vector<double> v0(static_cast<size_t>(alloc.n_bus), 1.0);
        for (int b = 0; b < alloc.n_bus; ++b) v0[static_cast<size_t>(b)] = session.v0_mag(b);
        auto min_set = obs::find_min_scr_gfm_set(st.Ycur, alloc, v0, st.sg_online, st.ibr_online,
                                                 mcfg.scr_screening.scr_star,
                                                 mcfg.scr_screening.n_required, 0.10);
        for (int idx : min_set) {
            if (std::find(online_gfl.begin(), online_gfl.end(), idx) != online_gfl.end()) {
                ordered_candidates.push_back(idx);
            }
        }
        for (int idx : online_gfl) {
            if (std::find(ordered_candidates.begin(), ordered_candidates.end(), idx) == ordered_candidates.end()) {
                ordered_candidates.push_back(idx);
            }
        }
    } else {
        // Automatic selector default: ascending online GFL device index (per_device_index)
        ordered_candidates = online_gfl;
    }

    if (mcfg.sssa_gate.enabled) {
        int best_q = -1;
        double best_zeta = -1e300;
        for (int q : ordered_candidates) {
            std::vector<int> cand{q};
            const auto sssa = session.evaluate_candidate_sssa(
                cand, mcfg.sssa_gate.equilibrium_solve, mcfg.sssa_gate.continuation, mcfg.sssa_gate.zeta_min);
            if (sssa.valid && sssa.passed) {
                best_q = q;
                break;
            }
            if (sssa.valid && sssa.zeta_min > best_zeta) {
                best_zeta = sssa.zeta_min;
                best_q = q;
            }
        }
        if (best_q >= 0 && session.try_switch_ibr_mode(best_q, IbrMode::GFM, mcfg.transfer_tol, evidence, true) == OK) {
            if (mcfg.release.commit_settle_s > 0.0) {
                commit_settle_until = std::max(commit_settle_until, t + mcfg.release.commit_settle_s);
            }
            return true;
        }
        return false;
    }

    for (int q : ordered_candidates) {
        if (session.try_switch_ibr_mode(q, IbrMode::GFM, mcfg.transfer_tol, evidence, true) == OK) {
            if (mcfg.release.commit_settle_s > 0.0) {
                commit_settle_until = std::max(commit_settle_until, t + mcfg.release.commit_settle_s);
            }
            // Intentionally do not update last_up_commit_t (trip election does not consume up-line dwell)
            return true;
        }
    }
    return false;
}

bool GraAngleRefCoordinator::handle_trip_or_trigger(engine::SimulationSession& session,
                                                    const MethodConfig& mcfg,
                                                    const std::string& evidence,
                                                    bool from_trip_event,
                                                    double& commit_settle_until) {
    const auto& st = session.state();
    if (from_trip_event) {
        if (mcfg.trigger_t_s <= 0.0 && st.ibr_ref_owner < 0) {
            return pick_and_switch_initial_gfm(session, mcfg, evidence, commit_settle_until);
        }
        return false;
    }

    if (mcfg.trigger_t_s > 0.0 && !trigger_done_ && st.t_s + 1e-12 >= mcfg.trigger_t_s) {
        trigger_done_ = true;
        if (st.ibr_ref_owner < 0) {
            return pick_and_switch_initial_gfm(session, mcfg, evidence, commit_settle_until);
        }
    }
    return false;
}

bool GraAngleRefCoordinator::enforce_reference_loss_guard(engine::SimulationSession& session,
                                                          const MethodConfig& mcfg,
                                                          double& commit_settle_until) {
    if (!trip_seen_ || mcfg.selector_mode == "off") return false;
    const auto& st = session.state();
    int gra = 0;
    for (int on : st.sg_online) {
        if (on) { gra = 1; break; }
    }
    int n_gfm = 0;
    for (int q = 0; q < session.allocation().n_ibr; ++q) {
        if (st.ibr_online[static_cast<size_t>(q)] && st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) {
            ++n_gfm;
        }
    }
    if (n_gfm == 0 && gra == 0) {
        return pick_and_switch_initial_gfm(session, mcfg, "reference_loss_guard", commit_settle_until);
    }
    return false;
}

} // namespace gfl::methods::adaptive
