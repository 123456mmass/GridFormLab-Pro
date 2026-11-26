#ifndef GFL_HYBRID_ENGINE_JACOBIAN_WORKSPACE_H
#define GFL_HYBRID_ENGINE_JACOBIAN_WORKSPACE_H

#include "gfl_hybrid/config.h"
#include "devices/device_registry.h"
#include "engine/state_transaction.h"
#include "math/fd_coloring.h"

#include <complex>
#include <vector>

namespace gfl::engine {

// Per-thread scratch for thread-safe OpenMP residual evaluations.
struct EvalScratch {
    std::vector<double> xa;
    std::vector<double> ya;
    std::vector<double> f1;
    std::vector<double> g1;
    std::vector<double> zp;
    std::vector<double> rr2;
    std::vector<std::complex<double>> Vc;
    std::vector<std::complex<double>> Ibus;
    int ff_bad = 0;
    int failed_sg = -1;
    int failed_ibr = -1;

    void resize(int nx_dyn, int n_bus);
};

class JacobianWorkspace {
public:
    void initialize(const dev::DeviceRuntimeAllocation& alloc,
                    const std::vector<std::complex<double>>& ynet,
                    const SolverConfig& cfg,
                    bool coordinated_ref_possible);

    // Evaluate continuous ODE RHS f(x, y) into f_out[nx_dyn]. Sets scratch.ff_bad on domain error.
    void eval_f(EvalScratch& sc,
                const dev::DeviceRuntimeAllocation& alloc,
                const EngineMutableState& st,
                const double* xx,
                const double* yy,
                const std::vector<IbrDualRegime>& frz,
                double* f_out) const;

    // Evaluate algebraic KCL mismatch g(x, y) = Ycur * V - Ibus into g_out[2*n_bus].
    void eval_g(EvalScratch& sc,
                const dev::DeviceRuntimeAllocation& alloc,
                const EngineMutableState& st,
                const double* xx,
                const double* yy,
                double* g_out) const;

    // Solve algebraic network KCL equations g(xs, y) = 0 with fixed x via Newton FD (exact right-KCL re-solve).
    bool kcl_resolve(const dev::DeviceRuntimeAllocation& alloc,
                     const EngineMutableState& st,
                     std::vector<double>& y_inout,
                     double tol,
                     double* gmax_out = nullptr);

    // Exact linear solve step for KCL projection g(xs, y) when x is fixed.
    bool project_kcl(const dev::DeviceRuntimeAllocation& alloc,
                     const EngineMutableState& st,
                     std::vector<double>& z_inout,
                     EvalScratch& sc);

    // Update limiter freeze vector from current state (or unfrozen).
    bool capture_ibr_regimes(const dev::DeviceRuntimeAllocation& alloc,
                             const EngineMutableState& st,
                             std::vector<IbrDualRegime>& frz_out) const;

    // Checks if a FD perturbation trial crossed an angle branch cut for Kundur6 SGs.
    int sg_fd_branch_crossing(const dev::DeviceRuntimeAllocation& alloc,
                              const EngineMutableState& st,
                              const std::vector<double>& base,
                              const std::vector<double>& trial) const;

    // Build full system Jacobian J (col-major, nz x nz) around (z, rbase) using colored or dense FD.
    template <class ResidualCallable>
    bool assemble_jacobian(const dev::DeviceRuntimeAllocation& alloc,
                           const EngineMutableState& st,
                           const SolverConfig& cfg,
                           bool has_kundur6,
                           const std::vector<double>& z,
                           const std::vector<double>& rbase,
                           ResidualCallable&& eval_resid,
                           std::vector<double>& J_out,
                           long long& resid_evals_out);

    void invalidate_pattern() { j_event_probe_ = true; }
    bool pattern_ready() const { return j_pattern_ready_; }
    long long max_entries_differ() const { return j_max_entries_differ_; }
    double max_abs_diff() const { return j_max_abs_diff_; }

    std::vector<EvalScratch>& thread_scratches() { return thr_scratch_; }
    EvalScratch& main_scratch() { return thr_scratch_[0]; }

private:
    int nx_ = 0;
    int ny_ = 0;
    int nz_ = 0;
    math::FdColoring coloring_;
    bool j_pattern_ready_ = false;
    bool j_event_probe_ = true;
    int j_since_verify_ = 0;
    long long j_max_entries_differ_ = 0;
    double j_max_abs_diff_ = 0.0;
    std::vector<EvalScratch> thr_scratch_;
    std::vector<double> Jcmp_;
};

} // namespace gfl::engine

// Template implementation included cleanly for all DAE residual adapters
#include "math/linalg.h"
#include <algorithm>
#include <cmath>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace gfl::engine {

namespace {
inline double wrap_angle_pi_fd(double angle) {
    double r = std::fmod(angle + 3.14159265358979323846, 6.28318530717958647693);
    if (r < 0.0) r += 6.28318530717958647693;
    return r - 3.14159265358979323846;
}

inline bool same_angle_branch_fd(double base_angle, double trial_angle) {
    const double base = wrap_angle_pi_fd(base_angle);
    const double trial = wrap_angle_pi_fd(trial_angle);
    return std::isfinite(base) && std::isfinite(trial) &&
           std::fabs(trial - base) < 3.14159265358979323846;
}
} // namespace

