#ifndef GFL_HYBRID_METHODS_ADAPTIVE_FREQ_RESTORE_H
#define GFL_HYBRID_METHODS_ADAPTIVE_FREQ_RESTORE_H

#include "engine/simulation_session.h"
#include "gfl_hybrid/config.h"

#include <vector>

namespace gfl::methods::adaptive {

class FreqRestoreCoordinator {
public:
    void init(int n_sg, int n_ibr, double f0_hz);
    void on_discontinuity();

    void step(engine::SimulationSession& session,
              const MethodConfig& mcfg,
              double h_s,
              bool load_restore_done,
              bool rd_moving);

    double sg_trim(int sg_idx) const;

private:
    double f0_hz_ = 60.0;
    double sg_trim_total_ = 0.0;
    std::vector<double> sg_trim_pu_;
    double gfm_trim_pu_ = 0.0;
};

} // namespace gfl::methods::adaptive

#endif // GFL_HYBRID_METHODS_ADAPTIVE_FREQ_RESTORE_H
