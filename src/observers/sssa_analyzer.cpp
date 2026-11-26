#include "observers/sssa_analyzer.h"

#include "devices/ibr_dual.h"
#include "math/eig.h"
#include "math/linalg.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace gfl::obs {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647693;

bool lm_solve_from(const dev::DeviceRuntimeAllocation& alloc,
                   std::vector<double>& xv,
                   std::vector<double>& yv,
                   const std::vector<int>& sg_online,
                   const std::vector<int>& ibr_online,
                   const std::vector<IbrMode>& ibr_mode,
                   const std::vector<double>& u_saved,
                   const ResidualFn& eval_fg,
                   double blend,
                   bool continuation,
                   std::vector<double>& u_override_out) {
    const int nxv = alloc.nx_dyn;
    const int nyv = 2 * alloc.n_bus;
    const int nall = nxv + nyv;

    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)]) continue;
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset;
        const int bb = ibr.bus_idx;
        const double vr = yv[static_cast<size_t>(2 * bb)];
        const double vi = yv[static_cast<size_t>(2 * bb + 1)];
        double er = 0.0, ei = 0.0;
        if (dev::ibr_dual_current(&xv[static_cast<size_t>(bo)], ibr_mode[static_cast<size_t>(q)], 1,
                                  ibr.resolved_params, er, ei) != OK) {
            continue;
        }
        const double P = blend * (vr * er + vi * ei);
        const double Q = blend * (vi * er - vr * ei);
        double xe[dev::kIbrDualNx];
        const int rc = (ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM)
            ? dev::ibr_dual_equilibrium_gfm_vi(vr, vi, P, Q, ibr.resolved_params, xe, &ibr.spec.vi)
            : dev::ibr_dual_equilibrium_gfl(vr, vi, P, Q, ibr.resolved_params, xe);
        if (rc == OK) {
            for (int j = 0; j < dev::kIbrDualNx; ++j) xv[static_cast<size_t>(bo + j)] = xe[j];
        }
    }

    u_override_out = u_saved;
    if (blend < 1.0 && continuation) {
        for (int q = 0; q < alloc.n_ibr; ++q) {
            if (!ibr_online[static_cast<size_t>(q)]) continue;
            const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
            const int bo = ibr.state_offset;
            const int bb = ibr.bus_idx;
            const double vr = yv[static_cast<size_t>(2 * bb)];
            const double vi = yv[static_cast<size_t>(2 * bb + 1)];
            double er = 0.0, ei = 0.0;
            if (dev::ibr_dual_current(&xv[static_cast<size_t>(bo)], ibr_mode[static_cast<size_t>(q)], 1,
                                      ibr.resolved_params, er, ei) != OK) {
                continue;
            }
            const double p_now = vr * er + vi * ei;
            const double q_now = vi * er - vr * ei;
            u_override_out[static_cast<size_t>(q * 3 + 0)] =
                blend * u_saved[static_cast<size_t>(q * 3 + 0)] + (1.0 - blend) * p_now;
            u_override_out[static_cast<size_t>(q * 3 + 1)] =
                blend * u_saved[static_cast<size_t>(q * 3 + 1)] + (1.0 - blend) * q_now;
        }
    }

    std::vector<double> z(static_cast<size_t>(nall), 0.0);
    for (int k = 0; k < nxv; ++k) z[static_cast<size_t>(k)] = xv[static_cast<size_t>(k)];
    for (int k = 0; k < nyv; ++k) z[static_cast<size_t>(nxv + k)] = yv[static_cast<size_t>(k)];

    // Principal-branch angle re-referencing across multi-turn transients
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int off = sg.state_offset;
        const int bb = sg.bus_idx;
        const double vr = z[static_cast<size_t>(nxv + 2 * bb)];
        const double vi = z[static_cast<size_t>(nxv + 2 * bb + 1)];
        if (std::hypot(vr, vi) <= 0.0) continue;
        const double ph = std::atan2(vi, vr);
        if (sg.spec.model == SgModelType::Kundur6) {
            double& th_hat = z[static_cast<size_t>(off + 8)];
            const long kk = static_cast<long>(std::floor((th_hat - ph + kPi) / kTwoPi));
            th_hat -= static_cast<double>(kk) * kTwoPi;
            z[static_cast<size_t>(off)] -= static_cast<double>(kk) * kTwoPi;
        } else {
            double& dl = z[static_cast<size_t>(off)];
            const long kk = static_cast<long>(std::floor((dl - ph + kPi) / kTwoPi));
            dl -= static_cast<double>(kk) * kTwoPi;
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)]) continue;
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset;
        const int bb = ibr.bus_idx;
        const double vr = z[static_cast<size_t>(nxv + 2 * bb)];
        const double vi = z[static_cast<size_t>(nxv + 2 * bb + 1)];
        if (std::hypot(vr, vi) <= 0.0) continue;
        const double ph = std::atan2(vi, vr);
        const int slot = (ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) ? 9 : 3;
        double& th = z[static_cast<size_t>(bo + slot)];
        const long kk = static_cast<long>(std::floor((th - ph + kPi) / kTwoPi));
        th -= static_cast<double>(kk) * kTwoPi;
    }

    std::vector<double> r0(static_cast<size_t>(nall), 0.0), rp(static_cast<size_t>(nall), 0.0);
    std::vector<double> J(static_cast<size_t>(nall) * static_cast<size_t>(nall), 0.0);
    std::vector<double> dz(static_cast<size_t>(nall), 0.0);
    std::vector<int> piv(static_cast<size_t>(nall), 0);
    std::vector<double> fx(static_cast<size_t>(nxv)), gx(static_cast<size_t>(nyv));
    std::vector<double> xtmp(static_cast<size_t>(nxv)), ytmp(static_cast<size_t>(nyv));

    constexpr double kEps = 3e-6;
    double tol_equil = 1e-10;
    std::vector<int> rows_fixed;

    const std::vector<double>* u_ptr = (blend < 1.0 && continuation) ? &u_override_out : nullptr;
    for (int it = 0; it < 40; ++it) {
        for (int k = 0; k < nxv; ++k) xtmp[static_cast<size_t>(k)] = z[static_cast<size_t>(k)];
        for (int k = 0; k < nyv; ++k) ytmp[static_cast<size_t>(k)] = z[static_cast<size_t>(nxv + k)];
        if (!eval_fg(xtmp, ytmp, u_ptr, fx, gx)) return false;
        double nrm = 0.0;
        for (int k = 0; k < nxv; ++k) {
            r0[static_cast<size_t>(k)] = fx[static_cast<size_t>(k)];
            nrm = std::max(nrm, std::fabs(r0[static_cast<size_t>(k)]));
        }
        for (int k = 0; k < nyv; ++k) {
            r0[static_cast<size_t>(nxv + k)] = gx[static_cast<size_t>(k)];
            nrm = std::max(nrm, std::fabs(r0[static_cast<size_t>(nxv + k)]));
        }
        if (!std::isfinite(nrm)) return false;
        if (nrm <= 1e-10) break;
        if (it == 0) {
            double fscale = 1e-6;
            for (int k = 0; k < nxv; ++k) fscale = std::max(fscale, std::fabs(fx[static_cast<size_t>(k)]));
            tol_equil = 1e-9 * fscale;
        }
        if (it == 39) return false;

        for (int j = 0; j < nall; ++j) {
            std::vector<double> zp(z);
            zp[static_cast<size_t>(j)] += kEps;
            for (int k = 0; k < nxv; ++k) xtmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(k)];
            for (int k = 0; k < nyv; ++k) ytmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(nxv + k)];
            if (!eval_fg(xtmp, ytmp, u_ptr, fx, gx)) return false;
            for (int k = 0; k < nxv; ++k) rp[static_cast<size_t>(k)] = fx[static_cast<size_t>(k)];
            for (int k = 0; k < nyv; ++k) rp[static_cast<size_t>(nxv + k)] = gx[static_cast<size_t>(k)];
            for (int i = 0; i < nall; ++i) {
                const double d = (rp[static_cast<size_t>(i)] - r0[static_cast<size_t>(i)]) / kEps;
                if (!std::isfinite(d)) return false;
                J[static_cast<size_t>(j) * nall + i] = d;
            }
        }

        std::vector<int> rows;
        rows.reserve(static_cast<size_t>(nall));
        for (int i = 0; i < nall; ++i) {
            double rmax = 0.0;
            for (int j = 0; j < nall; ++j) {
                rmax = std::max(rmax, std::fabs(J[static_cast<size_t>(j) * nall + i]));
            }
            if (rmax > 1e-12) rows.push_back(i);
        }
        if (it == 0) {
            rows_fixed = rows;
        } else {
            for (int rw : rows) {
                if (std::find(rows_fixed.begin(), rows_fixed.end(), rw) == rows_fixed.end()) {
                    rows_fixed.push_back(rw);
                }
            }
            rows = rows_fixed;
        }

        const int nr = static_cast<int>(rows.size());
        double nlive = 0.0;
        for (int k = 0; k < nr; ++k) {
            nlive = std::max(nlive, std::fabs(r0[static_cast<size_t>(rows[static_cast<size_t>(k)])]));
        }
        if (nlive <= tol_equil) break;

        std::vector<double> JtJ(static_cast<size_t>(nall) * static_cast<size_t>(nall), 0.0);
        std::vector<double> Jtr(static_cast<size_t>(nall), 0.0);
        for (int a = 0; a < nall; ++a) {
            for (int b = 0; b <= a; ++b) {
                double acc = 0.0;
                for (int k = 0; k < nr; ++k) {
                    const int i = rows[static_cast<size_t>(k)];
                    acc += J[static_cast<size_t>(a) * nall + i] * J[static_cast<size_t>(b) * nall + i];
                }
                JtJ[static_cast<size_t>(b) * nall + a] = acc;
                JtJ[static_cast<size_t>(a) * nall + b] = acc;
            }
            double acc = 0.0;
            for (int k = 0; k < nr; ++k) {
                const int i = rows[static_cast<size_t>(k)];
                acc += J[static_cast<size_t>(a) * nall + i] * r0[static_cast<size_t>(i)];
            }
            Jtr[static_cast<size_t>(a)] = acc;
        }
        double jscale = 0.0;
        for (int a = 0; a < nall; ++a) {
            jscale = std::max(jscale, std::fabs(JtJ[static_cast<size_t>(a) * nall + a]));
        }
        if (!(jscale > 0.0)) return false;

        double lambda = 1e-10 * jscale;
        double best = nlive;
        bool lm_ok = false;
        std::vector<double> zp2(z);
        for (int lm = 0; lm < 12; ++lm) {
            std::vector<double> Jc(JtJ);
            for (int a = 0; a < nall; ++a) Jc[static_cast<size_t>(a) * nall + a] += lambda;
            for (int a = 0; a < nall; ++a) dz[static_cast<size_t>(a)] = -Jtr[static_cast<size_t>(a)];
            if (math::lu_factor(Jc.data(), nall, piv.data()) == OK &&
                math::lu_solve(Jc.data(), nall, piv.data(), dz.data()) == OK) {
                for (int i = 0; i < nall; ++i) zp2[static_cast<size_t>(i)] = z[static_cast<size_t>(i)] + dz[static_cast<size_t>(i)];
                for (int k = 0; k < nxv; ++k) xtmp[static_cast<size_t>(k)] = zp2[static_cast<size_t>(k)];
                for (int k = 0; k < nyv; ++k) ytmp[static_cast<size_t>(k)] = zp2[static_cast<size_t>(nxv + k)];
                if (eval_fg(xtmp, ytmp, u_ptr, fx, gx)) {
                    double nt = 0.0;
                    for (int k = 0; k < nr; ++k) {
                        const int i = rows[static_cast<size_t>(k)];
                        const double v = (i < nxv) ? fx[static_cast<size_t>(i)] : gx[static_cast<size_t>(i - nxv)];
                        nt = std::max(nt, std::fabs(v));
                    }
                    if (std::isfinite(nt) && nt < best * (1.0 - 1e-10)) {
                        best = nt;
                        z = zp2;
                        lm_ok = true;
                        lambda = std::max(1e-14 * jscale, lambda * 0.3);
                        break;
                    }
                }
            }
            lambda *= 10.0;
        }
        if (nrm <= 1e-10) break;
        if (!lm_ok) return false;
    }

    for (int k = 0; k < nxv; ++k) xv[static_cast<size_t>(k)] = z[static_cast<size_t>(k)];
    for (int k = 0; k < nyv; ++k) yv[static_cast<size_t>(k)] = z[static_cast<size_t>(nxv + k)];
    return true;
}

} // namespace

