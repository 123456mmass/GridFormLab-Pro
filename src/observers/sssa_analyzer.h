#ifndef GFL_HYBRID_OBSERVERS_SSSA_ANALYZER_H
#define GFL_HYBRID_OBSERVERS_SSSA_ANALYZER_H

#include "devices/device_registry.h"

#include <functional>
#include <vector>

namespace gfl::obs {

struct SssaResult {
    bool valid = false;
    bool passed = false;
    double zeta_min = -1.0;
    double re_max = 0.0;
    double f_min_hz = 0.0;
    double f_crit_hz = 0.0;
    double zeta_crit = 0.0;
    int n_mode = 0;
    int n_neg = 0;
    std::string fail_reason;
};

struct StateMatrixExport {
    bool valid = false;
    int nx = 0;
    double df_equil_hz = 0.0;
    double equil_max_residual = 0.0;
    std::vector<double> ass_col_major;
    std::vector<std::string> state_labels;
    std::vector<std::string> device_tags;
    std::vector<int> is_angle_state;
    std::vector<double> rotational_gauge;
    std::string fail_reason;
};

using ResidualFn = std::function<bool(const std::vector<double>& x,
                                      const std::vector<double>& y,
                                      const std::vector<double>* u_ibr_override,
                                      std::vector<double>& f_out,
                                      std::vector<double>& g_out)>;

// Export full Schur-reduced state matrix A_ss, state labels, device tags, and rotational gauge for modal/participation analysis.
StateMatrixExport export_configuration_state_matrix(
    const dev::DeviceRuntimeAllocation& alloc,
    const std::vector<double>& x_in,
    const std::vector<double>& y_in,
    const std::vector<int>& sg_online,
    const std::vector<int>& ibr_online,
    const std::vector<IbrMode>& ibr_mode,
    const std::vector<double>& u_live,
    const ResidualFn& eval_fg,
    bool solve_equilibrium,
    bool continuation);

// Compute Schur-reduced state matrix A_ss = Fx - Fy * Gy^-1 * Gx from column-major J = [Fx Fy; Gx Gy].
bool schur_reduce_dae(const std::vector<double>& J_col_major,
                      int nx, int ny,
                      std::vector<double>& ass_col_major);

// Compute eigenvalues & damping metrics of column-major A_ss, optionally quotient-reducing a gauge vector.
bool analyze_state_matrix(const std::vector<double>& ass_col_major,
                          int n,
                          const std::vector<double>* rotational_gauge,
                          double zeta_min_target,
                          SssaResult& out);

// Solve equilibrium (with optional homotopy continuation) & evaluate post-commit small-signal damping.
SssaResult evaluate_configuration_sssa(
    const dev::DeviceRuntimeAllocation& alloc,
    const std::vector<double>& x_in,
    const std::vector<double>& y_in,
    const std::vector<int>& sg_online,
    const std::vector<int>& ibr_online,
    const std::vector<IbrMode>& ibr_mode,
    const std::vector<double>& u_live,
    const ResidualFn& eval_fg,
    bool solve_equilibrium,
    bool continuation,
    double zeta_min_target);

} // namespace gfl::obs

#endif // GFL_HYBRID_OBSERVERS_SSSA_ANALYZER_H
