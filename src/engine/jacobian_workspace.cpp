#include "engine/jacobian_workspace.h"

#include "devices/sg_kundur6_exc.h"
#include "devices/sg_kundur6_gov.h"
#include "devices/sg_kundur6_pss.h"

#include <algorithm>
#include <cmath>
#include <limits>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace gfl::engine {

void EvalScratch::resize(int nx_dyn, int n_bus) {
    const int nz = nx_dyn + 2 * n_bus;
    xa.assign(static_cast<size_t>(nx_dyn), 0.0);
    ya.assign(static_cast<size_t>(2 * n_bus), 0.0);
    f1.assign(static_cast<size_t>(nx_dyn), 0.0);
    g1.assign(static_cast<size_t>(2 * n_bus), 0.0);
    zp.assign(static_cast<size_t>(nz), 0.0);
    rr2.assign(static_cast<size_t>(nz), 0.0);
    Vc.assign(static_cast<size_t>(n_bus), std::complex<double>(0.0, 0.0));
    Ibus.assign(static_cast<size_t>(n_bus), std::complex<double>(0.0, 0.0));
    ff_bad = 0;
    failed_sg = -1;
    failed_ibr = -1;
}

void JacobianWorkspace::initialize(const dev::DeviceRuntimeAllocation& alloc,
                                   const std::vector<std::complex<double>>& ynet,
                                   const SolverConfig& cfg,
                                   bool coordinated_ref_possible) {
    nx_ = alloc.nx_dyn;
    ny_ = 2 * alloc.n_bus;
    nz_ = nx_ + ny_;

#ifdef _OPENMP
    const int nthr = std::max(1, std::max(cfg.omp_threads, omp_get_max_threads()));
#else
    const int nthr = 1;
#endif
    thr_scratch_.resize(static_cast<size_t>(nthr));
    for (auto& sc : thr_scratch_) sc.resize(nx_, alloc.n_bus);

    j_pattern_ready_ = false;
    j_event_probe_ = true;
    j_since_verify_ = 0;
    j_max_entries_differ_ = 0;
    j_max_abs_diff_ = 0.0;

    if (!cfg.jacobian_coloring) return;

    coloring_.reset(nz_);
    // Device state blocks
    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int so = sg.state_offset, sn = sg.nx, b = sg.bus_idx;
        for (int s = 0; s < sn; ++s) {
            for (int sp = 0; sp < sn; ++sp) coloring_.mark(so + sp, so + s);
            coloring_.mark(nx_ + 2 * b, so + s);
            coloring_.mark(nx_ + 2 * b + 1, so + s);
        }
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            const int eo = sg.exc_state_offset;
            for (int a = 0; a < 2; ++a) {
                for (int z = 0; z < 2; ++z) coloring_.mark(eo + z, eo + a);
                for (int z = 0; z < sn; ++z) {
                    coloring_.mark(so + z, eo + a);
                    coloring_.mark(eo + a, so + z);
                }
                coloring_.mark(nx_ + 2 * b, eo + a);
                coloring_.mark(nx_ + 2 * b + 1, eo + a);
            }
        }
        if (alloc.pss_enabled && sg.pss_state_offset >= 0 && sg.pss_active) {
            const int po = sg.pss_state_offset;
            const int eo = sg.exc_state_offset;
            for (int a = 0; a < dev::kSgPssNx; ++a) {
                for (int z = 0; z < dev::kSgPssNx; ++z) coloring_.mark(po + z, po + a);
                coloring_.mark(so + 1, po + a); // depends on omega_pu
                if (eo >= 0 && sg.exc_active) {
                    coloring_.mark(po + a, eo);
                    coloring_.mark(po + a, eo + 1);
                }
            }
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bo = ibr.state_offset, b = ibr.bus_idx;
        for (int s = 0; s < dev::kIbrDualNx; ++s) {
            for (int sp = 0; sp < dev::kIbrDualNx; ++sp) coloring_.mark(bo + sp, bo + s);
            coloring_.mark(nx_ + 2 * b, bo + s);
            coloring_.mark(nx_ + 2 * b + 1, bo + s);
        }
    }
    if (coordinated_ref_possible) {
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const int bo = alloc.ibrs[static_cast<size_t>(q)].state_offset;
            for (int q2 = 0; q2 < alloc.n_ibr; ++q2) {
                const int bo2 = alloc.ibrs[static_cast<size_t>(q2)].state_offset;
                coloring_.mark(bo2 + 9, bo + 9);
                coloring_.mark(bo2 + 10, bo + 9);
                coloring_.mark(bo2 + 9, bo + 10);
                coloring_.mark(bo2 + 10, bo + 10);
            }
        }
    }
    const int nb = alloc.n_bus;
    for (int b = 0; b < nb; ++b) {
        for (int m = 0; m < 2; ++m) {
            const int row = nx_ + 2 * b + m;
            for (int cb = 0; cb < nb; ++cb) {
                if (cb == b || ynet[static_cast<size_t>(cb) * nb + b] != std::complex<double>(0.0, 0.0)) {
                    coloring_.mark(nx_ + 2 * cb, row);
                    coloring_.mark(nx_ + 2 * cb + 1, row);
                }
            }
            for (int k = 0; k < alloc.n_sg; ++k) {
                if (alloc.sgs[static_cast<size_t>(k)].bus_idx == b) {
                    const int so = alloc.sgs[static_cast<size_t>(k)].state_offset;
                    for (int sp = 0; sp < alloc.sgs[static_cast<size_t>(k)].nx; ++sp) {
                        coloring_.mark(so + sp, row);
                    }
                }
            }
            for (int q = 0; q < alloc.n_ibr; ++q) {
                if (alloc.ibrs[static_cast<size_t>(q)].bus_idx == b) {
                    const int bo = alloc.ibrs[static_cast<size_t>(q)].state_offset;
                    for (int sp = 0; sp < dev::kIbrDualNx; ++sp) {
                        coloring_.mark(bo + sp, row);
                    }
                }
            }
        }
    }
    coloring_.build_colors();
    j_pattern_ready_ = true;
}

