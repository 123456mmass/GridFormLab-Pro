#include "engine/dae_integrator.h"

#include "devices/ibr_dual.h"
#include "math/linalg.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gfl::engine {

namespace {

constexpr double kTwoPi = 6.28318530717958647693;

// TR-BDF2 weights (gamma = 2 - sqrt(2), exact mirror of stage2_trbdf2.h)
inline double trbdf_gamma() { return 2.0 - std::sqrt(2.0); }
inline double trbdf_stage_w() { const double g = trbdf_gamma(); return 1.0 / (g * (2.0 - g)); }
inline double trbdf_start_w() { const double g = trbdf_gamma(); return (1.0 - g) * (1.0 - g) / (g * (2.0 - g)); }
inline double trbdf_rhs_w() { const double g = trbdf_gamma(); return (1.0 - g) / (2.0 - g); }

} // namespace

void DaeIntegrator::initialize(const dev::DeviceRuntimeAllocation& alloc,
                               const SolverConfig& cfg,
                               bool has_kundur6) {
    nx_ = alloc.nx_dyn;
    ny_ = 2 * alloc.n_bus;
    nz_ = nx_ + ny_;
    has_kundur6_ = has_kundur6;
    z_work_.assign(static_cast<size_t>(nz_), 0.0);
    rbase_.assign(static_cast<size_t>(nz_), 0.0);
    rtrial_.assign(static_cast<size_t>(nz_), 0.0);
    zt_.assign(static_cast<size_t>(nz_), 0.0);
    Jn_.assign(static_cast<size_t>(nz_) * nz_, 0.0);
    rhs_.assign(static_cast<size_t>(nz_), 0.0);
    piv_.assign(static_cast<size_t>(nz_), 0);
    if (cfg.robust) Jraw_.assign(static_cast<size_t>(nz_) * nz_, 0.0);
}

