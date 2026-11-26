#ifndef GFL_HYBRID_CONFIG_H
#define GFL_HYBRID_CONFIG_H

#include "gfl_hybrid/types.h"

#include <string>
#include <vector>

namespace gfl {

struct PfConfig {
    PfMethod method = PfMethod::NewtonRaphson;
    double tol = 1e-12;
    int max_iters = 0; // 0 = solver default (50 NR/DampedNR, 2000 GS, 200 FDLF)
    double gs_accel = 1.25;
    bool enforce_q_limits = false;
    bool exact_jacobian = false; // false preserves legacy NR Block-4 form
    int max_backtrack = 12;
    bool lm_fallback = true;
    double v_base_kv_default = 230.0;
};

struct SolverConfig {
    double t_end_s = 10.0;
    double dt_s = 0.001;
    TsIntegrator integrator = TsIntegrator::Trapezoidal;
    double newton_tol = 1e-8;
    double newton_rtol = 0.0;
    int newton_max_iters = 50;
    bool jacobian_coloring = false;
    bool jacobian_verify = true;
    int jacobian_verify_every = 200;
    bool jacobian_reuse = false;
    int jacobian_max_reuse = 50;
    bool warm_start = false;
    bool robust = false;
    int max_backtrack = 7;
    int max_substeps = 8;
    bool kcl_project = false;
    bool branch_fd_safe = false;
    bool refresh_f0 = false;
    bool stop_on_failure = true;
    bool phase_rebase = false;
    // AdaptiveTrapezoidal parameters
    double adaptive_atol = 1e-6;
    double adaptive_rtol = 1e-4;
    double adaptive_dt_min_s = 1e-5;
    double adaptive_dt_max_s = 0.01;
    // Telemetry cadence
    int save_every_k_steps = 1;
    bool device_trace = true;
    bool severity_trace = false;
    bool numerical_trace = false;
    int omp_threads = 1;
};

struct ProtectionConfig {
    double uv_pu = -1.0;
    double uv_t_s = 0.10;
    double oc_pu = -1.0;
    double oc_delay_s = 0.05;
    bool oc_isolate = false;
    double us_pu = -1.0;
    double us_t_s = 0.20;
    double os_pu = -1.0;
    double os_t_s = 0.20;
    double fault_iso_v_pu = -1.0;
    double fault_iso_delay_s = 0.10;
};

struct QStopConfig {
    std::string mode = "band"; // "off" | "band" | "band_scr" | "improve"
    double df_hz = 0.5;
    double rocof_hz_s = 1.0;
    double vmin_pu = 0.90;
    double t_meas_s = 1.0;
    double t_dwell_s = 2.0;
};

struct ScrScreeningConfig {
    bool enabled = false;
    double scr_star = 3.0;
    int n_required = 0; // 0 = smallest feasible set
    bool record_scr_star = false;
};

struct SssaGateConfig {
    bool enabled = false;
    bool equilibrium_solve = true;
    bool continuation = true;
    double zeta_min = 0.05;
};

struct ReleaseConfig {
    bool enabled = true;
    double gamma_on = 0.65;
    double gamma_off = 0.35;
    double dwell_on_s = 0.10;
    double dwell_off_s = 1.00;
    double gfm_hold_s = 0.0;
    double commit_settle_s = 0.0;
    double settle_s = 0.0;
    double release_band_hz = 0.10;
};

struct RecloseGuardConfig {
    double dV_max_pu = 0.05;
    double df_max_hz = 0.5;
    double dtheta_max_deg = 10.0;
    double dwell_s = 0.5;
    bool p0_gate = true;
    double p0_window_s = 2.0;
    double p0_neg_hold_s = 0.0;
    std::string p0_mode = "recovery"; // "legacy" | "recovery"
    double p0_recover_hold_s = 0.05;
    double sg_reclose_p0_frac = 1.0;
    double load_restore_after_reclose_s = 10.0;
    bool guard_slip = false;
    double guard_slip_pu = 0.002;
    double guard_slip_dwell_s = 0.5;
    bool guard_df_droop = false;
    double nominal_band_hz = 0.5;
};

struct RedispatchConfig {
    bool enabled = true;
    std::string target_mode = "hybrid"; // "static" | "integral" | "hybrid"
    double delay_s = 2.0;
    double ramp_s = 30.0;
    double rate_pu_s = 0.02;
    double support_rate_pu_s = 0.5;
    double ki = 0.02;
    double deadband_hz = 0.05;
    double eps_pu = 0.01;
    double fband_hz = 0.10;
    double hold_s = 5.0;
    double timeout_s = 90.0;
    double margin_pu = 0.05;
    bool restore_schedule = true;
};

struct FreqRestoreConfig {
    bool gfm_enabled = false;
    bool gfm_additive = false;
    double gfm_ki = 0.02;
    double gfm_deadband_hz = 0.02;
    double gfm_max_trim_pu = 0.30;
    double gfm_rate_pu_s = 0.20;

