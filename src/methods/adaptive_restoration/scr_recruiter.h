#ifndef GFL_HYBRID_METHODS_ADAPTIVE_SCR_RECRUITER_H
#define GFL_HYBRID_METHODS_ADAPTIVE_SCR_RECRUITER_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <vector>

namespace gfl::methods::adaptive {

class ScrRecruiter {
public:
    void init(int n_ibr);

    // Evaluates up-line arming and switches at most one IBR GFL -> GFM per cadence step.
    // Returns true whenever the up-line condition (`up`) is active this step.
    bool update_and_maybe_recruit(engine::SimulationSession& session,
                                  const MethodConfig& mcfg,
                                  bool pending_restore,
                                  double& last_up_commit_t,
                                  double& commit_settle_until);

private:
    std::vector<double> sev_on_since_;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_SCR_RECRUITER_H