bool DaeIntegrator::solve_nonlinear_interval(const dev::DeviceRuntimeAllocation& alloc,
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
                                             StepSolveResult& stats) {
    const double TOL = cfg.newton_tol;
    const int it_cap = cfg.newton_max_iters > 0 ? cfg.newton_max_iters : 50;
    const bool use_warm_start = cfg.warm_start && cfg.jacobian_reuse;
    const double sw = trbdf_stage_w();
    const double xw = trbdf_start_w();
    const double rw = trbdf_rhs_w();

    double bdf2_a1_a0 = 0.0, bdf2_a2_a0 = 0.0, bdf2_h_a0 = 0.0;
    if (mode == IntervalMode::Bdf2) {
        const double r = (st.bdf2_h_prev > 0.0) ? (h_step / st.bdf2_h_prev) : 1.0;
        const double a0 = (1.0 + 2.0 * r) / (1.0 + r);
        const double a1 = -(1.0 + r);
        const double a2 = (r * r) / (1.0 + r);
        bdf2_a1_a0 = a1 / a0;
        bdf2_a2_a0 = a2 / a0;
        bdf2_h_a0 = h_step / a0;
    }

    auto residual = [&](EvalScratch& sc, const std::vector<double>& zz, std::vector<double>& rr) {
        sc.ff_bad = 0;
        sc.failed_sg = -1;
        sc.failed_ibr = -1;
        for (int k = 0; k < nx_; ++k) sc.xa[static_cast<size_t>(k)] = zz[static_cast<size_t>(k)];
        for (int k = 0; k < ny_; ++k) sc.ya[static_cast<size_t>(k)] = zz[static_cast<size_t>(nx_ + k)];

        if (mode == IntervalMode::ImplicitMidpoint) {
            std::vector<double> xm(static_cast<size_t>(nx_)), ym(static_cast<size_t>(ny_));
            for (int k = 0; k < nx_; ++k) xm[static_cast<size_t>(k)] = 0.5 * (x_start[static_cast<size_t>(k)] + sc.xa[static_cast<size_t>(k)]);
            for (int k = 0; k < ny_; ++k) ym[static_cast<size_t>(k)] = 0.5 * (y_start[static_cast<size_t>(k)] + sc.ya[static_cast<size_t>(k)]);
            jws.eval_f(sc, alloc, st, xm.data(), ym.data(), frz, sc.f1.data());
            jws.eval_g(sc, alloc, st, sc.xa.data(), sc.ya.data(), sc.g1.data());
        } else {
            jws.eval_f(sc, alloc, st, sc.xa.data(), sc.ya.data(), frz, sc.f1.data());
            jws.eval_g(sc, alloc, st, sc.xa.data(), sc.ya.data(), sc.g1.data());
        }
        if (sc.ff_bad) {
            std::fill(rr.begin(), rr.end(), std::numeric_limits<double>::infinity());
            return;
        }
        if (mode == IntervalMode::Trapezoidal) {
            for (int k = 0; k < nx_; ++k) {
                rr[static_cast<size_t>(k)] =
                    sc.xa[static_cast<size_t>(k)] - x_start[static_cast<size_t>(k)] -
                    0.5 * h_step * (f_start[static_cast<size_t>(k)] + sc.f1[static_cast<size_t>(k)]);
            }
        } else if (mode == IntervalMode::TrBdf2Stage2) {
            for (int k = 0; k < nx_; ++k) {
                rr[static_cast<size_t>(k)] =
                    sc.xa[static_cast<size_t>(k)] - sw * x_start[static_cast<size_t>(k)] +
                    xw * trbdf_start[static_cast<size_t>(k)] -
                    rw * trbdf_h * sc.f1[static_cast<size_t>(k)];
            }
        } else if (mode == IntervalMode::BackwardEuler || mode == IntervalMode::ImplicitMidpoint) {
            for (int k = 0; k < nx_; ++k) {
                rr[static_cast<size_t>(k)] =
                    sc.xa[static_cast<size_t>(k)] - x_start[static_cast<size_t>(k)] -
                    h_step * sc.f1[static_cast<size_t>(k)];
            }
        } else { // IntervalMode::Bdf2
            for (int k = 0; k < nx_; ++k) {
                rr[static_cast<size_t>(k)] =
                    sc.xa[static_cast<size_t>(k)] +
                    bdf2_a1_a0 * x_start[static_cast<size_t>(k)] +
                    bdf2_a2_a0 * st.bdf2_x_prev[static_cast<size_t>(k)] -
                    bdf2_h_a0 * sc.f1[static_cast<size_t>(k)];
            }
        }
        for (int k = 0; k < ny_; ++k) rr[static_cast<size_t>(nx_ + k)] = sc.g1[static_cast<size_t>(k)];

        if (st.ref_constraint_on && st.ibr_ref_owner >= 0) {
            const int lo = alloc.ibrs[static_cast<size_t>(st.ibr_ref_owner)].state_offset;
            for (int q = 0; q < alloc.n_ibr; ++q) {
                if (!st.ref_follower[static_cast<size_t>(q)]) continue;
                const int bo = alloc.ibrs[static_cast<size_t>(q)].state_offset;
                rr[static_cast<size_t>(bo + 9)] =
                    (zz[static_cast<size_t>(bo + 9)] - zz[static_cast<size_t>(lo + 9)]) -
                    (st.ibr_a0[static_cast<size_t>(q)] - st.ibr_a0[static_cast<size_t>(st.ibr_ref_owner)]);
                rr[static_cast<size_t>(bo + 10)] =
                    zz[static_cast<size_t>(bo + 10)] - zz[static_cast<size_t>(lo + 10)];
            }
        }
    };

    if (use_warm_start) {
        for (int k = 0; k < nx_; ++k) z_out[static_cast<size_t>(k)] = x_start[static_cast<size_t>(k)] + h_step * f_start[static_cast<size_t>(k)];
    } else {
        for (int k = 0; k < nx_; ++k) z_out[static_cast<size_t>(k)] = x_start[static_cast<size_t>(k)];
    }
    for (int k = 0; k < ny_; ++k) z_out[static_cast<size_t>(nx_ + k)] = y_start[static_cast<size_t>(k)];

    bool conv_iv = false;
    bool need_jac = true;
    int reuses_since_jac = 0;
    const int n_attempt = cfg.jacobian_reuse ? 2 : 1;
    auto& sc = jws.main_scratch();

    for (int attempt = 0; attempt < n_attempt; ++attempt) {
        if (attempt == 1) {
            need_jac = true;
            reuses_since_jac = 0;
            for (int k = 0; k < nx_; ++k) z_out[static_cast<size_t>(k)] = x_start[static_cast<size_t>(k)];
            for (int k = 0; k < ny_; ++k) z_out[static_cast<size_t>(nx_ + k)] = y_start[static_cast<size_t>(k)];
        }
        for (int it = 0; it < it_cap; ++it) {
            residual(sc, z_out, rbase_);
            ++stats.resid_evals;
            double rnorm = 0.0;
            for (int k = 0; k < nz_; ++k) rnorm += rbase_[static_cast<size_t>(k)] * rbase_[static_cast<size_t>(k)];
            rnorm = std::sqrt(rnorm);
            stats.final_res_norm = rnorm;

            double tol_eff = TOL;
            if (cfg.robust) {
                double zmax = 0.0;
                for (int k = 0; k < nz_; ++k) zmax = std::max(zmax, std::fabs(z_out[static_cast<size_t>(k)]));
                tol_eff = TOL + cfg.newton_rtol * zmax;
            }
            if (cfg.robust && cfg.kcl_project && rnorm < 1e-6 && !sc.ff_bad) {
                zt_ = z_out;
                if (jws.project_kcl(alloc, st, zt_, sc)) {
                    residual(sc, zt_, rtrial_);
                    ++stats.resid_evals;
                    double rp = 0.0;
                    for (int k = 0; k < nz_; ++k) rp += rtrial_[static_cast<size_t>(k)] * rtrial_[static_cast<size_t>(k)];
                    rp = std::sqrt(rp);
                    if (!sc.ff_bad && std::isfinite(rp) && rp < rnorm) {
                        z_out = zt_;
                        rbase_ = rtrial_;
                        rnorm = rp;
                        stats.final_res_norm = rnorm;
                    }
                }
                sc.ff_bad = 0;
            }
            if (rnorm < tol_eff && (!(cfg.robust || has_kundur6_) || !sc.ff_bad)) {
                conv_iv = true;
                break;
            }
            if (sc.ff_bad) break;

            const bool do_build = !cfg.jacobian_reuse || need_jac ||
                                  (cfg.jacobian_max_reuse > 0 && reuses_since_jac >= cfg.jacobian_max_reuse);
            if (do_build) {
                ++stats.jac_evals;
                if (!jws.assemble_jacobian(alloc, st, cfg, has_kundur6_, z_out, rbase_, residual, Jn_, stats.resid_evals)) {
                    break;
                }
                if (cfg.robust) Jraw_ = Jn_;
                if (math::lu_factor(Jn_.data(), nz_, piv_.data()) != OK) break;
            }
            for (int i = 0; i < nz_; ++i) rhs_[static_cast<size_t>(i)] = -rbase_[static_cast<size_t>(i)];
            if (math::lu_solve(Jn_.data(), nz_, piv_.data(), rhs_.data()) != OK) break;

            if (!cfg.robust) {
                for (int k = 0; k < nz_; ++k) z_out[static_cast<size_t>(k)] += rhs_[static_cast<size_t>(k)];
                ++stats.newton_iters;
                if (cfg.jacobian_reuse) {
                    need_jac = false;
                    reuses_since_jac = do_build ? 0 : reuses_since_jac + 1;
                }
                continue;
            }

            bool step_ok = false;
            double alpha = 1.0;
            for (int bk = 0; bk <= cfg.max_backtrack; ++bk) {
                bool fin = true;
                for (int k = 0; k < nz_; ++k) {
                    zt_[static_cast<size_t>(k)] = z_out[static_cast<size_t>(k)] + alpha * rhs_[static_cast<size_t>(k)];
                    if (!std::isfinite(zt_[static_cast<size_t>(k)])) fin = false;
                }
                if (!fin) { alpha *= 0.5; continue; }
                if (cfg.kcl_project && !jws.project_kcl(alloc, st, zt_, sc)) {
                    alpha *= 0.5;
                    continue;
                }
                residual(sc, zt_, rtrial_);
                ++stats.resid_evals;
                if (sc.ff_bad) { alpha *= 0.5; continue; }
                double rt = 0.0;
                bool rt_fin = true;
                for (int k = 0; k < nz_; ++k) {
                    if (!std::isfinite(rtrial_[static_cast<size_t>(k)])) { rt_fin = false; break; }
                    rt += rtrial_[static_cast<size_t>(k)] * rtrial_[static_cast<size_t>(k)];
                }
                rt = std::sqrt(rt);
                if (rt_fin && rt < rnorm) {
                    z_out = zt_;
                    rnorm = rt;
                    stats.final_res_norm = rnorm;
                    step_ok = true;
                    break;
                }
                alpha *= 0.5;
            }
            ++stats.newton_iters;

            if (!step_ok && !Jraw_.empty()) {
                std::vector<double> JtJ(static_cast<size_t>(nz_) * nz_, 0.0), Jtr(static_cast<size_t>(nz_), 0.0);
                for (int a = 0; a < nz_; ++a) {
                    for (int b = 0; b <= a; ++b) {
                        double acc = 0.0;
                        for (int k = 0; k < nz_; ++k) {
                            acc += Jraw_[static_cast<size_t>(a) * nz_ + k] * Jraw_[static_cast<size_t>(b) * nz_ + k];
                        }
                        JtJ[static_cast<size_t>(b) * nz_ + a] = acc;
                        JtJ[static_cast<size_t>(a) * nz_ + b] = acc;
                    }
                    double acc = 0.0;
                    for (int k = 0; k < nz_; ++k) acc += Jraw_[static_cast<size_t>(a) * nz_ + k] * rbase_[static_cast<size_t>(k)];
                    Jtr[static_cast<size_t>(a)] = acc;
                }
                double jscale = 0.0;
                for (int a = 0; a < nz_; ++a) jscale = std::max(jscale, std::fabs(JtJ[static_cast<size_t>(a) * nz_ + a]));
                bool lm_ok = false;
                if (jscale > 0.0) {
                    double lambda = 1e-10 * jscale;
                    std::vector<double> Jc(static_cast<size_t>(nz_) * nz_);
                    std::vector<int> pivlm(static_cast<size_t>(nz_), 0);
                    for (int lm = 0; lm < 12 && !lm_ok; ++lm) {
                        Jc = JtJ;
                        for (int a = 0; a < nz_; ++a) Jc[static_cast<size_t>(a) * nz_ + a] += lambda;
                        for (int a = 0; a < nz_; ++a) rhs_[static_cast<size_t>(a)] = -Jtr[static_cast<size_t>(a)];
                        if (math::lu_factor(Jc.data(), nz_, pivlm.data()) == OK &&
                            math::lu_solve(Jc.data(), nz_, pivlm.data(), rhs_.data()) == OK) {
                            bool fin = true;
                            for (int k = 0; k < nz_; ++k) {
                                zt_[static_cast<size_t>(k)] = z_out[static_cast<size_t>(k)] + rhs_[static_cast<size_t>(k)];
                                if (!std::isfinite(zt_[static_cast<size_t>(k)])) fin = false;
                            }
                            if (fin) {
                                residual(sc, zt_, rtrial_);
                                ++stats.resid_evals;
                                if (!sc.ff_bad) {
                                    double rt = 0.0;
                                    bool rf = true;
                                    for (int k = 0; k < nz_; ++k) {
                                        if (!std::isfinite(rtrial_[static_cast<size_t>(k)])) { rf = false; break; }
                                        rt += rtrial_[static_cast<size_t>(k)] * rtrial_[static_cast<size_t>(k)];
                                    }
                                    rt = std::sqrt(rt);
                                    if (rf && rt < rnorm) {
                                        z_out = zt_;
                                        rnorm = rt;
                                        stats.final_res_norm = rnorm;
                                        lm_ok = true;
                                    }
                                }
                            }
                        }
                        lambda *= 10.0;
                    }
                }
                if (!lm_ok) break;
            }
            if (cfg.jacobian_reuse) {
                need_jac = false;
                reuses_since_jac = do_build ? 0 : reuses_since_jac + 1;
            }
        }
        if (conv_iv || !cfg.jacobian_reuse) break;
    }

    return conv_iv;
}