void JacobianWorkspace::eval_f(EvalScratch& sc,
                               const dev::DeviceRuntimeAllocation& alloc,
                               const EngineMutableState& st,
                               const double* xx,
                               const double* yy,
                               const std::vector<IbrDualRegime>& frz,
                               double* f_out) const {
    for (int b = 0; b < alloc.n_bus; ++b) {
        sc.Vc[static_cast<size_t>(b)] = std::complex<double>(yy[2 * b], yy[2 * b + 1]);
    }
    // 1. SGs
    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int bb = sg.bus_idx;
        const TerminalPhasor v{sc.Vc[static_cast<size_t>(bb)].real(),
                               sc.Vc[static_cast<size_t>(bb)].imag()};
        double u3[3] = {
            st.u_sg[static_cast<size_t>(2 * k)],
            st.u_sg[static_cast<size_t>(2 * k + 1)],
            st.sg_external_trim[static_cast<size_t>(k)]
        };
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            u3[1] = xx[sg.exc_state_offset + 1];
        }
        DeviceRuntimeView rt;
        rt.online = st.sg_online[static_cast<size_t>(k)];
        rt.mode = IbrMode::GFL;
        rt.u_ref = u3;
        rt.n_u = (sg.spec.model == SgModelType::Kundur6) ? 3 : 2;
        if (sg.device->eval_rhs(xx + sg.state_offset, v, rt, false, f_out + sg.state_offset) != OK) {
            sc.ff_bad = 1;
            if (sc.failed_sg < 0) sc.failed_sg = k;
        }
    }
    // 2. PSS & Excitation
    if (alloc.excitation_enabled) {
        for (int k = 0; k < alloc.n_sg; ++k) {
            const auto& sg = alloc.sgs[static_cast<size_t>(k)];
            double v_pss = 0.0;
            if (alloc.pss_enabled && sg.pss_state_offset >= 0) {
                const int po = sg.pss_state_offset;
                if (!sg.pss_active) {
                    for (int j = 0; j < dev::kSgPssNx; ++j) f_out[po + j] = 0.0;
                } else {
                    dev::SgPssObs pobs{};
                    if (!dev::pss_eval(sg.pss_params, xx + po, xx[sg.state_offset + 1],
                                       st.sg_online[static_cast<size_t>(k)], pobs)) {
                        sc.ff_bad = 1;
                        if (sc.failed_sg < 0) sc.failed_sg = k;
                        for (int j = 0; j < dev::kSgPssNx; ++j) {
                            f_out[po + j] = std::numeric_limits<double>::quiet_NaN();
                        }
                    } else {
                        v_pss = pobs.v_pss;
                        for (int j = 0; j < dev::kSgPssNx; ++j) f_out[po + j] = pobs.dx[j];
                    }
                }
            }
            if (sg.exc_state_offset < 0) continue;
            const int eo = sg.exc_state_offset;
            if (!sg.exc_active) {
                f_out[eo] = 0.0;
                f_out[eo + 1] = 0.0;
                continue;
            }
            const int bb = sg.bus_idx;
            dev::SgExcitationObs obs{};
            if (!dev::excitation_eval(sg.exc_params, xx + eo, xx + sg.state_offset,
                                      yy[2 * bb], yy[2 * bb + 1],
                                      st.sg_online[static_cast<size_t>(k)], obs, v_pss)) {
                sc.ff_bad = 1;
                if (sc.failed_sg < 0) sc.failed_sg = k;
                f_out[eo] = std::numeric_limits<double>::quiet_NaN();
                f_out[eo + 1] = std::numeric_limits<double>::quiet_NaN();
            } else {
                f_out[eo] = obs.d_eta;
                f_out[eo + 1] = obs.d_efd;
            }
        }
    }
    // 3. IBRs
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bb = ibr.bus_idx;
        const TerminalPhasor v{sc.Vc[static_cast<size_t>(bb)].real(),
                               sc.Vc[static_cast<size_t>(bb)].imag()};
        DeviceRuntimeView rt;
        rt.online = st.ibr_online[static_cast<size_t>(q)];
        rt.mode = st.ibr_mode[static_cast<size_t>(q)];
        rt.u_ref = &st.u_live[static_cast<size_t>(3 * q)];
        rt.n_u = 3;
        const bool use_freeze = !frz.empty();
        if (use_freeze) rt.regime = frz[static_cast<size_t>(q)];
        rt.gfm_aw_gain = st.gfm_aw_active ? st.gfm_aw_gain : 0.0;
        if (ibr.device->eval_rhs(xx + ibr.state_offset, v, rt, use_freeze,
                                 f_out + ibr.state_offset) != OK) {
            sc.ff_bad = 1;
            if (sc.failed_ibr < 0) sc.failed_ibr = q;
        }
    }
}

