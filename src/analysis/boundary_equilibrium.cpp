#include "analysis/boundary_equilibrium.h"

#include "devices/ibr_dual.h"
#include "engine/jacobian_workspace.h"
#include "engine/state_transaction.h"
#include "math/linalg.h"
#include "network/power_flow.h"
#include "observers/scr_screener.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gfl::analysis {

namespace {
constexpr double kTwoPi = 6.28318530717958647693;
} // namespace

net::NetworkModel scale_network_branches_kz(const net::NetworkModel& base_net, double k_z) {
    net::NetworkModel out = base_net;
    for (auto& br : out.branches) {
        br.r_pu *= k_z;
        br.x_pu *= k_z;
    }
    return out;
}

BoundarySssaOutcome evaluate_post_trip_boundary_sssa(const net::NetworkModel& base_net,
                                                     const dev::CaseDevices& devs,
                                                     const PfConfig& pf_cfg,
                                                     double k_z,
                                                     int trip_sg_idx,
                                                     double zeta_target_pct,
                                                     double scr_star) {
    BoundarySssaOutcome out;
    out.k_z = k_z;

    const net::NetworkModel scaled_net = (std::fabs(k_z - 1.0) > 1e-12)
                                             ? scale_network_branches_kz(base_net, k_z)
                                             : base_net;
    net::PfResult pf;
    if (net::solve_power_flow(scaled_net, pf_cfg, pf) != OK || !pf.converged) {
        out.fail_reason = "pf_failed";
        return out;
    }
    out.pf_ok = true;

    dev::DeviceRuntimeAllocation alloc;
    std::string err;
    if (!dev::materialize_device_allocation(scaled_net, pf, devs, alloc, err)) {
        out.fail_reason = "device_init_failed: " + err;
        return out;
    }

    std::vector<double> v0_mag(static_cast<size_t>(alloc.n_bus), 1.0);
    for (int b = 0; b < alloc.n_bus; ++b) v0_mag[static_cast<size_t>(b)] = std::abs(pf.v_complex[static_cast<size_t>(b)]);

    engine::EngineMutableState st;
    st.xs.assign(alloc.y0.begin(), alloc.y0.begin() + alloc.nx_dyn);
    st.ys.assign(alloc.y0.begin() + alloc.nx_dyn, alloc.y0.end());
    st.u_live.resize(static_cast<size_t>(3 * alloc.n_ibr));
    st.ibr_online.resize(static_cast<size_t>(alloc.n_ibr));
    st.ibr_mode.resize(static_cast<size_t>(alloc.n_ibr));
    st.ibr_frz.assign(static_cast<size_t>(alloc.n_ibr), {});
    st.ref_follower.assign(static_cast<size_t>(alloc.n_ibr), 0);
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        st.u_live[static_cast<size_t>(3 * q + 0)] = ibr.u0[0];
        st.u_live[static_cast<size_t>(3 * q + 1)] = ibr.u0[1];
        st.u_live[static_cast<size_t>(3 * q + 2)] = ibr.u0[2];
        st.ibr_online[static_cast<size_t>(q)] = ibr.spec.initial_online;
        st.ibr_mode[static_cast<size_t>(q)] = ibr.spec.initial_mode;
    }
    st.u_sg.resize(static_cast<size_t>(2 * alloc.n_sg));
    st.sg_external_trim.assign(static_cast<size_t>(alloc.n_sg), 0.0);
    st.sg_base_ref.resize(static_cast<size_t>(alloc.n_sg));
    st.sg_online.resize(static_cast<size_t>(alloc.n_sg));
    for (int k = 0; k < alloc.n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        st.u_sg[static_cast<size_t>(2 * k + 0)] = sg.u0[0];
        st.u_sg[static_cast<size_t>(2 * k + 1)] = sg.u0[1];
        st.sg_base_ref[static_cast<size_t>(k)] = sg.p0_sys_pu;
        st.sg_online[static_cast<size_t>(k)] = sg.spec.initial_online;
    }

    // Apply target SG trip and post-trip reference shares (if present on devices)
    if (trip_sg_idx >= 0 && trip_sg_idx < alloc.n_sg) {
        st.sg_online[static_cast<size_t>(trip_sg_idx)] = 0;
        double pm_tot = 0.0;
        for (int k = 0; k < alloc.n_sg; ++k) pm_tot += st.sg_base_ref[static_cast<size_t>(k)];
        const double lost = st.sg_base_ref[static_cast<size_t>(trip_sg_idx)];
        const double w = (pm_tot > 0.0) ? (lost / pm_tot) : 0.0;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
            if (!ibr.has_u_post_trip) continue;
            for (int m = 0; m < 3; ++m) {
                if (ibr.post_trip_inc) {
                    st.u_live[static_cast<size_t>(3 * q + m)] += (ibr.u_post_trip[m] - ibr.u0[m]) * w;
                } else {
                    st.u_live[static_cast<size_t>(3 * q + m)] = ibr.u_post_trip[m];
                }
            }
        }
    }

    st.ld_scale.assign(static_cast<size_t>(alloc.n_bus), 1.0);
    scaled_net.build_dynamic_ybus(pf.v_complex, st.Ynet);
    st.Ytopo = st.Ynet;
    st.Ycur = st.Ytopo;

    // Collect active state indices & rotational gauge vector (exclude dormant mode/AGC states)
    std::vector<int> act;
    std::vector<double> rot;
    int anchor_act = -1;
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!st.sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const bool has_emb_agc = (sg.spec.model == SgModelType::Kundur6 &&
                                  sg.spec.kundur6.control.trim_owner == dev::SG_TRIM_EMBEDDED &&
                                  sg.spec.kundur6.control.agc_Ki > 0.0 &&
                                  sg.spec.kundur6.control.agc_max_trim > 0.0);
        for (int s = 0; s < sg.nx; ++s) {
            if (sg.spec.model == SgModelType::Kundur6 && s == 10 && !has_emb_agc) continue;
            const int gidx = sg.state_offset + s;
            double rval = 0.0;
            if (s == 0 || (sg.spec.model == SgModelType::Kundur6 && s == 8)) rval = 1.0;
            if (s == 0 && anchor_act < 0) anchor_act = static_cast<int>(act.size());
            act.push_back(gidx);
            rot.push_back(rval);
        }
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            act.push_back(sg.exc_state_offset);
            rot.push_back(0.0);
            act.push_back(sg.exc_state_offset + 1);
            rot.push_back(0.0);
        }
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!st.ibr_online[static_cast<size_t>(q)]) continue;
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const bool is_gfm = (st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM);
        const int ang_slot = is_gfm ? 9 : 3;
        for (int s = 0; s < dev::kIbrDualNx; ++s) {
            const bool active_slot = is_gfm ? (s <= 2 || (s >= 9 && s <= 15) || s == 16)
                                            : (s <= 8 || s == 16);
            if (!active_slot) continue;
            if (s == ang_slot && anchor_act < 0 && is_gfm) {
                anchor_act = static_cast<int>(act.size());
            }
            act.push_back(ibr.state_offset + s);
            rot.push_back((s == ang_slot) ? 1.0 : 0.0);
        }
    }
    if (anchor_act < 0 && !act.empty()) {
        for (size_t i = 0; i < rot.size(); ++i) {
            if (rot[i] != 0.0) { anchor_act = static_cast<int>(i); break; }
        }
    }

    const int n_act = static_cast<int>(act.size());
    const int ny = 2 * alloc.n_bus;
    if (n_act <= 1 || anchor_act < 0) {
        out.fail_reason = "no_active_rotational_anchor";
        return out;
    }

    // Compute post-trip PCC SCR on active GFM set
    {
        std::vector<int> gfm_set;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            if (st.ibr_online[static_cast<size_t>(q)] && st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) {
                gfm_set.push_back(q);
            }
        }
        double min_scr = 1e300, sum_scr = 0.0;
        int n_gfl = 0;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            if (!st.ibr_online[static_cast<size_t>(q)] || st.ibr_mode[static_cast<size_t>(q)] != IbrMode::GFL) {
                continue;
            }
            obs::ScrEval se;
            if (obs::evaluate_pcc_scr(q, gfm_set, st.Ycur, alloc, v0_mag, st.sg_online, 0.10, se)) {
                if (se.scr < min_scr) min_scr = se.scr;
                sum_scr += se.scr;
                ++n_gfl;
            }
        }
        (void)scr_star;
        if (n_gfl > 0) {
            out.scr_min_gfl = min_scr;
            out.scr_mean_gfl = sum_scr / static_cast<double>(n_gfl);
        }
    }

    SolverConfig scfg;
    scfg.jacobian_coloring = false;
    scfg.jacobian_verify = false;
    engine::JacobianWorkspace jws;
    jws.initialize(alloc, st.Ynet, scfg, false);
    auto& sc = jws.main_scratch();

    std::vector<double> x_cur = st.xs;
    std::vector<double> y_cur = st.ys;
    const double anchor0 = x_cur[static_cast<size_t>(act[static_cast<size_t>(anchor_act)])];
    double nu = 0.0;

    const int n_eq = n_act + ny + 1;
    std::vector<double> r(static_cast<size_t>(n_eq), 0.0);
    std::vector<double> rp(static_cast<size_t>(n_eq), 0.0);
    std::vector<double> J(static_cast<size_t>(n_eq) * n_eq, 0.0);
    std::vector<double> du(static_cast<size_t>(n_eq), 0.0);
    std::vector<int> piv(static_cast<size_t>(n_eq), 0);
    std::vector<double> f_full(static_cast<size_t>(alloc.nx_dyn), 0.0);
    std::vector<double> g_full(static_cast<size_t>(ny), 0.0);

    auto eval_rot_res = [&](const std::vector<double>& x_v, const std::vector<double>& y_v,
                            double nu_v, std::vector<double>& r_out,
                            double& fn_out, double& gn_out) -> bool {
        sc.ff_bad = 0;
        jws.eval_f(sc, alloc, st, x_v.data(), y_v.data(), {}, f_full.data());
        jws.eval_g(sc, alloc, st, x_v.data(), y_v.data(), g_full.data());
        if (sc.ff_bad != 0) return false;
        fn_out = 0.0;
        gn_out = 0.0;
        for (int i = 0; i < n_act; ++i) {
            const double val = f_full[static_cast<size_t>(act[static_cast<size_t>(i)])] - nu_v * rot[static_cast<size_t>(i)];
            if (!std::isfinite(val)) return false;
            r_out[static_cast<size_t>(i)] = val;
            fn_out = std::max(fn_out, std::fabs(val));
        }
        for (int i = 0; i < ny; ++i) {
            const double gv = g_full[static_cast<size_t>(i)];
            if (!std::isfinite(gv)) return false;
            r_out[static_cast<size_t>(n_act + i)] = gv;
            gn_out = std::max(gn_out, std::fabs(gv));
        }
        r_out[static_cast<size_t>(n_act + ny)] = x_v[static_cast<size_t>(act[static_cast<size_t>(anchor_act)])] - anchor0;
        return std::isfinite(r_out[static_cast<size_t>(n_act + ny)]);
    };

    constexpr double kRhsTol = 1e-9;
    constexpr double kKclTol = 1e-12;
    constexpr double kNewtonFdStep = 3e-6;
    std::vector<double> rm_tmp(static_cast<size_t>(n_eq), 0.0);
    bool eq_ok = false;
    double fn = 1e300, gn = 1e300, dummy_fn = 0.0, dummy_gn = 0.0;
    for (int it = 0; it <= 30; ++it) {
        if (!eval_rot_res(x_cur, y_cur, nu, r, fn, gn)) {
            out.fail_reason = "rot_eval_domain_failed";
            return out;
        }
        if (fn <= kRhsTol && gn <= kKclTol && std::fabs(r[static_cast<size_t>(n_act + ny)]) <= kRhsTol) {
            eq_ok = true;
            break;
        }
        if (it == 30) break;

        std::fill(J.begin(), J.end(), 0.0);
        const int n_man = n_act + ny;
        for (int col = 0; col < n_man; ++col) {
            std::vector<double> xp = x_cur, yp = y_cur, xm = x_cur, ym = y_cur;
            const double base = (col < n_act)
                ? x_cur[static_cast<size_t>(act[static_cast<size_t>(col)])]
                : y_cur[static_cast<size_t>(col - n_act)];
            const double h = kNewtonFdStep * std::max(1.0, std::fabs(base));
            if (col < n_act) {
                xp[static_cast<size_t>(act[static_cast<size_t>(col)])] += h;
                xm[static_cast<size_t>(act[static_cast<size_t>(col)])] -= h;
            } else {
                yp[static_cast<size_t>(col - n_act)] += h;
                ym[static_cast<size_t>(col - n_act)] -= h;
            }
            if (!eval_rot_res(xp, yp, nu, rp, dummy_fn, dummy_gn) ||
                !eval_rot_res(xm, ym, nu, rm_tmp, dummy_fn, dummy_gn)) {
                out.fail_reason = "rot_jac_domain_failed";
                return out;
            }
            for (int row = 0; row < n_man; ++row) {
                J[static_cast<size_t>(col) * n_eq + row] =
                    (rp[static_cast<size_t>(row)] - rm_tmp[static_cast<size_t>(row)]) / (2.0 * h);
            }
        }
        for (int row = 0; row < n_act; ++row) {
            J[static_cast<size_t>(n_man) * n_eq + row] = -rot[static_cast<size_t>(row)];
        }
        J[static_cast<size_t>(anchor_act) * n_eq + n_man] = 1.0;

        if (math::lu_factor(J.data(), n_eq, piv.data()) != OK) {
            out.fail_reason = "rot_jacobian_singular";
            return out;
        }
        for (int row = 0; row < n_eq; ++row) du[static_cast<size_t>(row)] = -r[static_cast<size_t>(row)];
        if (math::lu_solve(J.data(), n_eq, piv.data(), du.data()) != OK) {
            out.fail_reason = "rot_lu_solve_failed";
            return out;
        }

        const double old_merit = std::max(fn / kRhsTol, gn / kKclTol);
        bool accepted = false;
        for (int ls = 0; ls < 16; ++ls) {
            const double alpha = std::ldexp(1.0, -ls);
            std::vector<double> xt = x_cur;
            std::vector<double> yt = y_cur;
            for (int i = 0; i < n_act; ++i) xt[static_cast<size_t>(act[static_cast<size_t>(i)])] += alpha * du[static_cast<size_t>(i)];
            for (int i = 0; i < ny; ++i) yt[static_cast<size_t>(i)] += alpha * du[static_cast<size_t>(n_act + i)];
            const double nut = nu + alpha * du[static_cast<size_t>(n_act + ny)];
            double fn_new = 0.0, gn_new = 0.0;
            if (eval_rot_res(xt, yt, nut, rp, fn_new, gn_new)) {
                const double cand_merit = std::max(fn_new / kRhsTol, gn_new / kKclTol);
                if (cand_merit < old_merit * (1.0 - 1e-4 * alpha)) {
                    x_cur = std::move(xt);
                    y_cur = std::move(yt);
                    nu = nut;
                    accepted = true;
                    break;
                }
            }
        }
        if (!accepted) break;
    }

    out.equilibrium_found = eq_ok;
    out.nu_rad_s = nu;
    out.df_hz = nu / kTwoPi;
    out.max_residual = std::max(fn, gn);
    if (!eq_ok) {
        out.fail_reason = "rot_equil_not_converged";
        return out;
    }

    // Interior smoothness check: confirm no IBR limiter or DC voltage clamp engaged at equilibrium
    bool smooth = true;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!st.ibr_online[static_cast<size_t>(q)]) continue;
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const int bb = ibr.bus_idx;
        const TerminalPhasor v{y_cur[static_cast<size_t>(2 * bb)], y_cur[static_cast<size_t>(2 * bb + 1)]};
        IbrDualRegime reg;
        if (ibr.device->update_limiter_regime(&x_cur[static_cast<size_t>(ibr.state_offset)], v,
                                              &st.u_live[static_cast<size_t>(3 * q)],
                                              st.ibr_mode[static_cast<size_t>(q)], 1, reg) != OK ||
            reg.sat != 0 || reg.hold_d != 0 || reg.hold_q != 0) {
            smooth = false;
            break;
        }
    }
    out.interior_smooth = smooth;

    // Central-difference Jacobian on active manifold (n_act + ny) -> Schur -> Householder quotient SSSA
    constexpr double kFinalFdStep = 1e-6;
    const int n_man = n_act + ny;
    std::vector<double> J_man(static_cast<size_t>(n_man) * n_man, 0.0);
    std::vector<double> rm(static_cast<size_t>(n_eq), 0.0);
    for (int col = 0; col < n_man; ++col) {
        std::vector<double> xp = x_cur, yp = y_cur, xm = x_cur, ym = y_cur;
        const double base = (col < n_act)
            ? x_cur[static_cast<size_t>(act[static_cast<size_t>(col)])]
            : y_cur[static_cast<size_t>(col - n_act)];
        const double h = kFinalFdStep * std::max(1.0, std::fabs(base));
        if (col < n_act) {
            xp[static_cast<size_t>(act[static_cast<size_t>(col)])] += h;
            xm[static_cast<size_t>(act[static_cast<size_t>(col)])] -= h;
        } else {
            yp[static_cast<size_t>(col - n_act)] += h;
            ym[static_cast<size_t>(col - n_act)] -= h;
        }
        if (!eval_rot_res(xp, yp, nu, rp, dummy_fn, dummy_gn) ||
            !eval_rot_res(xm, ym, nu, rm, dummy_fn, dummy_gn)) {
            out.fail_reason = "central_jac_failed";
            return out;
        }
        for (int row = 0; row < n_man; ++row) {
            J_man[static_cast<size_t>(col) * n_man + row] =
                (rp[static_cast<size_t>(row)] - rm[static_cast<size_t>(row)]) / (2.0 * h);
        }
    }

    std::vector<double> ass;
    if (!obs::schur_reduce_dae(J_man, n_act, ny, ass)) {
        out.fail_reason = "schur_reduce_failed";
        return out;
    }

    obs::SssaResult sssa_res;
    if (!obs::analyze_state_matrix(ass, n_act, &rot, zeta_target_pct / 100.0, sssa_res) || !sssa_res.valid) {
        out.fail_reason = "analyze_state_matrix_failed";
        return out;
    }

    out.sssa_valid = true;
    out.zeta_min_pct = 100.0 * sssa_res.zeta_min;
    out.re_max = sssa_res.re_max;
    out.f_crit_hz = sssa_res.f_crit_hz;
    out.m1_passed = sssa_res.passed && smooth;
    return out;
}

} // namespace gfl::analysis
