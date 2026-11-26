#include "network/power_flow.h"
#include "math/linalg.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <vector>

namespace gfl::net {

namespace {

inline double deg2rad(double d) { return d * 0.017453292519943295; }

inline double at(const double* m, int rows, int r1, int c1) {
    return m[static_cast<size_t>(c1 - 1) * static_cast<size_t>(rows) +
             static_cast<size_t>(r1 - 1)];
}
inline double& at_ref(double* m, int rows, int r1, int c1) {
    return m[static_cast<size_t>(c1 - 1) * static_cast<size_t>(rows) +
             static_cast<size_t>(r1 - 1)];
}

void state_to_v_delta(const PfPreparedSystem& sys, const std::vector<double>& x,
                      std::vector<double>& delta, std::vector<double>& V) {
    const int n = sys.num_buses;
    delta.assign(static_cast<size_t>(n), 0.0);
    V.assign(static_cast<size_t>(n), 0.0);

    for (int s = 0; s < sys.n_slack; ++s) {
        const int b = sys.slack_buses[static_cast<size_t>(s)];
        delta[static_cast<size_t>(b - 1)] = deg2rad(sys.angle_spec_deg[static_cast<size_t>(b - 1)]);
        V[static_cast<size_t>(b - 1)] = sys.v_spec[static_cast<size_t>(b - 1)];
    }
    for (int i = 0; i < sys.n_pv; ++i) {
        const int bus_i = sys.pv_buses[static_cast<size_t>(i)];
        int pos = -1;
        for (int k = 0; k < sys.n_delta; ++k) {
            if (sys.delta_idx[static_cast<size_t>(k)] == bus_i) {
                pos = k;
                break;
            }
        }
        delta[static_cast<size_t>(bus_i - 1)] = x[static_cast<size_t>(pos)];
        V[static_cast<size_t>(bus_i - 1)] = sys.v_spec[static_cast<size_t>(bus_i - 1)];
    }
    for (int i = 0; i < sys.n_v; ++i) {
        const int bus_i = sys.pq_buses[static_cast<size_t>(i)];
        int pos = -1, vpos = -1;
        for (int k = 0; k < sys.n_delta; ++k) {
            if (sys.delta_idx[static_cast<size_t>(k)] == bus_i) {
                pos = k;
                break;
            }
        }
        for (int k = 0; k < sys.n_v; ++k) {
            if (sys.v_idx[static_cast<size_t>(k)] == bus_i) {
                vpos = k;
                break;
            }
        }
        delta[static_cast<size_t>(bus_i - 1)] = x[static_cast<size_t>(pos)];
        V[static_cast<size_t>(bus_i - 1)] = x[static_cast<size_t>(sys.n_delta + vpos)];
    }
}

void eval_mismatch_and_state(const PfPreparedSystem& sys, const std::vector<double>& x,
                             std::vector<double>& mis, std::vector<double>& Pc,
                             std::vector<double>& Qc, std::vector<double>& V,
                             std::vector<double>& delta, double& l2_norm, double& inf_norm) {
    state_to_v_delta(sys, x, delta, V);
    calculate_power_injections(sys, V, delta, Pc, Qc);
    mis.resize(static_cast<size_t>(sys.n_total));
    double s2 = 0.0;
    double sinf = 0.0;
    for (int i = 0; i < sys.n_delta; ++i) {
        const int b = sys.delta_idx[static_cast<size_t>(i)] - 1;
        const double v = sys.p_net[static_cast<size_t>(b)] - Pc[static_cast<size_t>(b)];
        mis[static_cast<size_t>(i)] = v;
        s2 += v * v;
        sinf = std::max(sinf, std::fabs(v));
    }
    for (int i = 0; i < sys.n_v; ++i) {
        const int b = sys.v_idx[static_cast<size_t>(i)] - 1;
        const double v = sys.q_net[static_cast<size_t>(b)] - Qc[static_cast<size_t>(b)];
        mis[static_cast<size_t>(sys.n_delta + i)] = v;
        s2 += v * v;
        sinf = std::max(sinf, std::fabs(v));
    }
    l2_norm = std::sqrt(s2);
    inf_norm = sinf;
}

void build_pf_jacobian(const PfPreparedSystem& sys,
                       const std::vector<double>& V,
                       const std::vector<double>& delta,
                       const std::vector<double>& Pc,
                       const std::vector<double>& Qc,
                       bool exact_block4_offdiag,
                       std::vector<double>& J) {
    const int n = sys.num_buses;
    const int nD = sys.n_delta;
    const int nV = sys.n_v;
    const int nT = sys.n_total;
    J.assign(static_cast<size_t>(nT) * static_cast<size_t>(nT), 0.0);

    auto Gb = [&](int r1, int c1) {
        return sys.ybus_re[static_cast<size_t>(c1 - 1) * static_cast<size_t>(n) +
                           static_cast<size_t>(r1 - 1)];
    };
    auto Bb = [&](int r1, int c1) {
        return sys.ybus_im[static_cast<size_t>(c1 - 1) * static_cast<size_t>(n) +
                           static_cast<size_t>(r1 - 1)];
    };
    auto Jat = [&](int r1, int c1) -> double& {
        return J[static_cast<size_t>(c1 - 1) * static_cast<size_t>(nT) +
                 static_cast<size_t>(r1 - 1)];
    };

    // Block 1: dP / ddelta
    for (int i = 0; i < nD; ++i) {
        const int bus_i = sys.delta_idx[static_cast<size_t>(i)];
        for (int j = 0; j < nD; ++j) {
            const int bus_j = sys.delta_idx[static_cast<size_t>(j)];
            const double d_ij = delta[static_cast<size_t>(bus_i - 1)] -
                                delta[static_cast<size_t>(bus_j - 1)];
            if (i == j) {
                Jat(i + 1, j + 1) = -Qc[static_cast<size_t>(bus_i - 1)] -
                                    Bb(bus_i, bus_i) * V[static_cast<size_t>(bus_i - 1)] *
                                    V[static_cast<size_t>(bus_i - 1)];
            } else {
                Jat(i + 1, j + 1) = V[static_cast<size_t>(bus_i - 1)] *
                                    V[static_cast<size_t>(bus_j - 1)] *
                                    (Gb(bus_i, bus_j) * std::sin(d_ij) -
                                     Bb(bus_i, bus_j) * std::cos(d_ij));
            }
        }
    }

    // Block 2: dP / dV
    for (int i = 0; i < nD; ++i) {
        const int bus_i = sys.delta_idx[static_cast<size_t>(i)];
        for (int j = 0; j < nV; ++j) {
            const int bus_j = sys.v_idx[static_cast<size_t>(j)];
            const double d_ij = delta[static_cast<size_t>(bus_i - 1)] -
                                delta[static_cast<size_t>(bus_j - 1)];
            if (bus_i == bus_j) {
                Jat(i + 1, nD + j + 1) = Pc[static_cast<size_t>(bus_i - 1)] /
                                         V[static_cast<size_t>(bus_i - 1)] +
                                         Gb(bus_i, bus_i) * V[static_cast<size_t>(bus_i - 1)];
            } else {
                Jat(i + 1, nD + j + 1) = V[static_cast<size_t>(bus_i - 1)] *
                                         (Gb(bus_i, bus_j) * std::cos(d_ij) +
                                          Bb(bus_i, bus_j) * std::sin(d_ij));
            }
        }
    }

    // Block 3: dQ / ddelta
    for (int i = 0; i < nV; ++i) {
        const int bus_i = sys.v_idx[static_cast<size_t>(i)];
        for (int j = 0; j < nD; ++j) {
            const int bus_j = sys.delta_idx[static_cast<size_t>(j)];
            const double d_ij = delta[static_cast<size_t>(bus_i - 1)] -
                                delta[static_cast<size_t>(bus_j - 1)];
            if (bus_i == bus_j) {
                Jat(nD + i + 1, j + 1) = Pc[static_cast<size_t>(bus_i - 1)] -
                                         Gb(bus_i, bus_i) * V[static_cast<size_t>(bus_i - 1)] *
                                         V[static_cast<size_t>(bus_i - 1)];
            } else {
                Jat(nD + i + 1, j + 1) = -V[static_cast<size_t>(bus_i - 1)] *
                                         V[static_cast<size_t>(bus_j - 1)] *
                                         (Gb(bus_i, bus_j) * std::cos(d_ij) +
                                          Bb(bus_i, bus_j) * std::sin(d_ij));
            }
        }
    }

    // Block 4: dQ / dV
    for (int i = 0; i < nV; ++i) {
        const int bus_i = sys.v_idx[static_cast<size_t>(i)];
        for (int j = 0; j < nV; ++j) {
            const int bus_j = sys.v_idx[static_cast<size_t>(j)];
            const double d_ij = delta[static_cast<size_t>(bus_i - 1)] -
                                delta[static_cast<size_t>(bus_j - 1)];
            if (i == j) {
                Jat(nD + i + 1, nD + j + 1) = Qc[static_cast<size_t>(bus_i - 1)] /
                                              V[static_cast<size_t>(bus_i - 1)] -
                                              Bb(bus_i, bus_i) * V[static_cast<size_t>(bus_i - 1)];
            } else {
                const double scale = exact_block4_offdiag
                    ? V[static_cast<size_t>(bus_i - 1)]
                    : (V[static_cast<size_t>(bus_i - 1)] * V[static_cast<size_t>(bus_j - 1)]);
                Jat(nD + i + 1, nD + j + 1) = scale *
                    (Gb(bus_i, bus_j) * std::sin(d_ij) -
                     Bb(bus_i, bus_j) * std::cos(d_ij));
            }
        }
    }
}

void finalize_pf_results(const PfPreparedSystem& sys,
                         const std::vector<double>& V,
                         const std::vector<double>& delta,
                         const PfConfig& cfg,
                         bool converged,
                         bool is_linear_approx,
                         int iterations,
                         double l2_norm,
                         double inf_norm,
                         std::vector<double> history,
                         const std::vector<double>& p_calc,
                         const std::vector<double>& q_calc,
                         PfResult& out) {
    using cdouble = std::complex<double>;
    const int n = sys.num_buses;
    const int m = sys.num_lines;

    out.converged = converged;
    out.is_linear_approx = is_linear_approx;
    out.method = cfg.method;
    out.iterations = iterations;
    out.final_mismatch_l2 = l2_norm;
    out.final_mismatch_inf = inf_norm;
    out.mismatch_history = std::move(history);
    out.v_mag = V;
    out.v_ang_rad = delta;
    out.v_complex.resize(static_cast<size_t>(n));
    for (int b = 0; b < n; ++b) {
        out.v_complex[static_cast<size_t>(b)] = std::polar(V[static_cast<size_t>(b)],
                                                           delta[static_cast<size_t>(b)]);
    }
    out.p_inj = p_calc;
    out.q_inj = q_calc;

    out.p_gen_actual = sys.p_gen;
    out.q_gen_actual = sys.q_gen;
    for (int b : sys.slack_buses) {
        const size_t idx = static_cast<size_t>(b - 1);
        out.p_gen_actual[idx] = p_calc[idx] + sys.p_load[idx];
        out.q_gen_actual[idx] = q_calc[idx] + sys.q_load[idx];
    }
    for (int b : sys.pv_buses) {
        const size_t idx = static_cast<size_t>(b - 1);
        out.p_gen_actual[idx] = p_calc[idx] + sys.p_load[idx];
        out.q_gen_actual[idx] = q_calc[idx] + sys.q_load[idx];
    }

    out.line_flow_p.assign(static_cast<size_t>(m), 0.0);
    out.line_flow_q.assign(static_cast<size_t>(m), 0.0);
    out.line_loss_p.assign(static_cast<size_t>(m), 0.0);
    out.line_loss_q.assign(static_cast<size_t>(m), 0.0);
    for (int i = 0; i < m; ++i) {
        const int from = sys.line_from_idx[static_cast<size_t>(i)] - 1;
        const int to = sys.line_to_idx[static_cast<size_t>(i)] - 1;
        const double R = at(sys.line_data_7.data(), m, i + 1, 3);
        const double X = at(sys.line_data_7.data(), m, i + 1, 4);
        const double Bh = at(sys.line_data_7.data(), m, i + 1, 5);
        const double tr = at(sys.line_data_7.data(), m, i + 1, 6);
        const double ps = at(sys.line_data_7.data(), m, i + 1, 7);

        const cdouble Vf = out.v_complex[static_cast<size_t>(from)];
        const cdouble Vt = out.v_complex[static_cast<size_t>(to)];
        const cdouble y_ser = 1.0 / cdouble(R, X);
        const cdouble y_sh(0.0, Bh);
        const cdouble tap(tr * std::cos(deg2rad(ps)), tr * std::sin(deg2rad(ps)));
        const cdouble tapc = std::conj(tap);
        const cdouble I_f = (y_ser + y_sh) / (tap * tapc) * Vf - (y_ser / tapc) * Vt;
        const cdouble I_t = (y_ser + y_sh) * Vt - (y_ser / tap) * Vf;
        const cdouble Sf = Vf * std::conj(I_f);
        const cdouble St = Vt * std::conj(I_t);
        out.line_flow_p[static_cast<size_t>(i)] = Sf.real();
        out.line_flow_q[static_cast<size_t>(i)] = Sf.imag();
        out.line_loss_p[static_cast<size_t>(i)] = (Sf + St).real();
        out.line_loss_q[static_cast<size_t>(i)] = (Sf + St).imag();
    }
}

int solve_newton(const PfPreparedSystem& sys, const PfConfig& cfg, bool damped, PfResult& out) {
    const int n = sys.num_buses;
    const int nT = sys.n_total;
    const int max_it = (cfg.max_iters > 0) ? cfg.max_iters : 50;

    std::vector<double> x(static_cast<size_t>(nT));
    for (int i = 0; i < sys.n_delta; ++i)
        x[static_cast<size_t>(i)] = deg2rad(sys.angle_spec_deg[static_cast<size_t>(sys.delta_idx[static_cast<size_t>(i)] - 1)]);
    for (int i = 0; i < sys.n_v; ++i)
        x[static_cast<size_t>(sys.n_delta + i)] = sys.v_spec[static_cast<size_t>(sys.v_idx[static_cast<size_t>(i)] - 1)];

    std::vector<double> V(static_cast<size_t>(n)), delta(static_cast<size_t>(n));
    std::vector<double> Pc(static_cast<size_t>(n)), Qc(static_cast<size_t>(n));
    std::vector<double> mis(static_cast<size_t>(nT)), dx(static_cast<size_t>(nT));
    std::vector<double> J(static_cast<size_t>(nT) * static_cast<size_t>(nT));
    std::vector<int> piv(static_cast<size_t>(nT));
    std::vector<double> history;

    bool conv = false;
    int used_iters = 0;
    double l2 = 0.0, linf = 0.0;

    for (int it = 0; it < max_it; ++it) {
        eval_mismatch_and_state(sys, x, mis, Pc, Qc, V, delta, l2, linf);
        history.push_back(l2);
        if (!std::isfinite(l2)) {
            out.error_message = "non-finite PF residual";
            break;
        }
        if (l2 < cfg.tol) {
            conv = true;
            used_iters = it;
            break;
        }
        used_iters = it + 1;
        if (nT == 0) {
            conv = (l2 < cfg.tol);
            break;
        }

        const bool use_exact = damped ? true : cfg.exact_jacobian;
        build_pf_jacobian(sys, V, delta, Pc, Qc, use_exact, J);
        std::vector<double> Jraw;
        if (damped && cfg.lm_fallback) Jraw = J;

        dx = mis;
        bool solved = (math::lu_factor(J.data(), nT, piv.data()) == OK) &&
                      (math::lu_solve(J.data(), nT, piv.data(), dx.data()) == OK);

        if (!damped) {
            if (!solved) {
                out.error_message = "singular PF Jacobian";
                break;
            }
            for (int j = 0; j < nT; ++j) x[static_cast<size_t>(j)] += dx[static_cast<size_t>(j)];
            continue;
        }

        // Damped Newton backtracking + LM fallback
        bool step_ok = false;
        if (solved) {
            double alpha = 1.0;
            std::vector<double> xt(static_cast<size_t>(nT));
            std::vector<double> mist, Pct, Qct, Vt, deltat;
            for (int bk = 0; bk <= cfg.max_backtrack; ++bk) {
                bool valid_v = true;
                for (int j = 0; j < nT; ++j) {
                    xt[static_cast<size_t>(j)] = x[static_cast<size_t>(j)] + alpha * dx[static_cast<size_t>(j)];
                    if (!std::isfinite(xt[static_cast<size_t>(j)])) valid_v = false;
                }
                for (int j = 0; j < sys.n_v; ++j) {
                    if (xt[static_cast<size_t>(sys.n_delta + j)] <= 0.05) valid_v = false;
                }
                if (valid_v) {
                    double l2t = 0.0, linft = 0.0;
                    eval_mismatch_and_state(sys, xt, mist, Pct, Qct, Vt, deltat, l2t, linft);
                    if (std::isfinite(l2t) && l2t < l2 * (1.0 - 1e-8 * alpha)) {
                        x = xt;
                        step_ok = true;
                        break;
                    }
                }
                alpha *= 0.5;
            }
        }

        if (!step_ok && cfg.lm_fallback && !Jraw.empty()) {
            // Solve (J^T J + lambda I) dx = J^T mis  (remember J dx = mis is Newton direction)
            std::vector<double> JtJ(static_cast<size_t>(nT) * static_cast<size_t>(nT), 0.0);
            std::vector<double> Jtm(static_cast<size_t>(nT), 0.0);
            for (int a = 0; a < nT; ++a) {
                for (int b = 0; b <= a; ++b) {
                    double acc = 0.0;
                    for (int k = 0; k < nT; ++k)
                        acc += Jraw[static_cast<size_t>(a) * nT + k] *
                               Jraw[static_cast<size_t>(b) * nT + k];
                    JtJ[static_cast<size_t>(a) * nT + b] = acc;
                    JtJ[static_cast<size_t>(b) * nT + a] = acc;
                }
                double acc = 0.0;
                for (int k = 0; k < nT; ++k)
                    acc += Jraw[static_cast<size_t>(a) * nT + k] * mis[static_cast<size_t>(k)];
                Jtm[static_cast<size_t>(a)] = acc;
            }
            double jscale = 0.0;
            for (int a = 0; a < nT; ++a)
                jscale = std::max(jscale, std::fabs(JtJ[static_cast<size_t>(a) * nT + a]));
            double lambda = std::max(1e-12, 1e-8 * jscale);
            std::vector<double> Jc(static_cast<size_t>(nT) * static_cast<size_t>(nT));
            std::vector<double> xt(static_cast<size_t>(nT));
            std::vector<double> mist, Pct, Qct, Vt, deltat;
            for (int lm = 0; lm < 14 && !step_ok; ++lm) {
                Jc = JtJ;
                for (int a = 0; a < nT; ++a) Jc[static_cast<size_t>(a) * nT + a] += lambda;
                dx = Jtm;
                if (math::lu_factor(Jc.data(), nT, piv.data()) == OK &&
                    math::lu_solve(Jc.data(), nT, piv.data(), dx.data()) == OK) {
                    bool valid_v = true;
                    for (int j = 0; j < nT; ++j) {
                        xt[static_cast<size_t>(j)] = x[static_cast<size_t>(j)] + dx[static_cast<size_t>(j)];
                        if (!std::isfinite(xt[static_cast<size_t>(j)])) valid_v = false;
                    }
                    if (valid_v) {
                        double l2t = 0.0, linft = 0.0;
                        eval_mismatch_and_state(sys, xt, mist, Pct, Qct, Vt, deltat, l2t, linft);
                        if (std::isfinite(l2t) && l2t < l2) {
                            x = xt;
                            step_ok = true;
                            break;
                        }
                    }
                }
                lambda *= 10.0;
            }
        }

        if (!step_ok) {
            out.error_message = "damped Newton/LM failed to reduce PF mismatch";
            break;
        }
    }

    if (!conv && out.error_message.empty()) {
        out.error_message = "PF Newton exceeded max iterations";
    }
    finalize_pf_results(sys, V, delta, cfg, conv, false, used_iters, l2, linf,
                        std::move(history), Pc, Qc, out);
    return conv ? OK : ERR_CONVERGENCE;
}

int solve_gauss_seidel(const PfPreparedSystem& sys, const PfConfig& cfg, PfResult& out) {
    using cdouble = std::complex<double>;
    const int n = sys.num_buses;
    const int max_it = (cfg.max_iters > 0) ? cfg.max_iters : 4000;
    const double alpha = (cfg.gs_accel > 0.0 && cfg.gs_accel <= 2.0) ? cfg.gs_accel : 1.25;

    std::vector<cdouble> Y(static_cast<size_t>(n) * static_cast<size_t>(n));
    for (int c = 0; c < n; ++c)
        for (int r = 0; r < n; ++r)
            Y[static_cast<size_t>(c) * n + r] =
                cdouble(sys.ybus_re[static_cast<size_t>(c) * n + r],
                        sys.ybus_im[static_cast<size_t>(c) * n + r]);

    std::vector<cdouble> Vc(static_cast<size_t>(n));
    std::vector<double> V(static_cast<size_t>(n)), delta(static_cast<size_t>(n));
    for (int b = 0; b < n; ++b) {
        V[static_cast<size_t>(b)] = sys.v_spec[static_cast<size_t>(b)];
        delta[static_cast<size_t>(b)] = deg2rad(sys.angle_spec_deg[static_cast<size_t>(b)]);
        Vc[static_cast<size_t>(b)] = std::polar(V[static_cast<size_t>(b)],
                                                delta[static_cast<size_t>(b)]);
    }

    std::vector<double> Pc(static_cast<size_t>(n)), Qc(static_cast<size_t>(n));
    std::vector<double> history;
    bool conv = false;
    int used_iters = 0;
    double l2 = 0.0, linf = 0.0;

    auto compute_mis = [&]() {
        calculate_power_injections(sys, V, delta, Pc, Qc);
        double s2 = 0.0, sinf = 0.0;
        for (int i = 0; i < sys.n_delta; ++i) {
            const int b = sys.delta_idx[static_cast<size_t>(i)] - 1;
            const double d = sys.p_net[static_cast<size_t>(b)] - Pc[static_cast<size_t>(b)];
            s2 += d * d;
            sinf = std::max(sinf, std::fabs(d));
        }
        for (int i = 0; i < sys.n_v; ++i) {
            const int b = sys.v_idx[static_cast<size_t>(i)] - 1;
            const double d = sys.q_net[static_cast<size_t>(b)] - Qc[static_cast<size_t>(b)];
            s2 += d * d;
            sinf = std::max(sinf, std::fabs(d));
        }
        l2 = std::sqrt(s2);
        linf = sinf;
    };

    for (int it = 0; it < max_it; ++it) {
        compute_mis();
        history.push_back(l2);
        if (!std::isfinite(l2)) {
            out.error_message = "Gauss-Seidel produced non-finite mismatch";
            break;
        }
        if (l2 < cfg.tol) {
            conv = true;
            used_iters = it;
            break;
        }
        used_iters = it + 1;

        for (int b = 0; b < n; ++b) {
            const int btype = sys.bus_type[static_cast<size_t>(b)];
            if (btype == static_cast<int>(BusType::Slack)) continue;

            cdouble irest(0.0, 0.0);
            for (int j = 0; j < n; ++j) {
                if (j != b) irest += Y[static_cast<size_t>(j) * n + b] * Vc[static_cast<size_t>(j)];
            }
            const cdouble Yii = Y[static_cast<size_t>(b) * n + b];
            if (std::abs(Yii) < 1e-15 || std::abs(Vc[static_cast<size_t>(b)]) < 1e-12) {
                out.error_message = "Gauss-Seidel encountered zero admittance or voltage";
                finalize_pf_results(sys, V, delta, cfg, false, false, used_iters, l2, linf,
                                    std::move(history), Pc, Qc, out);
                return ERR_CONVERGENCE;
            }

            if (btype == static_cast<int>(BusType::PV)) {
                const cdouble Ii = Yii * Vc[static_cast<size_t>(b)] + irest;
                double Qi = -(Vc[static_cast<size_t>(b)] * std::conj(Ii)).imag();
                if (cfg.enforce_q_limits) {
                    const double Qmax_net = sys.q_max[static_cast<size_t>(b)] - sys.q_load[static_cast<size_t>(b)];
                    const double Qmin_net = sys.q_min[static_cast<size_t>(b)] - sys.q_load[static_cast<size_t>(b)];
                    Qi = std::max(Qmin_net, std::min(Qmax_net, Qi));
                }
                const cdouble S(sys.p_net[static_cast<size_t>(b)], Qi);
                const cdouble Vnew = (std::conj(S) / std::conj(Vc[static_cast<size_t>(b)]) - irest) / Yii;
                const cdouble Vacc = Vc[static_cast<size_t>(b)] + alpha * (Vnew - Vc[static_cast<size_t>(b)]);
                const double mag = std::abs(Vacc);
                if (!(mag > 0.0) || !std::isfinite(mag)) break;
                Vc[static_cast<size_t>(b)] = Vacc * (sys.v_spec[static_cast<size_t>(b)] / mag);
            } else {
                const cdouble S(sys.p_net[static_cast<size_t>(b)], sys.q_net[static_cast<size_t>(b)]);
                const cdouble Vnew = (std::conj(S) / std::conj(Vc[static_cast<size_t>(b)]) - irest) / Yii;
                Vc[static_cast<size_t>(b)] += alpha * (Vnew - Vc[static_cast<size_t>(b)]);
            }
            V[static_cast<size_t>(b)] = std::abs(Vc[static_cast<size_t>(b)]);
            delta[static_cast<size_t>(b)] = std::arg(Vc[static_cast<size_t>(b)]);
        }
    }

    if (!conv && out.error_message.empty())
        out.error_message = "Gauss-Seidel exceeded max iterations";
    finalize_pf_results(sys, V, delta, cfg, conv, false, used_iters, l2, linf,
                        std::move(history), Pc, Qc, out);
    return conv ? OK : ERR_CONVERGENCE;
}

int solve_fast_decoupled(const PfPreparedSystem& sys, const PfConfig& cfg, bool is_bx, PfResult& out) {
    const int n = sys.num_buses;
    const int m = sys.num_lines;
    const int nD = sys.n_delta;
    const int nV = sys.n_v;
    const int max_it = (cfg.max_iters > 0) ? cfg.max_iters : 300;

    // Build full B' (nxn) and B'' (nxn) on full bus indexing, then restrict to delta_idx / v_idx
    std::vector<double> Bp_full(static_cast<size_t>(n) * n, 0.0);
    std::vector<double> Bpp_full(static_cast<size_t>(n) * n, 0.0);
    auto bpat = [&](std::vector<double>& M, int r1, int c1) -> double& {
        return M[static_cast<size_t>(c1 - 1) * n + (r1 - 1)];
    };

    for (int i = 1; i <= m; ++i) {
        const int f = sys.line_from_idx[static_cast<size_t>(i - 1)];
        const int t = sys.line_to_idx[static_cast<size_t>(i - 1)];
        const double R = at(sys.line_data_7.data(), m, i, 3);
        const double X = at(sys.line_data_7.data(), m, i, 4);
        const double Bh = at(sys.line_data_7.data(), m, i, 5);
        double tr = at(sys.line_data_7.data(), m, i, 6);
        if (tr == 0.0) tr = 1.0;

        // X-only lossless series susceptance vs R-X series susceptance
        const double b_nox = (std::fabs(X) > 1e-12) ? (1.0 / X) : (X / (R * R + X * X));
        const double b_rx = X / (R * R + X * X);

        if (!is_bx) {
            // XB: B' ignores R, shunts, and off-nominal tap
            bpat(Bp_full, f, f) += b_nox;
            bpat(Bp_full, t, t) += b_nox;
            bpat(Bp_full, f, t) -= b_nox;
            bpat(Bp_full, t, f) -= b_nox;

            // B'': full -imag(Ybus)
            // Wait: B'' also filled cleanly from Ybus_im below!
        } else {
            // BX: B' uses r and x, no charging/shunts, with tap
            bpat(Bp_full, f, f) += b_rx / tr;
            bpat(Bp_full, t, t) += b_rx / tr;
            bpat(Bp_full, f, t) -= b_rx / tr;
            bpat(Bp_full, t, f) -= b_rx / tr;

            // B'': ignores R (1/X), includes tap and charging
            bpat(Bpp_full, f, f) += b_nox / (tr * tr) - Bh / (tr * tr);
            bpat(Bpp_full, t, t) += b_nox - Bh;
            bpat(Bpp_full, f, t) -= b_nox / tr;
            bpat(Bpp_full, t, f) -= b_nox / tr;
        }
    }

    if (!is_bx) {
        // XB B'': -imag(Ybus) directly (already includes taps, charging, and bus shunts)
        for (int c = 0; c < n; ++c)
            for (int r = 0; r < n; ++r)
                Bpp_full[static_cast<size_t>(c) * n + r] = -sys.ybus_im[static_cast<size_t>(c) * n + r];
    } else {
        for (int b = 1; b <= n; ++b)
            bpat(Bpp_full, b, b) -= sys.b_shunt[static_cast<size_t>(b - 1)];
    }

    std::vector<double> Bp(static_cast<size_t>(nD) * nD, 0.0);
    std::vector<double> Bpp(static_cast<size_t>(nV) * nV, 0.0);
    std::vector<int> piv_p(static_cast<size_t>(std::max(1, nD)), 0);
    std::vector<int> piv_pp(static_cast<size_t>(std::max(1, nV)), 0);

    for (int j = 0; j < nD; ++j) {
        const int bj = sys.delta_idx[static_cast<size_t>(j)];
        for (int i = 0; i < nD; ++i) {
            const int bi = sys.delta_idx[static_cast<size_t>(i)];
            Bp[static_cast<size_t>(j) * nD + i] = Bp_full[static_cast<size_t>(bj - 1) * n + (bi - 1)];
        }
    }
    for (int j = 0; j < nV; ++j) {
        const int bj = sys.v_idx[static_cast<size_t>(j)];
        for (int i = 0; i < nV; ++i) {
            const int bi = sys.v_idx[static_cast<size_t>(i)];
            Bpp[static_cast<size_t>(j) * nV + i] = Bpp_full[static_cast<size_t>(bj - 1) * n + (bi - 1)];
        }
    }

    if (nD > 0 && math::lu_factor(Bp.data(), nD, piv_p.data()) != OK) {
        out.error_message = "FDLF B' matrix is singular";
        return ERR_SINGULAR;
    }
    if (nV > 0 && math::lu_factor(Bpp.data(), nV, piv_pp.data()) != OK) {
        out.error_message = "FDLF B'' matrix is singular";
        return ERR_SINGULAR;
    }

    std::vector<double> x(static_cast<size_t>(sys.n_total));
    for (int i = 0; i < nD; ++i)
        x[static_cast<size_t>(i)] = deg2rad(sys.angle_spec_deg[static_cast<size_t>(sys.delta_idx[static_cast<size_t>(i)] - 1)]);
    for (int i = 0; i < nV; ++i)
        x[static_cast<size_t>(nD + i)] = sys.v_spec[static_cast<size_t>(sys.v_idx[static_cast<size_t>(i)] - 1)];

    std::vector<double> V(static_cast<size_t>(n)), delta(static_cast<size_t>(n));
    std::vector<double> Pc(static_cast<size_t>(n)), Qc(static_cast<size_t>(n));
    std::vector<double> dp(static_cast<size_t>(nD)), dq(static_cast<size_t>(nV));
    std::vector<double> history;

    bool conv = false;
    int used_iters = 0;
    double l2 = 0.0, linf = 0.0;

    auto eval_both = [&]() {
        state_to_v_delta(sys, x, delta, V);
        calculate_power_injections(sys, V, delta, Pc, Qc);
        double s2 = 0.0, sinf = 0.0;
        for (int i = 0; i < nD; ++i) {
            const int b = sys.delta_idx[static_cast<size_t>(i)] - 1;
            const double d = sys.p_net[static_cast<size_t>(b)] - Pc[static_cast<size_t>(b)];
            s2 += d * d;
            sinf = std::max(sinf, std::fabs(d));
        }
        for (int i = 0; i < nV; ++i) {
            const int b = sys.v_idx[static_cast<size_t>(i)] - 1;
            const double d = sys.q_net[static_cast<size_t>(b)] - Qc[static_cast<size_t>(b)];
            s2 += d * d;
            sinf = std::max(sinf, std::fabs(d));
        }
        l2 = std::sqrt(s2);
        linf = sinf;
    };

    for (int it = 0; it < max_it; ++it) {
        eval_both();
        history.push_back(l2);
        if (!std::isfinite(l2)) {
            out.error_message = "FDLF produced non-finite mismatch";
            break;
        }
        if (l2 < cfg.tol) {
            conv = true;
            used_iters = it;
            break;
        }
        used_iters = it + 1;

        // P-theta half step
        if (nD > 0) {
            for (int i = 0; i < nD; ++i) {
                const int b = sys.delta_idx[static_cast<size_t>(i)] - 1;
                dp[static_cast<size_t>(i)] = (sys.p_net[static_cast<size_t>(b)] - Pc[static_cast<size_t>(b)]) /
                                             V[static_cast<size_t>(b)];
            }
            if (math::lu_solve(Bp.data(), nD, piv_p.data(), dp.data()) != OK) break;
            for (int i = 0; i < nD; ++i) x[static_cast<size_t>(i)] += dp[static_cast<size_t>(i)];
        }

        // Q-V half step with updated angles
        if (nV > 0) {
            state_to_v_delta(sys, x, delta, V);
            calculate_power_injections(sys, V, delta, Pc, Qc);
            for (int i = 0; i < nV; ++i) {
                const int b = sys.v_idx[static_cast<size_t>(i)] - 1;
                dq[static_cast<size_t>(i)] = (sys.q_net[static_cast<size_t>(b)] - Qc[static_cast<size_t>(b)]) /
                                             V[static_cast<size_t>(b)];
            }
            if (math::lu_solve(Bpp.data(), nV, piv_pp.data(), dq.data()) != OK) break;
            for (int i = 0; i < nV; ++i) x[static_cast<size_t>(nD + i)] += dq[static_cast<size_t>(i)];
        }
    }

    if (!conv && out.error_message.empty())
        out.error_message = "FDLF exceeded max iterations";
    finalize_pf_results(sys, V, delta, cfg, conv, false, used_iters, l2, linf,
                        std::move(history), Pc, Qc, out);
    return conv ? OK : ERR_CONVERGENCE;
}

int solve_dc_pf(const PfPreparedSystem& sys, const PfConfig& cfg, PfResult& out) {
    const int n = sys.num_buses;
    const int m = sys.num_lines;
    const int nD = sys.n_delta;

    std::vector<double> B_full(static_cast<size_t>(n) * n, 0.0);
    std::vector<double> P_shift(static_cast<size_t>(n), 0.0);
    auto bat = [&](int r1, int c1) -> double& {
        return B_full[static_cast<size_t>(c1 - 1) * n + (r1 - 1)];
    };

    for (int i = 1; i <= m; ++i) {
        const int f = sys.line_from_idx[static_cast<size_t>(i - 1)];
        const int t = sys.line_to_idx[static_cast<size_t>(i - 1)];
        const double X = at(sys.line_data_7.data(), m, i, 4);
        double tr = at(sys.line_data_7.data(), m, i, 6);
        const double ps_deg = at(sys.line_data_7.data(), m, i, 7);
        if (tr == 0.0) tr = 1.0;
        const double b = (std::fabs(X) > 1e-12) ? (1.0 / (X * tr)) : 0.0;
        bat(f, f) += b;
        bat(t, t) += b;
        bat(f, t) -= b;
        bat(t, f) -= b;
        const double psh = b * deg2rad(ps_deg);
        // P_f += b * (-ps_rad), P_t += b * (+ps_rad) moved to RHS as -P_shift_inj
        P_shift[static_cast<size_t>(f - 1)] += -psh;
        P_shift[static_cast<size_t>(t - 1)] += psh;
    }

    std::vector<double> V(static_cast<size_t>(n));
    std::vector<double> delta(static_cast<size_t>(n), 0.0);
    for (int b = 0; b < n; ++b) {
        V[static_cast<size_t>(b)] = (sys.bus_type[static_cast<size_t>(b)] != static_cast<int>(BusType::PQ))
            ? sys.v_spec[static_cast<size_t>(b)] : 1.0;
    }
    for (int s = 0; s < sys.n_slack; ++s) {
        const int b = sys.slack_buses[static_cast<size_t>(s)] - 1;
        delta[static_cast<size_t>(b)] = deg2rad(sys.angle_spec_deg[static_cast<size_t>(b)]);
    }

    bool conv = true;
    if (nD > 0) {
        std::vector<double> B_red(static_cast<size_t>(nD) * nD, 0.0);
        std::vector<double> rhs(static_cast<size_t>(nD), 0.0);
        for (int j = 0; j < nD; ++j) {
            const int bj = sys.delta_idx[static_cast<size_t>(j)];
            for (int i = 0; i < nD; ++i) {
                const int bi = sys.delta_idx[static_cast<size_t>(i)];
                B_red[static_cast<size_t>(j) * nD + i] = B_full[static_cast<size_t>(bj - 1) * n + (bi - 1)];
            }
        }
        for (int i = 0; i < nD; ++i) {
            const int bi = sys.delta_idx[static_cast<size_t>(i)];
            double slack_term = 0.0;
            for (int s = 0; s < sys.n_slack; ++s) {
                const int bs = sys.slack_buses[static_cast<size_t>(s)];
                slack_term += B_full[static_cast<size_t>(bs - 1) * n + (bi - 1)] * delta[static_cast<size_t>(bs - 1)];
            }
            rhs[static_cast<size_t>(i)] = sys.p_net[static_cast<size_t>(bi - 1)] -
                                          sys.g_shunt[static_cast<size_t>(bi - 1)] -
                                          P_shift[static_cast<size_t>(bi - 1)] -
                                          slack_term;
        }
        std::vector<int> piv(static_cast<size_t>(nD), 0);
        if (math::lu_factor(B_red.data(), nD, piv.data()) != OK ||
            math::lu_solve(B_red.data(), nD, piv.data(), rhs.data()) != OK) {
            out.error_message = "DC PF matrix B_dc is singular";
            return ERR_SINGULAR;
        }
        for (int i = 0; i < nD; ++i)
            delta[static_cast<size_t>(sys.delta_idx[static_cast<size_t>(i)] - 1)] = rhs[static_cast<size_t>(i)];
    }

    // DC P injections + linear mismatch check
    std::vector<double> Pc(static_cast<size_t>(n), 0.0), Qc(static_cast<size_t>(n), 0.0);
    double s2 = 0.0, sinf = 0.0;
    for (int i = 1; i <= n; ++i) {
        double p = sys.g_shunt[static_cast<size_t>(i - 1)] + P_shift[static_cast<size_t>(i - 1)];
        for (int j = 1; j <= n; ++j)
            p += B_full[static_cast<size_t>(j - 1) * n + (i - 1)] * delta[static_cast<size_t>(j - 1)];
        Pc[static_cast<size_t>(i - 1)] = p;
    }
    for (int i = 0; i < nD; ++i) {
        const int b = sys.delta_idx[static_cast<size_t>(i)] - 1;
        const double d = sys.p_net[static_cast<size_t>(b)] - Pc[static_cast<size_t>(b)];
        s2 += d * d;
        sinf = std::max(sinf, std::fabs(d));
    }

    finalize_pf_results(sys, V, delta, cfg, conv, true, 1, std::sqrt(s2), sinf,
                        {std::sqrt(s2)}, Pc, Qc, out);
    // Override line_flow_p with DC active power formula for consistency
    for (int i = 1; i <= m; ++i) {
        const int f = sys.line_from_idx[static_cast<size_t>(i - 1)] - 1;
        const int t = sys.line_to_idx[static_cast<size_t>(i - 1)] - 1;
        const double X = at(sys.line_data_7.data(), m, i, 4);
        double tr = at(sys.line_data_7.data(), m, i, 6);
        const double ps_deg = at(sys.line_data_7.data(), m, i, 7);
        if (tr == 0.0) tr = 1.0;
        const double b = (std::fabs(X) > 1e-12) ? (1.0 / (X * tr)) : 0.0;
        out.line_flow_p[static_cast<size_t>(i - 1)] =
            b * (delta[static_cast<size_t>(f)] - delta[static_cast<size_t>(t)] - deg2rad(ps_deg));
        out.line_flow_q[static_cast<size_t>(i - 1)] = 0.0;
        out.line_loss_p[static_cast<size_t>(i - 1)] = 0.0;
        out.line_loss_q[static_cast<size_t>(i - 1)] = 0.0;
    }
    return OK;
}

} // namespace

int prepare_pf_system(const NetworkModel& net, const PfConfig& cfg,
                      PfPreparedSystem& sys, std::string& err_out) {
    using cdouble = std::complex<double>;
    err_out.clear();
    const int n = net.num_buses();
    const int ml = net.num_branches();
    if (n < 1 || ml < 1) {
        err_out = "network must have >= 1 bus and >= 1 branch";
        return ERR_INPUT;
    }

    NetworkModel copy = net;
    if (!copy.has_raw_pf_tables ||
        static_cast<int>(copy.raw_pf_bus_12.size()) != 12 * n ||
        static_cast<int>(copy.raw_pf_line_7.size()) != 7 * ml) {
        copy.sync_tables_from_specs();
    }

    sys = PfPreparedSystem{};
    sys.num_buses = n;
    sys.num_lines = ml;
    sys.bus_data_12 = copy.raw_pf_bus_12;
    sys.line_data_7 = copy.raw_pf_line_7;
    double* bus = sys.bus_data_12.data();
    double* line = sys.line_data_7.data();

    // Validate duplicate bus ids & exactly one slack bus
    for (int i = 1; i <= n; ++i) {
        for (int j = i + 1; j <= n; ++j) {
            if (at(bus, n, i, 1) == at(bus, n, j, 1)) {
                err_out = "duplicate bus id in bus table";
                return ERR_INPUT;
            }
        }
    }
    int nslack = 0;
    for (int r = 1; r <= n; ++r) {
        const double t = at(bus, n, r, 2);
        if (t == 1.0) ++nslack;
        if (t != 1.0 && t != 2.0 && t != 3.0) {
            err_out = "invalid bus type (must be 1=Slack, 2=PV, 3=PQ)";
            return ERR_INPUT;
        }
        if (!(at(bus, n, r, 3) > 0.0)) {
            err_out = "bus V_spec must be positive";
            return ERR_INPUT;
        }
        if (!(at(bus, n, r, 11) <= at(bus, n, r, 12))) {
            err_out = "bus Qmin must be <= Qmax";
            return ERR_INPUT;
        }
    }
    if (nslack != 1) {
        err_out = "exactly one slack bus required";
        return ERR_INPUT;
    }

    sys.line_from_idx.resize(static_cast<size_t>(ml));
    sys.line_to_idx.resize(static_cast<size_t>(ml));
    for (int i = 1; i <= ml; ++i) {
        if (at(line, ml, i, 3) == 0.0 && at(line, ml, i, 4) == 0.0) {
            err_out = "zero impedance branch encountered";
            return ERR_INPUT;
        }
        if (at(line, ml, i, 6) == 0.0) at_ref(line, ml, i, 6) = 1.0;
        const double f = at(line, ml, i, 1);
        const double t = at(line, ml, i, 2);
        int fi = 0, ti = 0;
        for (int b = 1; b <= n; ++b) {
            const double id = at(bus, n, b, 1);
            if (fi == 0 && id == f) fi = b;
            if (ti == 0 && id == t) ti = b;
        }
        if (fi == 0 || ti == 0) {
            err_out = "branch references unknown bus id";
            return ERR_INPUT;
        }
        sys.line_from_idx[static_cast<size_t>(i - 1)] = fi;
        sys.line_to_idx[static_cast<size_t>(i - 1)] = ti;
    }

    sys.ybus_re.assign(static_cast<size_t>(n) * n, 0.0);
    sys.ybus_im.assign(static_cast<size_t>(n) * n, 0.0);
    for (int i = 1; i <= ml; ++i) {
        const int from = sys.line_from_idx[static_cast<size_t>(i - 1)];
        const int to = sys.line_to_idx[static_cast<size_t>(i - 1)];
        const double R = at(line, ml, i, 3);
        const double X = at(line, ml, i, 4);
        const double Bh = at(line, ml, i, 5);
        const double tr = at(line, ml, i, 6);
        const double ps = at(line, ml, i, 7);

        const cdouble tap(tr * std::cos(deg2rad(ps)), tr * std::sin(deg2rad(ps)));
        const cdouble tapc = std::conj(tap);
        const cdouble y_series = 1.0 / cdouble(R, X);
        const cdouble y_shunt(0.0, Bh);

        {
            const cdouble v = (y_series + y_shunt) / (tap * tapc);
            const size_t k = static_cast<size_t>(from - 1) * n + (from - 1);
            sys.ybus_re[k] += v.real();
            sys.ybus_im[k] += v.imag();
        }
        {
            const cdouble v = y_series + y_shunt;
            const size_t k = static_cast<size_t>(to - 1) * n + (to - 1);
            sys.ybus_re[k] += v.real();
            sys.ybus_im[k] += v.imag();
        }
        {
            const cdouble v = -y_series / tapc;
            const size_t k = static_cast<size_t>(from - 1) * n + (to - 1);
            sys.ybus_re[k] += v.real();
            sys.ybus_im[k] += v.imag();
        }
        {
            const cdouble v = -y_series / tap;
            const size_t k = static_cast<size_t>(to - 1) * n + (from - 1);
            sys.ybus_re[k] += v.real();
            sys.ybus_im[k] += v.imag();
        }
    }
    for (int i = 1; i <= n; ++i) {
        const size_t k = static_cast<size_t>(i - 1) * n + (i - 1);
        sys.ybus_re[k] += at(bus, n, i, 9);
        sys.ybus_im[k] += at(bus, n, i, 10);
    }

    sys.v_spec.resize(static_cast<size_t>(n));
    sys.angle_spec_deg.resize(static_cast<size_t>(n));
    sys.p_gen.resize(static_cast<size_t>(n));
    sys.q_gen.resize(static_cast<size_t>(n));
    sys.p_load.resize(static_cast<size_t>(n));
    sys.q_load.resize(static_cast<size_t>(n));
    sys.g_shunt.resize(static_cast<size_t>(n));
    sys.b_shunt.resize(static_cast<size_t>(n));
    sys.q_min.resize(static_cast<size_t>(n));
    sys.q_max.resize(static_cast<size_t>(n));
    sys.p_net.resize(static_cast<size_t>(n));
    sys.q_net.resize(static_cast<size_t>(n));
    sys.ext_ids.resize(static_cast<size_t>(n));
    sys.bus_type.resize(static_cast<size_t>(n));

    for (int r = 1; r <= n; ++r) {
        const size_t i = static_cast<size_t>(r - 1);
        sys.ext_ids[i] = at(bus, n, r, 1);
        const int bt = static_cast<int>(at(bus, n, r, 2));
        sys.bus_type[i] = bt;
        if (bt == 1) sys.slack_buses.push_back(r);
        else if (bt == 2) sys.pv_buses.push_back(r);
        else sys.pq_buses.push_back(r);

        sys.v_spec[i] = at(bus, n, r, 3);
        sys.angle_spec_deg[i] = at(bus, n, r, 4);
        sys.p_gen[i] = at(bus, n, r, 5);
        sys.q_gen[i] = at(bus, n, r, 6);
        sys.p_load[i] = at(bus, n, r, 7);
        sys.q_load[i] = at(bus, n, r, 8);
        sys.g_shunt[i] = at(bus, n, r, 9);
        sys.b_shunt[i] = at(bus, n, r, 10);
        sys.q_min[i] = at(bus, n, r, 11);
        sys.q_max[i] = at(bus, n, r, 12);
        sys.p_net[i] = sys.p_gen[i] - sys.p_load[i];
        sys.q_net[i] = sys.q_gen[i] - sys.q_load[i];
    }

    sys.delta_idx = sys.pv_buses;
    sys.delta_idx.insert(sys.delta_idx.end(), sys.pq_buses.begin(), sys.pq_buses.end());
    sys.v_idx = sys.pq_buses;

    sys.n_slack = static_cast<int>(sys.slack_buses.size());
    sys.n_pv = static_cast<int>(sys.pv_buses.size());
    sys.n_pq = static_cast<int>(sys.pq_buses.size());
    sys.n_delta = sys.n_pv + sys.n_pq;
    sys.n_v = sys.n_pq;
    sys.n_total = sys.n_delta + sys.n_v;
    (void)cfg;
    return OK;
}

int calculate_power_injections(const PfPreparedSystem& sys,
                               const std::vector<double>& V,
                               const std::vector<double>& delta,
                               std::vector<double>& Pc,
                               std::vector<double>& Qc) {
    const int n = sys.num_buses;
    Pc.resize(static_cast<size_t>(n));
    Qc.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        double sum_p = 0.0, sum_q = 0.0;
        for (int j = 0; j < n; ++j) {
            const double d_ij = delta[static_cast<size_t>(i)] - delta[static_cast<size_t>(j)];
            const size_t k = static_cast<size_t>(j) * static_cast<size_t>(n) + static_cast<size_t>(i);
            const double G = sys.ybus_re[k];
            const double B = sys.ybus_im[k];
            sum_p += V[static_cast<size_t>(j)] * (G * std::cos(d_ij) + B * std::sin(d_ij));
            sum_q += V[static_cast<size_t>(j)] * (G * std::sin(d_ij) - B * std::cos(d_ij));
        }
        Pc[static_cast<size_t>(i)] = V[static_cast<size_t>(i)] * sum_p;
        Qc[static_cast<size_t>(i)] = V[static_cast<size_t>(i)] * sum_q;
    }
    return OK;
}

int solve_power_flow(const NetworkModel& net, const PfConfig& cfg, PfResult& res_out) {
    res_out = PfResult{};
    res_out.method = cfg.method;
    PfPreparedSystem sys;
    std::string err;
    const int prc = prepare_pf_system(net, cfg, sys, err);
    if (prc != OK) {
        res_out.error_message = err;
        return prc;
    }

    switch (cfg.method) {
        case PfMethod::NewtonRaphson:
            return solve_newton(sys, cfg, false, res_out);
        case PfMethod::DampedNewton:
            return solve_newton(sys, cfg, true, res_out);
        case PfMethod::GaussSeidel:
            return solve_gauss_seidel(sys, cfg, res_out);
        case PfMethod::FastDecoupledXB:
            return solve_fast_decoupled(sys, cfg, false, res_out);
        case PfMethod::FastDecoupledBX:
            return solve_fast_decoupled(sys, cfg, true, res_out);
        case PfMethod::DcPowerFlow:
            return solve_dc_pf(sys, cfg, res_out);
    }
    res_out.error_message = "unknown PF method";
    return ERR_INPUT;
}

} // namespace gfl::net