StepSolveResult DaeIntegrator::solve_single_interval(const dev::DeviceRuntimeAllocation& alloc,
                                                      const SolverConfig& cfg,
                                                      JacobianWorkspace& jws,
                                                      EngineMutableState& st,
                                                      TsIntegrator method,
                                                      double h_step,
                                                      bool allow_substeps) {
    StepSolveResult total{};
    total.dt_used_s = h_step;

    auto run_once = [&](double dt, StepSolveResult& sr) -> bool {
        auto& sc = jws.main_scratch();
        if (!jws.capture_ibr_regimes(alloc, st, st.ibr_frz)) return false;
        if (cfg.refresh_f0) {
            sc.ff_bad = 0;
            jws.eval_f(sc, alloc, st, st.xs.data(), st.ys.data(), st.ibr_frz, sc.f1.data());
            if (sc.ff_bad) return false;
            st.f0 = sc.f1;
        }

        if (method == TsIntegrator::TrBdf2 || (method == TsIntegrator::Bdf2 && !st.bdf2_has_prev)) {
            const double gamma = trbdf_gamma();
            const std::vector<double> x0 = st.xs;
            std::vector<double> z_stage(static_cast<size_t>(nz_), 0.0);
            if (!solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::Trapezoidal,
                                          gamma * dt, dt, x0, st.ys, st.f0, x0, st.ibr_frz,
                                          z_stage, sr)) {
                return false;
            }
            std::vector<double> x_stage(z_stage.begin(), z_stage.begin() + nx_);
            std::vector<double> y_stage(z_stage.begin() + nx_, z_stage.end());
            std::vector<IbrDualRegime> stage_frz;
            std::vector<double> f_stage(static_cast<size_t>(nx_), 0.0);
            // Temporarily evaluate regime and f_stage at accepted stage point
            for (int q = 0; q < alloc.n_ibr; ++q) {
                const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
                const int bb = ibr.bus_idx;
                const TerminalPhasor v{y_stage[static_cast<size_t>(2 * bb)], y_stage[static_cast<size_t>(2 * bb + 1)]};
                IbrDualRegime reg{};
                if (ibr.device->update_limiter_regime(&x_stage[static_cast<size_t>(ibr.state_offset)],
                                                      v, &st.u_live[static_cast<size_t>(3 * q)],
                                                      st.ibr_mode[static_cast<size_t>(q)],
                                                      st.ibr_online[static_cast<size_t>(q)], reg) != OK) {
                    return false;
                }
                stage_frz.push_back(reg);
            }
            sc.ff_bad = 0;
            jws.eval_f(sc, alloc, st, x_stage.data(), y_stage.data(), stage_frz, f_stage.data());
            if (sc.ff_bad) return false;

            if (!solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::TrBdf2Stage2,
                                          (1.0 - gamma) * dt, dt, x_stage, y_stage, f_stage, x0,
                                          stage_frz, z_work_, sr)) {
                return false;
            }
            if (method == TsIntegrator::Bdf2) {
                st.bdf2_x_prev = x0;
                st.bdf2_h_prev = dt;
                st.bdf2_has_prev = true;
            }
            return true;
        }

        if (method == TsIntegrator::BackwardEuler) {
            return solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::BackwardEuler,
                                            dt, dt, st.xs, st.ys, st.f0, st.xs, st.ibr_frz,
                                            z_work_, sr);
        }

        if (method == TsIntegrator::Bdf2) {
            const std::vector<double> x0 = st.xs;
            if (!solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::Bdf2,
                                          dt, dt, st.xs, st.ys, st.f0, st.xs, st.ibr_frz,
                                          z_work_, sr)) {
                return false;
            }
            st.bdf2_x_prev = x0;
            st.bdf2_h_prev = dt;
            st.bdf2_has_prev = true;
            return true;
        }

        if (method == TsIntegrator::ImplicitMidpoint) {
            if (!solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::ImplicitMidpoint,
                                            dt, dt, st.xs, st.ys, st.f0, st.xs, st.ibr_frz,
                                            z_work_, sr)) {
                return false;
            }
            // Refine algebraic KCL equations g(xa, ya) = 0 after midpoint projection
            std::vector<double> x_end(z_work_.begin(), z_work_.begin() + nx_);
            std::vector<double> y_end(z_work_.begin() + nx_, z_work_.end());
            const auto xs_saved = st.xs;
            st.xs = x_end;
            const bool kcl_ok = jws.kcl_resolve(alloc, st, y_end, 1e-10);
            st.xs = xs_saved;
            if (!kcl_ok) return false;
            for (int k = 0; k < ny_; ++k) z_work_[static_cast<size_t>(nx_ + k)] = y_end[static_cast<size_t>(k)];
            return true;
        }

        // Default: Trapezoidal
        return solve_nonlinear_interval(alloc, cfg, jws, st, IntervalMode::Trapezoidal,
                                        dt, dt, st.xs, st.ys, st.f0, st.xs, st.ibr_frz,
                                        z_work_, sr);
    };

    const std::vector<double> xs_iv = st.xs, ys_iv = st.ys, f0_iv = st.f0;
    const std::vector<double> bdf2_prev_iv = st.bdf2_x_prev;
    const double bdf2_h_iv = st.bdf2_h_prev;
    const bool bdf2_has_iv = st.bdf2_has_prev;

    bool conv = run_once(h_step, total);
    if (!conv && allow_substeps && cfg.robust && cfg.max_substeps > 1) {
        for (int nsub = 2; nsub <= cfg.max_substeps && !conv; nsub *= 2) {
            st.xs = xs_iv;
            st.ys = ys_iv;
            st.f0 = f0_iv;
            st.bdf2_x_prev = bdf2_prev_iv;
            st.bdf2_h_prev = bdf2_h_iv;
            st.bdf2_has_prev = bdf2_has_iv;
            const double h_sub = h_step / static_cast<double>(nsub);
            bool all_ok = true;
            for (int sub = 0; sub < nsub; ++sub) {
                if (!run_once(h_sub, total)) {
                    all_ok = false;
                    break;
                }
                for (int k = 0; k < nx_; ++k) st.xs[static_cast<size_t>(k)] = z_work_[static_cast<size_t>(k)];
                for (int k = 0; k < ny_; ++k) st.ys[static_cast<size_t>(nx_ + k)] = z_work_[static_cast<size_t>(nx_ + k)];
                auto& sc = jws.main_scratch();
                sc.ff_bad = 0;
                jws.eval_f(sc, alloc, st, st.xs.data(), st.ys.data(), st.ibr_frz, st.f0.data());
                if (sc.ff_bad) { all_ok = false; break; }
            }
            if (all_ok) {
                conv = true;
            } else {
                st.xs = xs_iv;
                st.ys = ys_iv;
                st.f0 = f0_iv;
                st.bdf2_x_prev = bdf2_prev_iv;
                st.bdf2_h_prev = bdf2_h_iv;
                st.bdf2_has_prev = bdf2_has_iv;
            }
        }
    }

    total.converged = conv;
    if (conv) {
        for (int k = 0; k < nx_; ++k) st.xs[static_cast<size_t>(k)] = z_work_[static_cast<size_t>(k)];
        for (int k = 0; k < ny_; ++k) st.ys[static_cast<size_t>(k)] = z_work_[static_cast<size_t>(nx_ + k)];
        auto& sc = jws.main_scratch();
        sc.ff_bad = 0;
        jws.eval_f(sc, alloc, st, st.xs.data(), st.ys.data(), st.ibr_frz, st.f0.data());
        if (sc.ff_bad) {
            total.converged = false;
            st.xs = xs_iv;
            st.ys = ys_iv;
            st.f0 = f0_iv;
            st.bdf2_x_prev = bdf2_prev_iv;
            st.bdf2_h_prev = bdf2_h_iv;
            st.bdf2_has_prev = bdf2_has_iv;
            return total;
        }
        if (cfg.phase_rebase && !st.ref_constraint_on) {
            apply_phase_rebase(alloc, st);
            jws.eval_f(sc, alloc, st, st.xs.data(), st.ys.data(), st.ibr_frz, st.f0.data());
        }
    } else {
        st.xs = xs_iv;
        st.ys = ys_iv;
        st.f0 = f0_iv;
        st.bdf2_x_prev = bdf2_prev_iv;
        st.bdf2_h_prev = bdf2_h_iv;
        st.bdf2_has_prev = bdf2_has_iv;
    }

    return total;
}

