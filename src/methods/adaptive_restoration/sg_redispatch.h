#ifndef GFL_HYBRID_METHODS_ADAPTIVE_SG_REDISPATCH_H
#define GFL_HYBRID_METHODS_ADAPTIVE_SG_REDISPATCH_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <cmath>
#include <limits>
#include <vector>

namespace gfl::methods::adaptive {

enum class RdStatus : int {
    Idle = 0,
    Armed = 1,
    Active = 2,
    Full = 3,
    Assisted = 4,
    Aborted = 5
};

struct RdSgState {
    RdStatus status = RdStatus::Idle;
    double start = -1.0;
    double since = -1.0;
    double target = 0.0;
};

struct RdFleetState {
    double demand_f = 0.0;
    double pe_f = 0.0;
    double pe_last = std::numeric_limits<double>::quiet_NaN();
    double demand_last = std::numeric_limits<double>::quiet_NaN();
    double pe_start = std::numeric_limits<double>::quiet_NaN();
    double demand_start = std::numeric_limits<double>::quiet_NaN();
    double credit_pe_seen = 0.0;
    double credit_dem_seen = 0.0;
    double credit = 0.0;
    double target_total = 0.0;
    double cap_total = 0.0;
    double support_target = 0.0;
    double support_ref = 0.0;
    bool filtered = false;
    bool saturated = false;
    int parity = 0;
    bool active = false;
    double bad_run = 0.0;
};

class SgRedispatchCoordinator {
public:
    void init(int n_sg);
    void arm_all_online(const engine::SimulationSession& session, double t_next, double delay_s);
    void halt_busy();

    void step(engine::SimulationSession& session,
              const MethodConfig& mcfg,
              double h_s,
              bool load_restore_done);

    bool any_busy() const;
    bool all_full(int n_sg) const;
    bool release_allows_handback() const { return !any_busy(); }

private:
    std::vector<RdSgState> states_;
    RdFleetState fleet_;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_SG_REDISPATCH_H