    bool sg_enabled = true;
    double sg_ki = 0.02;
    double sg_deadband_hz = 0.02;
    double sg_max_trim_pu = 0.30;
    double sg_rate_pu_s = 0.20;
    bool derive_from_plant = false;
};

struct RecoveryRampsConfig {
    bool enabled = true;
    double q_return_s = 10.0;
    double sg_return_s = 10.0;
};

struct MethodConfig {
    std::string name = "adaptive_restoration"; // "fixed" | "instant" | "adaptive_restoration" | "external"
    GfmFamily gfm_family = GfmFamily::Coordinated;
    double trigger_t_s = 0.0; // <= 0 means trigger on first SG trip
    double transfer_tol = 1e-10;
    std::string selector_mode = "automatic"; // "automatic" | "manual_override" | "off" | "scr_search"
    std::vector<int> manual_gfm_set;
    std::string arm_mode = "none"; // "none" | "gra" | "either"
    std::string severity_mode = "weighted"; // "weighted" | "weighted_scr" | "legacy"
    double severity_weights[5] = {0.0, 0.35, 0.35, 0.15, 0.15};
    bool severity_weights_custom = false;
    std::string jf_mode = "band"; // "raw" | "band"
    double jf_band_hz = 0.5;
    double sev_df_hz = 0.50;
    double sev_hyst = 0.30;
    bool full_handback = true;
    double gfm_aw_gain = 0.0;

    QStopConfig qstop;
    ScrScreeningConfig scr_screening;
    SssaGateConfig sssa_gate;
    ReleaseConfig release;
    RecloseGuardConfig reclose_guard;
    RedispatchConfig redispatch;
    FreqRestoreConfig freq_restore;
    RecoveryRampsConfig recovery;
};

struct RatioStudyConfig {
    std::string mode = "continuous_uniform"; // "continuous_uniform" | "discrete_subsets"
    std::vector<double> shares_pct;
    std::vector<double> k_z_grid;
    double uniform_total_ibr_mva = 0.0;
    double event_t_s = 1.0;
    double first_swing_s = 3.0;
    double observe_s = 20.0;
    double dt_s = 0.0005;
    double zeta_target_pct = 5.0;
    double angle_limit_deg = 180.0;
    double service_coverage_min = 0.95;
    bool find_critical_scr = false;
    double k_z_bracket_min = 0.4;
    double k_z_bracket_max = 2.2;
    double scr_rel_tol = 0.01;
};

struct StudyConfig {
    int schema_version = 1;
    std::string study_id;
    std::string case_dir;
    PfConfig pf;
    SolverConfig solver;
    ProtectionConfig protection;
    MethodConfig method;
    std::vector<ScheduledEvent> events;
    RatioStudyConfig ratio_study;
};

} // namespace gfl

#endif // GFL_HYBRID_CONFIG_H
