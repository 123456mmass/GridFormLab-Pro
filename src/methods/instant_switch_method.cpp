#include "methods/instant_switch_method.h"

#include <algorithm>

namespace gfl::methods {

InstantSwitchMethod::InstantSwitchMethod(const MethodConfig& cfg) : cfg_(cfg) {}

void InstantSwitchMethod::on_init(const SystemSnapshotView&) {
    armed_ = (cfg_.trigger_t_s > 0.0);
    triggered_ = false;
}

void InstantSwitchMethod::on_event(const ScheduledEvent& ev, const SystemSnapshotView&) {
    if (!triggered_ && cfg_.trigger_t_s <= 0.0 && ev.kind == EventKind::SgTrip) {
        armed_ = true;
    }
}

void InstantSwitchMethod::on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) {
    if (triggered_ || !armed_) return;
    if (cfg_.trigger_t_s > 0.0 && view.t_s + 1e-12 < cfg_.trigger_t_s) return;

    triggered_ = true;
    auto has_in_manual = [&](int idx) -> bool {
        if (cfg_.manual_gfm_set.empty()) return true;
        return std::find(cfg_.manual_gfm_set.begin(), cfg_.manual_gfm_set.end(), idx) != cfg_.manual_gfm_set.end();
    };
    for (const auto& ibr : view.ibrs) {
        if (ibr.online && ibr.mode == IbrMode::GFL && has_in_manual(ibr.index)) {
            actions.mode_transfers.push_back({ibr.index, IbrMode::GFM, cfg_.transfer_tol, "instant_switch"});
        }
    }
}

} // namespace gfl::methods
