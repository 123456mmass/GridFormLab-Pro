#ifndef GFL_HYBRID_METHODS_ADAPTIVE_RECOVERY_RAMPS_H
#define GFL_HYBRID_METHODS_ADAPTIVE_RECOVERY_RAMPS_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <string>

namespace gfl::methods::adaptive {

class RecoveryRampsCoordinator {
public:
    void init(int n_sg, int n_ibr);

    void step(engine::SimulationSession& session,
              const MethodConfig& mcfg,
              double h_s,
              bool fleet_back,
              bool rd_full);

    bool q_completed() const { return q_done_; }
    bool sg_completed() const { return sg_done_; }
    bool write_recovery_json(const std::string& out_dir, const engine::SimulationSession& session) const;

private:
    double q_elapsed_ = 0.0;
    double sg_elapsed_ = 0.0;
    double q_start_t_ = -1.0;
    double q_done_t_ = -1.0;
    double sg_start_t_ = -1.0;
    double sg_done_t_ = -1.0;
    bool q_done_ = false;
    bool sg_done_ = false;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_RECOVERY_RAMPS_H