StepSolveResult DaeIntegrator::advance_step(const dev::DeviceRuntimeAllocation& alloc,
                                            const SolverConfig& cfg,
                                            JacobianWorkspace& jws,
                                            EngineMutableState& st,
                                            double max_dt_s) {
    if (cfg.integrator != TsIntegrator::AdaptiveTrapezoidal) {
        const double h = (max_dt_s > 0.0) ? max_dt_s : cfg.dt_s;
        return solve_single_interval(alloc, cfg, jws, st, cfg.integrator, h, true);
    }

    // AdaptiveTrapezoidal: Richardson step-doubling with event-boundary clamp
    const std::vector<double> xs_save = st.xs, ys_save = st.ys, f0_save = st.f0;
    double dt_try = st.adaptive_dt_s > 0.0 ? st.adaptive_dt_s : cfg.dt_s;
    dt_try = std::max(cfg.adaptive_dt_min_s, std::min(cfg.adaptive_dt_max_s, dt_try));
    if (max_dt_s > 0.0 && dt_try > max_dt_s) dt_try = max_dt_s;

    StepSolveResult total{};
    for (int retry = 0; retry < 16; ++retry) {
        // 1. Coarse step dt_try
        st.xs = xs_save;
        st.ys = ys_save;
        st.f0 = f0_save;
        StepSolveResult s_coarse = solve_single_interval(alloc, cfg, jws, st, TsIntegrator::Trapezoidal, dt_try, false);
        total.newton_iters += s_coarse.newton_iters;
        total.resid_evals += s_coarse.resid_evals;
        total.jac_evals += s_coarse.jac_evals;
        if (!s_coarse.converged) {
            if (dt_try <= cfg.adaptive_dt_min_s * 1.01) break;
            dt_try = std::max(cfg.adaptive_dt_min_s, 0.5 * dt_try);
            continue;
        }
        const std::vector<double> x_coarse = st.xs, y_coarse = st.ys;

        // 2. Two fine steps dt_try / 2
        st.xs = xs_save;
        st.ys = ys_save;
        st.f0 = f0_save;
        StepSolveResult s_f1 = solve_single_interval(alloc, cfg, jws, st, TsIntegrator::Trapezoidal, 0.5 * dt_try, false);
        total.newton_iters += s_f1.newton_iters;
        total.resid_evals += s_f1.resid_evals;
        total.jac_evals += s_f1.jac_evals;
        if (!s_f1.converged) {
            if (dt_try <= cfg.adaptive_dt_min_s * 1.01) break;
            dt_try = std::max(cfg.adaptive_dt_min_s, 0.5 * dt_try);
            continue;
        }
        StepSolveResult s_f2 = solve_single_interval(alloc, cfg, jws, st, TsIntegrator::Trapezoidal, 0.5 * dt_try, false);
        total.newton_iters += s_f2.newton_iters;
        total.resid_evals += s_f2.resid_evals;
        total.jac_evals += s_f2.jac_evals;
        if (!s_f2.converged) {
            if (dt_try <= cfg.adaptive_dt_min_s * 1.01) break;
            dt_try = std::max(cfg.adaptive_dt_min_s, 0.5 * dt_try);
            continue;
        }

        // Richardson normalized error norm
        double err = 0.0;
        for (int k = 0; k < nx_; ++k) {
            const double sc = cfg.adaptive_atol + cfg.adaptive_rtol * std::max(std::fabs(st.xs[static_cast<size_t>(k)]), std::fabs(x_coarse[static_cast<size_t>(k)]));
            err = std::max(err, std::fabs(st.xs[static_cast<size_t>(k)] - x_coarse[static_cast<size_t>(k)]) / (3.0 * sc));
        }
        for (int k = 0; k < ny_; ++k) {
            const double sc = cfg.adaptive_atol + cfg.adaptive_rtol * std::max(std::fabs(st.ys[static_cast<size_t>(k)]), std::fabs(y_coarse[static_cast<size_t>(k)]));
            err = std::max(err, std::fabs(st.ys[static_cast<size_t>(k)] - y_coarse[static_cast<size_t>(k)]) / (3.0 * sc));
        }

        if (err <= 1.0 || dt_try <= cfg.adaptive_dt_min_s * 1.01) {
            const double fac = std::min(2.0, std::max(0.5, 0.9 * std::pow(std::max(err, 1e-16), -1.0 / 3.0)));
            if (!(max_dt_s > 0.0 && max_dt_s < st.adaptive_dt_s)) {
                st.adaptive_dt_s = std::max(cfg.adaptive_dt_min_s, std::min(cfg.adaptive_dt_max_s, dt_try * fac));
            }
            total.converged = true;
            total.dt_used_s = dt_try;
            total.final_res_norm = s_f2.final_res_norm;
            return total;
        }
        const double shrink = std::max(0.25, 0.85 * std::pow(err, -1.0 / 3.0));
        dt_try = std::max(cfg.adaptive_dt_min_s, dt_try * shrink);
    }

    st.xs = xs_save;
    st.ys = ys_save;
    st.f0 = f0_save;
    total.converged = false;
    total.dt_used_s = dt_try;
    return total;
}