void JacobianWorkspace::eval_g(EvalScratch& sc,
                               const dev::DeviceRuntimeAllocation& alloc,
                               const EngineMutableState& st,
                               const double* xx,
                               const double* yy,
                               double* g_out) const {
    const int nb = alloc.n_bus;
    for (int b = 0; b < nb; ++b) {
        sc.Vc[static_cast<size_t>(b)] = std::complex<double>(yy[2 * b], yy[2 * b + 1]);
    }
    std::fill(sc.Ibus.begin(), sc.Ibus.end(), std::complex<double>(0.0, 0.0));

    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int bb = sg.bus_idx;
        const TerminalPhasor v{sc.Vc[static_cast<size_t>(bb)].real(),
                               sc.Vc[static_cast<size_t>(bb)].imag()};
        double u3[3] = {
            st.u_sg[static_cast<size_t>(2 * k)],
            st.u_sg[static_cast<size_t>(2 * k + 1)],
            st.sg_external_trim[static_cast<size_t>(k)]
        };
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            u3[1] = xx[sg.exc_state_offset + 1];
        }
        DeviceRuntimeView rt;
        rt.online = st.sg_online[static_cast<size_t>(k)];
        rt.mode = IbrMode::GFL;
        rt.u_ref = u3;
        rt.n_u = (sg.spec.model == SgModelType::Kundur6) ? 3 : 2;
        CurrentPhasor ic{};
        if (sg.device->eval_network_current(xx + sg.state_offset, v, rt, ic) != OK) {
            sc.ff_bad = 1;
            if (sc.failed_sg < 0) sc.failed_sg = k;
        }
        sc.Ibus[static_cast<size_t>(bb)] += std::complex<double>(ic.ir, ic.ii);
    }

    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bb = ibr.bus_idx;
        const TerminalPhasor v{sc.Vc[static_cast<size_t>(bb)].real(),
                               sc.Vc[static_cast<size_t>(bb)].imag()};
        DeviceRuntimeView rt;
        rt.online = st.ibr_online[static_cast<size_t>(q)];
        rt.mode = st.ibr_mode[static_cast<size_t>(q)];
        rt.u_ref = &st.u_live[static_cast<size_t>(3 * q)];
        rt.n_u = 3;
        CurrentPhasor ic{};
        if (ibr.device->eval_network_current(xx + ibr.state_offset, v, rt, ic) != OK) {
            sc.ff_bad = 1;
            if (sc.failed_ibr < 0) sc.failed_ibr = q;
        }
        sc.Ibus[static_cast<size_t>(bb)] += std::complex<double>(ic.ir, ic.ii);
    }

    for (int b = 0; b < nb; ++b) {
        std::complex<double> acc(0.0, 0.0);
        for (int j = 0; j < nb; ++j) {
            acc += st.Ycur[static_cast<size_t>(j) * nb + b] * sc.Vc[static_cast<size_t>(j)];
        }
        acc -= sc.Ibus[static_cast<size_t>(b)];
        g_out[2 * b] = acc.real();
        g_out[2 * b + 1] = acc.imag();
    }
}