template <class ResidualCallable>
bool JacobianWorkspace::assemble_jacobian(const dev::DeviceRuntimeAllocation& alloc,
                                          const EngineMutableState& st,
                                          const SolverConfig& cfg,
                                          bool has_kundur6,
                                          const std::vector<double>& z,
                                          const std::vector<double>& rbase,
                                          ResidualCallable&& eval_resid,
                                          std::vector<double>& J_out,
                                          long long& resid_evals_out) {
    constexpr double kEps = 3e-6;
    constexpr double kEpsProbe = 1e-4;
    const bool use_safe_probe = cfg.robust || has_kundur6 || cfg.branch_fd_safe;

    auto probe_col = [&](EvalScratch& sc, int col, double magnitude,
                         double& signed_step, int& evals) -> bool {
        evals = 1;
        if (!use_safe_probe) {
            sc.zp = z;
            sc.zp[static_cast<size_t>(col)] += magnitude;
            eval_resid(sc, sc.zp, sc.rr2);
            signed_step = magnitude;
            return true;
        }
        evals = 0;
        double mag = magnitude;
        for (int shrink = 0; shrink < 8; ++shrink) {
            for (int side = 0; side < 2; ++side) {
                signed_step = (side == 0) ? mag : -mag;
                sc.zp = z;
                sc.zp[static_cast<size_t>(col)] += signed_step;
                if (sc.zp[static_cast<size_t>(col)] == z[static_cast<size_t>(col)]) continue;
                ++evals;
                eval_resid(sc, sc.zp, sc.rr2);
                if (sc.ff_bad) continue;
                bool finite = true;
                for (double v : sc.rr2) {
                    if (!std::isfinite(v)) { finite = false; break; }
                }
                if (!finite) continue;
                if ((has_kundur6 || cfg.branch_fd_safe) &&
                    sg_fd_branch_crossing(alloc, st, z, sc.zp) >= 0) {
                    continue;
                }
                return true;
            }
            mag *= 0.5;
        }
        return false;
    };

    const bool jcolor_on = cfg.jacobian_coloring;
    const bool j_establish = jcolor_on && (!j_pattern_ready_ || j_event_probe_);
    const bool j_verify_now = jcolor_on && cfg.jacobian_verify && !j_establish &&
                              (j_since_verify_ >= std::max(1, cfg.jacobian_verify_every));

    J_out.assign(static_cast<size_t>(nz_) * nz_, 0.0);
    auto& s0 = thr_scratch_[0];

    if (j_establish) {
        for (int j = 0; j < nz_; ++j) {
            double step = kEps;
            int evs = 0;
            if (!probe_col(s0, j, kEps, step, evs)) return false;
            resid_evals_out += evs;
            for (int i = 0; i < nz_; ++i) {
                const double v = (s0.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / step;
                J_out[static_cast<size_t>(j) * nz_ + i] = v;
                if (v != 0.0) coloring_.mark(j, i);
            }
        }
        for (int j = 0; j < nz_; ++j) {
            double step = kEpsProbe;
            int evs = 0;
            if (!probe_col(s0, j, kEpsProbe, step, evs)) return false;
            resid_evals_out += evs;
            for (int i = 0; i < nz_; ++i) {
                if (s0.rr2[static_cast<size_t>(i)] != rbase[static_cast<size_t>(i)]) {
                    coloring_.mark(j, i);
                }
            }
        }
        coloring_.build_colors();
        j_pattern_ready_ = true;
        j_event_probe_ = false;
        j_since_verify_ = 0;
        return true;
    }

    if (j_verify_now) {
        for (int j = 0; j < nz_; ++j) {
            double step = kEps;
            int evs = 0;
            if (!probe_col(s0, j, kEps, step, evs)) return false;
            resid_evals_out += evs;
            for (int i = 0; i < nz_; ++i) {
                J_out[static_cast<size_t>(j) * nz_ + i] =
                    (s0.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / step;
            }
        }
        Jcmp_.assign(static_cast<size_t>(nz_) * nz_, 0.0);
        for (size_t cci = 0; cci < coloring_.color_cols.size(); ++cci) {
            const auto& cc = coloring_.color_cols[cci];
            s0.zp = z;
            for (int j : cc) s0.zp[static_cast<size_t>(j)] += kEps;
            eval_resid(s0, s0.zp, s0.rr2);
            ++resid_evals_out;
            if (s0.ff_bad || ((has_kundur6 || cfg.branch_fd_safe) &&
                              sg_fd_branch_crossing(alloc, st, z, s0.zp) >= 0)) {
                for (int j : cc) {
                    for (int i = 0; i < nz_; ++i) {
                        Jcmp_[static_cast<size_t>(j) * nz_ + i] = J_out[static_cast<size_t>(j) * nz_ + i];
                    }
                }
                continue;
            }
            for (int j : cc) {
                for (int i : coloring_.col_rows[static_cast<size_t>(j)]) {
                    Jcmp_[static_cast<size_t>(j) * nz_ + i] =
                        (s0.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / kEps;
                }
            }
        }
        long long nd = 0;
        double mad = 0.0;
        for (int idx = 0; idx < nz_ * nz_; ++idx) {
            if (Jcmp_[static_cast<size_t>(idx)] != J_out[static_cast<size_t>(idx)]) {
                ++nd;
                mad = std::max(mad, std::fabs(Jcmp_[static_cast<size_t>(idx)] - J_out[static_cast<size_t>(idx)]));
            }
        }
        if (nd > j_max_entries_differ_) j_max_entries_differ_ = nd;
        if (mad > j_max_abs_diff_) j_max_abs_diff_ = mad;
        if (nd > 0) {
            for (int j = 0; j < nz_; ++j) {
                double step = kEpsProbe;
                int evs = 0;
                if (!probe_col(s0, j, kEpsProbe, step, evs)) return false;
                resid_evals_out += evs;
                for (int i = 0; i < nz_; ++i) {
                    if (s0.rr2[static_cast<size_t>(i)] != rbase[static_cast<size_t>(i)]) {
                        coloring_.mark(j, i);
                    }
                }
            }
            coloring_.build_colors();
        }
        j_since_verify_ = 0;
        return true;
    }

    if (jcolor_on && j_pattern_ready_) {
        const int ncc = coloring_.num_colors();
        std::vector<int> invalid_colors(static_cast<size_t>(ncc), 0);
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic) if(cfg.omp_threads > 1) num_threads(cfg.omp_threads)
#endif
        for (int cci = 0; cci < ncc; ++cci) {
#ifdef _OPENMP
            const int tid = (cfg.omp_threads > 1) ? omp_get_thread_num() : 0;
#else
            const int tid = 0;
#endif
            EvalScratch& ts = thr_scratch_[static_cast<size_t>(tid)];
            const auto& cc = coloring_.color_cols[static_cast<size_t>(cci)];
            ts.zp = z;
            for (int j : cc) ts.zp[static_cast<size_t>(j)] += kEps;
            eval_resid(ts, ts.zp, ts.rr2);
            if (ts.ff_bad || ((has_kundur6 || cfg.branch_fd_safe) &&
                              sg_fd_branch_crossing(alloc, st, z, ts.zp) >= 0)) {
                invalid_colors[static_cast<size_t>(cci)] = 1;
                continue;
            }
            for (int j : cc) {
                for (int i : coloring_.col_rows[static_cast<size_t>(j)]) {
                    J_out[static_cast<size_t>(j) * nz_ + i] =
                        (ts.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / kEps;
                }
            }
        }
        resid_evals_out += ncc;
        bool any_invalid = false;
        for (int f : invalid_colors) {
            if (f) { any_invalid = true; break; }
        }
        if (any_invalid) {
            for (int cci = 0; cci < ncc; ++cci) {
                if (!invalid_colors[static_cast<size_t>(cci)]) continue;
                for (int j : coloring_.color_cols[static_cast<size_t>(cci)]) {
                    double step = kEps;
                    int evs = 0;
                    if (!probe_col(s0, j, kEps, step, evs)) return false;
                    resid_evals_out += evs;
                    for (int i = 0; i < nz_; ++i) {
                        const double v = (s0.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / step;
                        J_out[static_cast<size_t>(j) * nz_ + i] = v;
                        if (v != 0.0) coloring_.mark(j, i);
                    }
                }
            }
            coloring_.build_colors();
        }
        ++j_since_verify_;
        return true;
    }

    // Dense FD (exact legacy parity path when coloring is off; OpenMP over independent columns)
    int any_fail = 0;
    long long dense_evals = 0;
#ifdef _OPENMP
#pragma omp parallel for schedule(static) reduction(+:dense_evals) if(cfg.omp_threads > 1) num_threads(cfg.omp_threads)
#endif
    for (int j = 0; j < nz_; ++j) {
#ifdef _OPENMP
        const int tid = (cfg.omp_threads > 1) ? omp_get_thread_num() : 0;
#else
        const int tid = 0;
#endif
        if (any_fail) continue;
        EvalScratch& ts = thr_scratch_[static_cast<size_t>(tid)];
        double step = kEps;
        int evs = 0;
        if (!probe_col(ts, j, kEps, step, evs)) {
#ifdef _OPENMP
#pragma omp atomic write
#endif
            any_fail = 1;
            continue;
        }
        dense_evals += evs;
        double* col_ptr = &J_out[static_cast<size_t>(j) * nz_];
        for (int i = 0; i < nz_; ++i) {
            col_ptr[i] = (ts.rr2[static_cast<size_t>(i)] - rbase[static_cast<size_t>(i)]) / step;
        }
    }
    resid_evals_out += dense_evals;
    return any_fail == 0;
}

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_JACOBIAN_WORKSPACE_H
