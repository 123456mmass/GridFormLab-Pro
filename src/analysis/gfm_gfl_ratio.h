#ifndef GFL_HYBRID_ANALYSIS_GFM_GFL_RATIO_H
#define GFL_HYBRID_ANALYSIS_GFM_GFL_RATIO_H

#include "analysis/boundary_equilibrium.h"
#include "analysis/port_splitter.h"
#include "gfl_hybrid/config.h"
#include "network/network_model.h"

#include <string>
#include <vector>

namespace gfl::analysis {

struct RatioPointResult {
    std::string label;
    double rho_gfm_pct = 0.0;
    double k_z = 1.0;
    int n_gfm = 0;
    int n_gfl = 0;
    double gfm_mva_total = 0.0;
    double gfl_mva_total = 0.0;

    // M1 metrics (post-trip quotient SSSA & PCC SCR)
    bool m1_valid = false;
    bool m1_passed = false;
    double zeta_min_pct = -100.0;
    double re_max = 0.0;
    double f_crit_hz = 0.0;
    double scr_min_gfl = -1.0;
    double scr_mean_gfl = -1.0;
    double m1_max_residual = 0.0;
    std::string m1_fail_reason;

    // M2 metrics (separate fixed-mode first-swing transient)
    bool m2_ran = false;
    bool m2_converged = false;
    bool m2_passed = false;
    double dtheta_first_swing_deg = 0.0;
    double dtheta_observe_deg = 0.0;
    double service_coverage = 0.0;
    double last_accepted_t_s = 0.0;
    double v_min_pu = 1.0;
    double j_gfm_peak = 0.0;
};

struct CriticalScrBracket {
    double rho_gfm_pct = 0.0;
    bool found_m1_boundary = false;
    double m1_crit_k_z = -1.0;
    double m1_crit_scr_min = -1.0;
    bool found_m2_boundary = false;
    double m2_crit_k_z = -1.0;
    double m2_crit_scr_min = -1.0;
};

struct RatioStudyReport {
    std::vector<RatioPointResult> points;
    std::vector<CriticalScrBracket> critical_scr;
};

// Runs M1 SSSA + optional M2 transient on a single (rho_gfm_pct, k_z) operating point.
RatioPointResult evaluate_fixed_share_point(const net::NetworkModel& base_net,
                                            const dev::CaseDevices& base_devs,
                                            const StudyConfig& study_cfg,
                                            double rho_gfm_pct,
                                            double k_z,
                                            bool run_m2_transient,
                                            int trip_sg_idx = 0);

// Runs permanent GFM:GFL sweep (continuous_uniform / discrete_subsets + optional critical SCR bisection).
bool run_gfm_gfl_ratio_study(const net::NetworkModel& base_net,
                             const dev::CaseDevices& base_devs,
                             const StudyConfig& study_cfg,
                             const std::string& out_dir,
                             RatioStudyReport& report_out,
                             std::string& err_out);

bool write_ratio_report_files(const std::string& out_dir,
                              const RatioStudyReport& report,
                              std::string& err_out);

} // namespace gfl::analysis

#endif // GFL_HYBRID_ANALYSIS_GFM_GFL_RATIO_H