bool JacobianWorkspace::kcl_resolve(const dev::DeviceRuntimeAllocation& alloc,
                                    const EngineMutableState& st,
                                    std::vector<double>& y_inout,
                                    double tol,
                                    double* gmax_out) {
    auto& sc = thr_scratch_[0];
    constexpr double kEps = 3e-6;
    std::vector<double> g(static_cast<size_t>(ny_), 0.0), g2(static_cast<size_t>(ny_), 0.0);
    std::vector<double> J(static_cast<size_t>(ny_) * ny_, 0.0), rhs(static_cast<size_t>(ny_), 0.0);
    std::vector<int> piv(static_cast<size_t>(ny_), 0);
    double nrm = 0.0;

    for (int it = 0; it < 25; ++it) {
        sc.ff_bad = 0;
        eval_g(sc, alloc, st, st.xs.data(), y_inout.data(), g.data());
        if (sc.ff_bad) { sc.ff_bad = 0; return false; }
        nrm = 0.0;
        for (double v : g) {
            if (!std::isfinite(v)) return false;
            nrm = std::max(nrm, std::fabs(v));
        }
        if (nrm <= 1e-12) break;

        for (int j = 0; j < ny_; ++j) {
            std::vector<double> yp = y_inout;
            yp[static_cast<size_t>(j)] += kEps;
            sc.ff_bad = 0;
            eval_g(sc, alloc, st, st.xs.data(), yp.data(), g2.data());
            if (sc.ff_bad) { sc.ff_bad = 0; return false; }
            for (int i = 0; i < ny_; ++i) {
                J[static_cast<size_t>(j) * ny_ + i] =
                    (g2[static_cast<size_t>(i)] - g[static_cast<size_t>(i)]) / kEps;
            }
        }
        for (int i = 0; i < ny_; ++i) rhs[static_cast<size_t>(i)] = -g[static_cast<size_t>(i)];
        if (math::lu_factor(J.data(), ny_, piv.data()) != OK ||
            math::lu_solve(J.data(), ny_, piv.data(), rhs.data()) != OK) {
            return false;
        }
        for (int k = 0; k < ny_; ++k) y_inout[static_cast<size_t>(k)] += rhs[static_cast<size_t>(k)];
    }

    sc.ff_bad = 0;
    eval_g(sc, alloc, st, st.xs.data(), y_inout.data(), g.data());
    nrm = 0.0;
    for (double v : g) {
        if (!std::isfinite(v)) return false;
        nrm = std::max(nrm, std::fabs(v));
    }
    if (gmax_out) *gmax_out = nrm;
    return (sc.ff_bad == 0 && nrm <= tol);
}

