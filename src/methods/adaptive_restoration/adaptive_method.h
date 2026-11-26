#ifndef GFL_HYBRID_METHODS_ADAPTIVE_METHOD_H
#define GFL_HYBRID_METHODS_ADAPTIVE_METHOD_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"
#include "gfl_hybrid/method_interface.h"
#include "methods/adaptive_restoration/freq_restore.h"
#include "methods/adaptive_restoration/gra_angle_ref.h"
#include "methods/adaptive_restoration/recovery_ramps.h"
#include "methods/adaptive_restoration/scr_recruiter.h"
#include "methods/adaptive_restoration/severity_release.h"
#include "methods/adaptive_restoration/sg_redispatch.h"
#include "methods/adaptive_restoration/sync_guard_reclose.h"

#include <string>

namespace gfl::methods {

class AdaptiveRestorationMethod final : public IMethod {
public:
    AdaptiveRestorationMethod(const MethodConfig& cfg, engine::SimulationSession* session = nullptr);

    void bind_session(engine::SimulationSession* session) { session_ = session; }

    const std::string& name() const override { return name_; }
    bool manages_quality_refresh() const override { return true; }
    void on_init(const SystemSnapshotView& view) override;
    void on_event(const ScheduledEvent& ev, const SystemSnapshotView& view) override;
    void on_step_decision(const SystemSnapshotView& view, ControlActionQueue& actions) override;
    void on_finish(const SystemSnapshotView& view) override;

private:
    std::string name_ = "adaptive_restoration";
    MethodConfig cfg_;
    engine::SimulationSession* session_ = nullptr;

    adaptive::GraAngleRefCoordinator gra_;
    adaptive::ScrRecruiter recruiter_;
    adaptive::SeverityReleaseCoordinator release_;
    adaptive::SyncGuardReclose guard_;
    adaptive::SgRedispatchCoordinator redispatch_;
    adaptive::FreqRestoreCoordinator freq_restore_;
    adaptive::RecoveryRampsCoordinator recovery_;

    double last_t_s_ = 0.0;
    double last_up_commit_t_ = -1.0;
    double commit_settle_until_ = -1.0;
};

} // namespace gfl::methods

#endif // GFL_HYBRID_METHODS_ADAPTIVE_METHOD_H
