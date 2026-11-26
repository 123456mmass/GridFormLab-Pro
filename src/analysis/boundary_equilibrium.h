#ifndef GFL_HYBRID_ANALYSIS_BOUNDARY_EQUILIBRIUM_H
#define GFL_HYBRID_ANALYSIS_BOUNDARY_EQUILIBRIUM_H

#include "devices/device_registry.h"
#include "gfl_hybrid/config.h"
#include "network/network_model.h"
#include "observers/sssa_analyzer.h"

#include <string>

namespace gfl::analysis {

struct BoundarySssaOutcome {
    bool pf_ok = false;
    bool equilibrium_found = false;
    bool interior_smooth = false;
    bool sssa_valid = false;
    bool m1_passed = false;

    double nu_rad_s = 0.0;
    double df_hz = 0.0;
    double zeta_min_pct = -100.0;
    double re_max = 0.0;
    double f_crit_hz = 0.0;
    double max_residual = 0.0;
    double scr_min_gfl = -1.0;
    double scr_mean_gfl = -1.0;
    double k_z = 1.0;
    std::string fail_reason;
};

// Scales network branch series impedances by k_Z while keeping topology & PF setpoints intact.
net::NetworkModel scale_network_branches_kz(const net::NetworkModel& base_net, double k_z);

// Evaluates M1 post-trip rotational equilibrium + quotient SSSA damping + post-trip PCC SCR
// for a materialized CaseDevices configuration after tripping `trip_sg_idx`.
BoundarySssaOutcome evaluate_post_trip_boundary_sssa(const net::NetworkModel& base_net,
                                                     const dev::CaseDevices& devs,
                                                     const PfConfig& pf_cfg,
                                                     double k_z,
                                                     int trip_sg_idx,
                                                     double zeta_target_pct,
                                                     double scr_star = 3.0);

} // namespace gfl::analysis

#endif // GFL_HYBRID_ANALYSIS_BOUNDARY_EQUILIBRIUM_H