bool schur_reduce_dae(const std::vector<double>& J, int nx, int ny,
                      std::vector<double>& ass) {
    if (nx <= 0 || ny <= 0 || static_cast<int>(J.size()) != (nx + ny) * (nx + ny)) {
        return false;
    }
    const int nall = nx + ny;
    auto Jb = [&](int r, int c) -> double {
        return J[static_cast<size_t>(c) * nall + r];
    };
    std::vector<double> Gy(static_cast<size_t>(ny) * ny, 0.0);
    for (int r = 0; r < ny; ++r) {
        for (int c = 0; c < ny; ++c) {
            Gy[static_cast<size_t>(c) * ny + r] = Jb(nx + r, nx + c);
        }
    }
    std::vector<int> piv(static_cast<size_t>(ny), 0);
    if (math::lu_factor(Gy.data(), ny, piv.data()) != OK) return false;

    std::vector<double> Z(static_cast<size_t>(ny) * nx, 0.0);
    std::vector<double> rhs(static_cast<size_t>(ny), 0.0);
    for (int c = 0; c < nx; ++c) {
        for (int r = 0; r < ny; ++r) rhs[static_cast<size_t>(r)] = Jb(nx + r, c);
        if (math::lu_solve(Gy.data(), ny, piv.data(), rhs.data()) != OK) return false;
        for (int r = 0; r < ny; ++r) Z[static_cast<size_t>(c) * ny + r] = rhs[static_cast<size_t>(r)];
    }

    ass.assign(static_cast<size_t>(nx) * nx, 0.0);
    for (int c = 0; c < nx; ++c) {
        for (int r = 0; r < nx; ++r) {
            double acc = Jb(r, c);
            for (int k = 0; k < ny; ++k) {
                acc -= Jb(r, nx + k) * Z[static_cast<size_t>(c) * ny + k];
            }
            ass[static_cast<size_t>(c) * nx + r] = acc;
        }
    }
    return true;
}

