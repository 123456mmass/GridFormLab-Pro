#ifndef GFL_HYBRID_METHODS_ADAPTIVE_SEVERITY_RELEASE_H
#define GFL_HYBRID_METHODS_ADAPTIVE_SEVERITY_RELEASE_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <vector>

namespace gfl::methods::adaptive {

class SeverityReleaseCoordinator {
public:
    void init(int n_ibr);

    void update_down_dwell(const engine::SimulationSession& session, const MethodConfig& mcfg);

    bool maybe_release(engine::SimulationSession& session,
                       const MethodConfig& mcfg,
                       bool& release_window,
                       bool handback_pending,
                       double last_up_commit_t,
                       double t_close_edge);

    bool sg_in_island_of(int ibr_idx, const engine::SimulationSession& session) const;
    const std::vector<double>& sev_dn_since() const { return sev_dn_since_; }
    double last_release_t() const { return last_release_t_; }

private:
    std::vector<double> sev_dn_since_;
    double last_release_t_ = -1e30;
    double fr_ok_since_ = -1.0;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_SEVERITY_RELEASE_H
