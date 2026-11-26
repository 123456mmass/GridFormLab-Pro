#ifndef GFL_HYBRID_ENGINE_DAE_INTEGRATOR_H
#define GFL_HYBRID_ENGINE_DAE_INTEGRATOR_H

#include "gfl_hybrid/config.h"
#include "devices/device_registry.h"
#include "engine/jacobian_workspace.h"
#include "engine/state_transaction.h"

#include <vector>

namespace gfl::engine {

struct StepSolveResult {
    bool converged = false;
    double dt_used_s = 0.0;
    double final_res_norm = 0.0;
    long long newton_iters = 0;
    long long resid_evals = 0;
    long long jac_evals = 0;
};

class DaeIntegrator {
public:
    void initialize(const dev::DeviceRuntimeAllocation& alloc,
                    const SolverConfig& cfg,
                    bool has_kundur6);

    // Advance st by one interval dt_s (or adaptive step capped at max_dt_s) using cfg.integrator.
    StepSolveResult advance_step(const dev::DeviceRuntimeAllocation& alloc,
                                 const SolverConfig& cfg,
                                 JacobianWorkspace& jws,
                                 EngineMutableState& st,
                                 double max_dt_s = -1.0);

    // Build residual vector for standalone solver testing / single-step solvers.
    StepSolveResult solve_single_interval(const dev::DeviceRuntimeAllocation& alloc,
                                          const SolverConfig& cfg,
                                          JacobianWorkspace& jws,
                                          EngineMutableState& st,
                                          TsIntegrator method,
                                          double h_step,
                                          bool allow_substeps);

private:
    enum class IntervalMode {
        Trapezoidal,
        TrBdf2Stage2,
        BackwardEuler,
        Bdf2,
        ImplicitMidpoint
    };

    bool solve_nonlinear_interval(const dev::DeviceRuntimeAllocation& alloc,
                                  const SolverConfig& cfg,
                                  JacobianWorkspace& jws,
                                  EngineMutableState& st,
                                  IntervalMode mode,
                                  double h_step,
                                  double trbdf_h,
                                  const std::vector<double>& x_start,
                                  const std::vector<double>& y_start,
                                  const std::vector<double>& f_start,
                                  const std::vector<double>& trbdf_start,
                                  const std::vector<IbrDualRegime>& frz,
                                  std::vector<double>& z_out,
                                  StepSolveResult& stats_out);

    void apply_phase_rebase(const dev::DeviceRuntimeAllocation& alloc,
                            EngineMutableState& st);

    int nx_ = 0;
    int ny_ = 0;
    int nz_ = 0;
    bool has_kundur6_ = false;
    std::vector<double> z_work_, rbase_, rtrial_, zt_, Jraw_, Jn_, rhs_;
    std::vector<int> piv_;
};

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_DAE_INTEGRATOR_H