bool analyze_state_matrix(const std::vector<double>& ass,
                          int n,
                          const std::vector<double>* rotational_gauge,
                          double zeta_min_target,
                          SssaResult& out) {
    out = SssaResult{};
    if (n <= 0 || static_cast<int>(ass.size()) != n * n) return false;

    // Optional orthogonal quotient projection A_q = Q^T * A * Q removing rotational_gauge
    std::vector<double> mat = ass;
    int m = n;
    bool using_explicit_quotient = false;
    if (rotational_gauge && static_cast<int>(rotational_gauge->size()) == n && n >= 2) {
        double norm2 = 0.0;
        for (double v : *rotational_gauge) norm2 += v * v;
        if (norm2 > 0.0) {
            using_explicit_quotient = true;
            // Construct orthonormal basis Q (n x (n - 1)) orthogonal to unit gauge g_hat via Householder reflection
            std::vector<double> u = *rotational_gauge;
            const double gn = std::sqrt(norm2);
            for (double& v : u) v /= gn;
            const double alpha = (u[0] >= 0.0) ? -1.0 : 1.0;
            u[0] -= alpha;
            double unorm2 = 0.0;
            for (double v : u) unorm2 += v * v;
            // Householder matrix H = I - 2 * u * u^T / (u^T u); columns 1..n-1 form Q
            std::vector<double> Q(static_cast<size_t>(n) * (n - 1), 0.0);
            for (int col = 1; col < n; ++col) {
                for (int row = 0; row < n; ++row) {
                    const double e = (row == col) ? 1.0 : 0.0;
                    Q[static_cast<size_t>(col - 1) * n + row] = e - 2.0 * u[row] * u[col] / unorm2;
                }
            }
            m = n - 1;
            std::vector<double> AQ(static_cast<size_t>(n) * m, 0.0);
            for (int c = 0; c < m; ++c) {
                for (int r = 0; r < n; ++r) {
                    double acc = 0.0;
                    for (int k = 0; k < n; ++k) {
                        acc += ass[static_cast<size_t>(k) * n + r] * Q[static_cast<size_t>(c) * n + k];
                    }
                    AQ[static_cast<size_t>(c) * n + r] = acc;
                }
            }
            mat.assign(static_cast<size_t>(m) * m, 0.0);
            for (int c = 0; c < m; ++c) {
                for (int r = 0; r < m; ++r) {
                    double acc = 0.0;
                    for (int k = 0; k < n; ++k) {
                        acc += Q[static_cast<size_t>(r) * n + k] * AQ[static_cast<size_t>(c) * n + k];
                    }
                    mat[static_cast<size_t>(c) * m + r] = acc;
                }
            }
        }
    }

    std::vector<double> ev_re(static_cast<size_t>(m), 0.0), ev_im(static_cast<size_t>(m), 0.0);
    if (math::eigvals(mat.data(), m, ev_re.data(), ev_im.data()) != OK) {
        return false;
    }

    double an = 0.0;
    for (int i = 0; i < m; ++i) {
        double rmax = 0.0;
        for (int j = 0; j < m; ++j) rmax = std::max(rmax, std::fabs(mat[static_cast<size_t>(j) * m + i]));
        an = std::max(an, rmax);
    }
    const double re_tol = 1e-9 * std::max(1.0, an);

    // If caller didn't project via Householder, check structural rotational gauge like ts_stage2_ibr
    bool gauge_free = false;
    double amax = 0.0;
    for (int k = 0; k < m; ++k) {
        amax = std::max(amax, std::hypot(ev_re[static_cast<size_t>(k)], ev_im[static_cast<size_t>(k)]));
    }
    if (!using_explicit_quotient && rotational_gauge && static_cast<int>(rotational_gauge->size()) == n) {
        double ae = 0.0;
        int n_ang = 0;
        for (double v : *rotational_gauge) {
            if (v != 0.0) ++n_ang;
        }
        for (int i = 0; i < n; ++i) {
            double acc = 0.0;
            for (int j = 0; j < n; ++j) {
                acc += mat[static_cast<size_t>(j) * n + i] * (*rotational_gauge)[static_cast<size_t>(j)];
            }
            ae = std::max(ae, std::fabs(acc));
        }
        gauge_free = (n_ang >= 2) && (an > 0.0) && (ae <= 1e-5 * an);
    }

    double zmin = 1e300, remax = -1e300, fmin = 1e300, fcrit = 0.0, zcrit = 1e300;
    int nneg = 0;
    for (int k = 0; k < m; ++k) {
        const double re = ev_re[static_cast<size_t>(k)];
        const double im = ev_im[static_cast<size_t>(k)];
        const double mag = std::hypot(re, im);

        if (!using_explicit_quotient) {
            double rowmax = 0.0, colmax = 0.0;
            for (int i = 0; i < m; ++i) {
                rowmax = std::max(rowmax, std::fabs(mat[static_cast<size_t>(k) * m + i]));
                colmax = std::max(colmax, std::fabs(mat[static_cast<size_t>(i) * m + k]));
            }
            const double ascale = std::max(1.0, std::fabs(mat[static_cast<size_t>(k) * m + k]));
            if ((rowmax <= 1e-10 * ascale) || (colmax <= 1e-10 * ascale)) continue;
            if (gauge_free && std::fabs(im) <= 1e-12 && mag <= 1e-4 * amax) continue;
        } else {
            if (!(mag > 1e-12)) continue;
        }

        const double z = -re / mag;
        if (re > re_tol) ++nneg;
        const double f_hz = mag / kTwoPi;
        if (z < zcrit) { zcrit = z; fcrit = f_hz; }
        if (z < zmin) zmin = z;
        if (re > remax) remax = re;
        if (f_hz < fmin) fmin = f_hz;
    }

    if (zmin > 1e299) zmin = 1.0;
    out.valid = true;
    out.n_mode = m;
    out.n_neg = nneg;
    out.zeta_min = zmin;
    out.re_max = remax;
    out.f_min_hz = fmin;
    out.f_crit_hz = fcrit;
    out.zeta_crit = zcrit;
    out.passed = (nneg == 0 && zmin >= zeta_min_target);
    return true;
}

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
    double zeta_min_target) {
    SssaResult res;
    std::vector<double> xv(x_in), yv(y_in);
    std::vector<double> u_dummy;

    if (solve_equilibrium) {
        bool solved = lm_solve_from(alloc, xv, yv, sg_online, ibr_online, ibr_mode,
                                    u_live, eval_fg, 1.0, continuation, u_dummy);
        if (!solved && continuation) {
            std::vector<double> xc(xv), yc(yv);
            double lo = 0.0, hi = 1.0;
            int nfail = 0;
            for (int step = 0; step < 24 && nfail < 6; ++step) {
                const double mid = 0.5 * (lo + hi);
                std::vector<double> xt(xc), yt(yc);
                if (lm_solve_from(alloc, xt, yt, sg_online, ibr_online, ibr_mode,
                                  u_live, eval_fg, mid, continuation, u_dummy)) {
                    xc = xt;
                    yc = yt;
                    lo = mid;
                    nfail = 0;
                } else {
                    hi = mid;
                    ++nfail;
                }
            }
            if (lo >= 0.5) {
                xv = xc;
                yv = yc;
                solved = true;
            }
        }
        if (!solved) {
            res.fail_reason = "lm_solve_failed";
            return res;
        }
    }

    const int nxv = alloc.nx_dyn;
    const int nyv = 2 * alloc.n_bus;
    const int nall = nxv + nyv;
    std::vector<double> f0(static_cast<size_t>(nxv)), g0(static_cast<size_t>(nyv));
    if (!eval_fg(xv, yv, nullptr, f0, g0)) {
        res.fail_reason = "eval_fg_base_failed";
        return res;
    }

    std::vector<double> z0(static_cast<size_t>(nall), 0.0);
    for (int k = 0; k < nxv; ++k) z0[static_cast<size_t>(k)] = xv[static_cast<size_t>(k)];
    for (int k = 0; k < nyv; ++k) z0[static_cast<size_t>(nxv + k)] = yv[static_cast<size_t>(k)];

    constexpr double kEps = 3e-6;
    std::vector<double> J(static_cast<size_t>(nall) * nall, 0.0);
    std::vector<double> xtmp(static_cast<size_t>(nxv)), ytmp(static_cast<size_t>(nyv));
    std::vector<double> fp(static_cast<size_t>(nxv)), gp(static_cast<size_t>(nyv));
    for (int j = 0; j < nall; ++j) {
        std::vector<double> zp = z0;
        zp[static_cast<size_t>(j)] += kEps;
        for (int k = 0; k < nxv; ++k) xtmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(k)];
        for (int k = 0; k < nyv; ++k) ytmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(nxv + k)];
        if (!eval_fg(xtmp, ytmp, nullptr, fp, gp)) {
            res.fail_reason = "eval_fg_fd_failed";
            return res;
        }
        for (int i = 0; i < nxv; ++i) {
            const double d = (fp[static_cast<size_t>(i)] - f0[static_cast<size_t>(i)]) / kEps;
            if (!std::isfinite(d)) {
                res.fail_reason = "nonfinite_fx";
                return res;
            }
            J[static_cast<size_t>(j) * nall + i] = d;
        }
        for (int i = 0; i < nyv; ++i) {
            const double d = (gp[static_cast<size_t>(i)] - g0[static_cast<size_t>(i)]) / kEps;
            if (!std::isfinite(d)) {
                res.fail_reason = "nonfinite_gx";
                return res;
            }
            J[static_cast<size_t>(j) * nall + nxv + i] = d;
        }
    }

    std::vector<double> ass;
    if (!schur_reduce_dae(J, nxv, nyv, ass)) {
        res.fail_reason = "schur_reduce_failed";
        return res;
    }

    std::vector<double> gauge(static_cast<size_t>(nxv), 0.0);
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        gauge[static_cast<size_t>(sg.state_offset)] = 1.0;
        if (sg.spec.model == SgModelType::Kundur6) {
            gauge[static_cast<size_t>(sg.state_offset + 8)] = 1.0;
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)]) continue;
        const int bo = alloc.ibrs[static_cast<size_t>(q)].state_offset;
        const int slot = (ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) ? 9 : 3;
        gauge[static_cast<size_t>(bo + slot)] = 1.0;
    }

    // Legacy selector filters near-zero gauge mode via structural test without Householder basis change
    // Pass rotational_gauge via analyze_state_matrix using non-explicit gauge check:
    SssaResult out;
    // Direct Schur eigvals check mirroring ts_stage2_ibr lines 4232-4381:
    std::vector<double> ev_re(static_cast<size_t>(nxv), 0.0), ev_im(static_cast<size_t>(nxv), 0.0);
    if (math::eigvals(ass.data(), nxv, ev_re.data(), ev_im.data()) != OK) {
        res.fail_reason = "eigvals_failed";
        return res;
    }

    double ae = 0.0, an = 0.0;
    int n_ang = 0;
    for (double v : gauge) {
        if (v != 0.0) ++n_ang;
    }
    for (int i = 0; i < nxv; ++i) {
        double acc = 0.0, rmax = 0.0;
        for (int j = 0; j < nxv; ++j) {
            acc += ass[static_cast<size_t>(j) * nxv + i] * gauge[static_cast<size_t>(j)];
            rmax = std::max(rmax, std::fabs(ass[static_cast<size_t>(j) * nxv + i]));
        }
        ae = std::max(ae, std::fabs(acc));
        an = std::max(an, rmax);
    }
    const bool gauge_free = (n_ang >= 2) && (an > 0.0) && (ae <= 1e-5 * an);
    double amax = 0.0;
    for (int k = 0; k < nxv; ++k) amax = std::max(amax, std::hypot(ev_re[static_cast<size_t>(k)], ev_im[static_cast<size_t>(k)]));
    const double re_tol = 1e-9 * std::max(1.0, an);

    double zmin = 1e300, remax = -1e300, fmin = 1e300, fcrit = 0.0, zcrit = 1e300;
    int nneg = 0;
    for (int k = 0; k < nxv; ++k) {
        const double re = ev_re[static_cast<size_t>(k)], im = ev_im[static_cast<size_t>(k)];
        const double mag = std::hypot(re, im);
        double rowmax = 0.0, colmax = 0.0;
        for (int i = 0; i < nxv; ++i) {
            rowmax = std::max(rowmax, std::fabs(ass[static_cast<size_t>(k) * nxv + i]));
            colmax = std::max(colmax, std::fabs(ass[static_cast<size_t>(i) * nxv + k]));
        }
        const double ascale = std::max(1.0, std::fabs(ass[static_cast<size_t>(k) * nxv + k]));
        if ((rowmax <= 1e-10 * ascale) || (colmax <= 1e-10 * ascale)) continue;
        if (gauge_free && std::fabs(im) <= 1e-12 && mag <= 1e-4 * amax) continue;
        const double z = -re / mag;
        if (re > re_tol) ++nneg;
        const double f_hz = mag / kTwoPi;
        if (z < zcrit) { zcrit = z; fcrit = f_hz; }
        if (z < zmin) zmin = z;
        if (re > remax) remax = re;
        if (f_hz < fmin) fmin = f_hz;
    }
    if (zmin > 1e299) zmin = 1.0;
    out.valid = true;
    out.n_mode = nxv;
    out.n_neg = nneg;
    out.zeta_min = zmin;
    out.re_max = remax;
    out.f_min_hz = fmin;
    out.f_crit_hz = fcrit;
    out.zeta_crit = zcrit;
    out.passed = (nneg == 0 && zmin >= zeta_min_target);
    return out;
}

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
    bool continuation) {
    StateMatrixExport out;
    std::vector<double> xv(x_in), yv(y_in);
    std::vector<double> u_dummy;

    if (solve_equilibrium) {
        bool solved = lm_solve_from(alloc, xv, yv, sg_online, ibr_online, ibr_mode,
                                    u_live, eval_fg, 1.0, continuation, u_dummy);
        if (!solved && continuation) {
            std::vector<double> xc(xv), yc(yv);
            double lo = 0.0, hi = 1.0;
            int nfail = 0;
            for (int step = 0; step < 24 && nfail < 6; ++step) {
                const double mid = 0.5 * (lo + hi);
                std::vector<double> xt(xc), yt(yc);
                if (lm_solve_from(alloc, xt, yt, sg_online, ibr_online, ibr_mode,
                                  u_live, eval_fg, mid, continuation, u_dummy)) {
                    xc = xt;
                    yc = yt;
                    lo = mid;
                    nfail = 0;
                } else {
                    hi = mid;
                    ++nfail;
                }
            }
            if (lo >= 0.5) {
                xv = xc;
                yv = yc;
                solved = true;
            }
        }
        if (!solved) {
            out.fail_reason = "lm_solve_failed";
            return out;
        }
    }

    const int nxv = alloc.nx_dyn;
    const int nyv = 2 * alloc.n_bus;
    const int nall = nxv + nyv;
    std::vector<double> f0(static_cast<size_t>(nxv)), g0(static_cast<size_t>(nyv));
    if (!eval_fg(xv, yv, nullptr, f0, g0)) {
        out.fail_reason = "eval_fg_base_failed";
        return out;
    }

    std::vector<double> z0(static_cast<size_t>(nall), 0.0);
    for (int k = 0; k < nxv; ++k) z0[static_cast<size_t>(k)] = xv[static_cast<size_t>(k)];
    for (int k = 0; k < nyv; ++k) z0[static_cast<size_t>(nxv + k)] = yv[static_cast<size_t>(k)];

    constexpr double kEps = 3e-6;
    std::vector<double> J(static_cast<size_t>(nall) * nall, 0.0);
    std::vector<double> xtmp(static_cast<size_t>(nxv)), ytmp(static_cast<size_t>(nyv));
    std::vector<double> fp(static_cast<size_t>(nxv)), gp(static_cast<size_t>(nyv));
    for (int j = 0; j < nall; ++j) {
        std::vector<double> zp = z0;
        zp[static_cast<size_t>(j)] += kEps;
        for (int k = 0; k < nxv; ++k) xtmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(k)];
        for (int k = 0; k < nyv; ++k) ytmp[static_cast<size_t>(k)] = zp[static_cast<size_t>(nxv + k)];
        if (!eval_fg(xtmp, ytmp, nullptr, fp, gp)) {
            out.fail_reason = "eval_fg_fd_failed";
            return out;
        }
        for (int i = 0; i < nxv; ++i) {
            const double d = (fp[static_cast<size_t>(i)] - f0[static_cast<size_t>(i)]) / kEps;
            if (!std::isfinite(d)) {
                out.fail_reason = "nonfinite_fx";
                return out;
            }
            J[static_cast<size_t>(j) * nall + i] = d;
        }
        for (int i = 0; i < nyv; ++i) {
            const double d = (gp[static_cast<size_t>(i)] - g0[static_cast<size_t>(i)]) / kEps;
            if (!std::isfinite(d)) {
                out.fail_reason = "nonfinite_gx";
                return out;
            }
            J[static_cast<size_t>(j) * nall + nxv + i] = d;
        }
    }

    if (!schur_reduce_dae(J, nxv, nyv, out.ass_col_major)) {
        out.fail_reason = "schur_reduce_failed";
        return out;
    }

    out.nx = nxv;
    out.state_labels.assign(static_cast<size_t>(nxv), "");
    out.device_tags.assign(static_cast<size_t>(nxv), "");
    out.is_angle_state.assign(static_cast<size_t>(nxv), 0);
    out.rotational_gauge.assign(static_cast<size_t>(nxv), 0.0);

    static const char* kK6Names[11] = {
        "delta", "omega", "psi_fd", "psi_1d", "psi_1q", "psi_2q",
        "Psv", "Pm", "theta_pll", "xi_pll", "agc_trim"
    };
    static const char* kIbrNames[17] = {
        "id", "iq", "Vdc", "th_PLL", "xi_PLL", "xi_P", "xi_Q", "xi_Id_fl", "xi_Iq_fl",
        "th_VSG", "w_VSG", "E_vsg", "xi_Vd", "xi_Vq", "xi_Id_fm", "xi_Iq_fm", "Idc"
    };

    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int off = sg.state_offset;
        for (int j = 0; j < sg.nx; ++j) {
            const size_t idx = static_cast<size_t>(off + j);
            out.device_tags[idx] = sg.spec.id;
            if (sg.spec.model == SgModelType::Kundur6 && j < 11) {
                out.state_labels[idx] = std::string(kK6Names[j]) + "_" + sg.spec.id;
            } else {
                out.state_labels[idx] = (j == 0 ? "delta_" : (j == 1 ? "omega_" : "x" + std::to_string(j) + "_")) + sg.spec.id;
            }
        }
        if (sg_online[static_cast<size_t>(k)]) {
            out.rotational_gauge[static_cast<size_t>(off)] = 1.0;
            out.is_angle_state[static_cast<size_t>(off)] = 1;
            if (sg.spec.model == SgModelType::Kundur6 && sg.nx > 8) {
                out.rotational_gauge[static_cast<size_t>(off + 8)] = 1.0;
            }
        }
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0) {
            const size_t eo = static_cast<size_t>(sg.exc_state_offset);
            out.state_labels[eo] = "eta_exc_" + sg.spec.id;
            out.state_labels[eo + 1] = "Efd_" + sg.spec.id;
            out.device_tags[eo] = sg.spec.id;
            out.device_tags[eo + 1] = sg.spec.id;
        }
        if (alloc.pss_enabled && sg.pss_state_offset >= 0) {
            const size_t po = static_cast<size_t>(sg.pss_state_offset);
            out.state_labels[po] = "pss_w_" + sg.spec.id;
            out.state_labels[po + 1] = "pss_1_" + sg.spec.id;
            out.state_labels[po + 2] = "pss_2_" + sg.spec.id;
            for (int j = 0; j < dev::kSgPssNx; ++j) out.device_tags[po + j] = sg.spec.id;
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset;
        for (int j = 0; j < dev::kIbrDualNx; ++j) {
            const size_t idx = static_cast<size_t>(bo + j);
            out.device_tags[idx] = ibr.spec.id;
            out.state_labels[idx] = std::string(kIbrNames[j]) + "_" + ibr.spec.id;
        }
        if (ibr_online[static_cast<size_t>(q)]) {
            const int slot = (ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) ? 9 : 3;
            out.rotational_gauge[static_cast<size_t>(bo + slot)] = 1.0;
            out.is_angle_state[static_cast<size_t>(bo + slot)] = 1;
        }
    }

    out.valid = true;
    return out;
}

} // namespace gfl::obs