void DaeIntegrator::apply_phase_rebase(const dev::DeviceRuntimeAllocation& alloc,
                                       EngineMutableState& st) {
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!st.sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int off = sg.state_offset;
        double& dl = st.xs[static_cast<size_t>(off)];
        const long kd = static_cast<long>(std::floor(dl / kTwoPi + 0.5));
        if (kd != 0) {
            dl -= static_cast<double>(kd) * kTwoPi;
            st.sg_turn[static_cast<size_t>(k)] += kd;
        }
        if (sg.spec.model == SgModelType::Kundur6) {
            double& th = st.xs[static_cast<size_t>(off + 8)];
            const long kt = static_cast<long>(std::floor(th / kTwoPi + 0.5));
            if (kt != 0) {
                th -= static_cast<double>(kt) * kTwoPi;
                st.sg_pll_turn[static_cast<size_t>(k)] += kt;
            }
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!st.ibr_online[static_cast<size_t>(q)]) continue;
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset;
        const int slot = (st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) ? 9 : 3;
        double& th = st.xs[static_cast<size_t>(bo + slot)];
        const long kk = static_cast<long>(std::floor(th / kTwoPi + 0.5));
        if (kk != 0) {
            th -= static_cast<double>(kk) * kTwoPi;
            st.ibr_turn[static_cast<size_t>(q)] += kk;
        }
    }
    st.bdf2_has_prev = false;
}

} // namespace gfl::engine