bool JacobianWorkspace::project_kcl(const dev::DeviceRuntimeAllocation& alloc,
                                    const EngineMutableState& st,
                                    std::vector<double>& z_inout,
                                    EvalScratch& sc) {
    const int nb = alloc.n_bus;
    std::vector<double> gy(static_cast<size_t>(ny_) * ny_, 0.0);
    for (int b = 0; b < nb; ++b) {
        for (int j = 0; j < nb; ++j) {
            const auto y = st.Ycur[static_cast<size_t>(j) * nb + b];
            gy[static_cast<size_t>(2 * j) * ny_ + 2 * b] = y.real();
            gy[static_cast<size_t>(2 * j + 1) * ny_ + 2 * b] = -y.imag();
            gy[static_cast<size_t>(2 * j) * ny_ + 2 * b + 1] = y.imag();
            gy[static_cast<size_t>(2 * j + 1) * ny_ + 2 * b + 1] = y.real();
        }
    }
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!st.sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const int b = sg.bus_idx;
        if (sg.spec.model == SgModelType::Kundur6) {
            const auto* k6 = static_cast<const dev::SgKundur6Device*>(sg.device.get());
            double a[4];
            if (!k6->current_jacobian(&z_inout[static_cast<size_t>(sg.state_offset)], 1, a)) {
                return false;
            }
            gy[static_cast<size_t>(2 * b) * ny_ + 2 * b] -= a[0];
            gy[static_cast<size_t>(2 * b + 1) * ny_ + 2 * b] -= a[1];
            gy[static_cast<size_t>(2 * b) * ny_ + 2 * b + 1] -= a[2];
            gy[static_cast<size_t>(2 * b + 1) * ny_ + 2 * b + 1] -= a[3];
        } else {
            const double xd = sg.spec.classical.Xdp;
            gy[static_cast<size_t>(2 * b + 1) * ny_ + 2 * b] += 1.0 / xd;
            gy[static_cast<size_t>(2 * b) * ny_ + 2 * b + 1] -= 1.0 / xd;
        }
    }
    std::vector<int> piv(static_cast<size_t>(ny_), 0);
    if (math::lu_factor(gy.data(), ny_, piv.data()) != OK) return false;
    std::vector<double> dy(static_cast<size_t>(ny_), 0.0);
    for (int refine = 0; refine < 2; ++refine) {
        sc.ff_bad = 0;
        eval_g(sc, alloc, st, z_inout.data(), z_inout.data() + nx_, dy.data());
        if (sc.ff_bad) return false;
        for (int k = 0; k < ny_; ++k) dy[static_cast<size_t>(k)] = -dy[static_cast<size_t>(k)];
        if (math::lu_solve(gy.data(), ny_, piv.data(), dy.data()) != OK) return false;
        for (int k = 0; k < ny_; ++k) {
            z_inout[static_cast<size_t>(nx_ + k)] += dy[static_cast<size_t>(k)];
            if (!std::isfinite(z_inout[static_cast<size_t>(nx_ + k)])) return false;
        }
    }
    return true;
}

bool JacobianWorkspace::capture_ibr_regimes(const dev::DeviceRuntimeAllocation& alloc,
                                            const EngineMutableState& st,
                                            std::vector<IbrDualRegime>& frz_out) const {
    frz_out.resize(static_cast<size_t>(alloc.n_ibr));
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bb = ibr.bus_idx;
        const TerminalPhasor v{st.ys[static_cast<size_t>(2 * bb)],
                               st.ys[static_cast<size_t>(2 * bb + 1)]};
        if (ibr.device->update_limiter_regime(&st.xs[static_cast<size_t>(ibr.state_offset)],
                                              v,
                                              &st.u_live[static_cast<size_t>(3 * q)],
                                              st.ibr_mode[static_cast<size_t>(q)],
                                              st.ibr_online[static_cast<size_t>(q)],
                                              frz_out[static_cast<size_t>(q)]) != OK) {
            return false;
        }
    }
    return true;
}

int JacobianWorkspace::sg_fd_branch_crossing(const dev::DeviceRuntimeAllocation& alloc,
                                             const EngineMutableState& st,
                                             const std::vector<double>& base,
                                             const std::vector<double>& trial) const {
    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        if (sg.spec.model != SgModelType::Kundur6) continue;
        const int off = sg.state_offset;
        const int vo = nx_ + 2 * sg.bus_idx;
        const double before = std::atan2(base[static_cast<size_t>(vo + 1)], base[static_cast<size_t>(vo)]) -
                              base[static_cast<size_t>(off + 8)];
        const double after = std::atan2(trial[static_cast<size_t>(vo + 1)], trial[static_cast<size_t>(vo)]) -
                             trial[static_cast<size_t>(off + 8)];
        if (!same_angle_branch_fd(before, after)) return 2 * k;
        if (!st.sg_online[static_cast<size_t>(k)]) {
            const double eb = base[static_cast<size_t>(off + 8)] -
                              (base[static_cast<size_t>(off)] + std::atan2(-base[static_cast<size_t>(off + 5)], base[static_cast<size_t>(off + 4)]));
            const double ea = trial[static_cast<size_t>(off + 8)] -
                              (trial[static_cast<size_t>(off)] + std::atan2(-trial[static_cast<size_t>(off + 5)], trial[static_cast<size_t>(off + 4)]));
            if (!same_angle_branch_fd(eb, ea)) return 2 * k + 1;
        }
    }
    return -1;
}

} // namespace gfl::engine
