#ifndef GFL_HYBRID_METHODS_ADAPTIVE_GRA_ANGLE_REF_H
#define GFL_HYBRID_METHODS_ADAPTIVE_GRA_ANGLE_REF_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <string>

namespace gfl::methods::adaptive {

class GraAngleRefCoordinator {
public:
    void reset(const engine::SimulationSession& session);

    bool handle_trip_or_trigger(engine::SimulationSession& session,
                                const MethodConfig& mcfg,
                                const std::string& evidence,
                                bool from_trip_event,
                                double& commit_settle_until);

    bool enforce_reference_loss_guard(engine::SimulationSession& session,
                                      const MethodConfig& mcfg,
                                      double& commit_settle_until);

    bool trip_seen() const { return trip_seen_; }
    void mark_trip_seen() { trip_seen_ = true; }

private:
    bool pick_and_switch_initial_gfm(engine::SimulationSession& session,
                                     const MethodConfig& mcfg,
                                     const std::string& evidence,
                                     double& commit_settle_until);

    bool trip_seen_ = false;
    bool trigger_done_ = false;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_GRA_ANGLE_REF_H
