#include "observers/freq_estimator.h"

#include "devices/ibr_dual.h"

#include <algorithm>
#include <cmath>

namespace gfl::obs {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647693;

double severity_jf(double f_local, double f0, double df_base, double band_hz) {
    const double df = std::fabs(f_local - f0);
    const double eff = (band_hz > 0.0) ? std::max(0.0, df - band_hz) : df;
    return df_base > 0.0 ? eff / df_base : 0.0;
}
} // namespace

void SyncFrequencyMeter::reset() {
    history.clear();
    stamp = -1.0;
    valid = false;
}

void SyncFrequencyMeter::sample(double t, double vr, double vi, double nominal_hz,
                                bool discontinuity) {
    if (discontinuity) reset();
    if (!std::isfinite(t) || !std::isfinite(vr) || !std::isfinite(vi) ||
        std::hypot(vr, vi) <= 1e-8) {
        reset();
        return;
    }
    if (stamp >= 0.0 && t <= stamp + 1e-12) return;
    const double th = std::atan2(vi, vr);
    if (history.empty()) {
        history.emplace_back(t, th);
        angle = th;
        stamp = t;
        valid = false;
        return;
    }
    const double d = std::atan2(std::sin(th - angle), std::cos(th - angle));
    history.emplace_back(t, history.back().second + d);
    angle = th;
    stamp = t;
    while (history.size() > 2 && history[1].first < t - 0.1) history.pop_front();
    const double span = t - history.front().first;
    valid = (span >= 0.1 - 1e-10);
    if (span > 1e-12) {
        frequency = nominal_hz + (history.back().second - history.front().second) / (kTwoPi * span);
    }
    valid = valid && std::isfinite(frequency);
}

void FreqEstimator::init(int nb, int nsg, int nibr, double f_nom_hz) {
    n_bus = nb;
    n_sg = nsg;
    n_ibr = nibr;
    f0_hz = f_nom_hz;

    q_hist.assign(static_cast<size_t>(nb), {});
    q_ang.assign(static_cast<size_t>(nb), 0.0);
    q_f100.assign(static_cast<size_t>(nb), f0_hz);
    q_fprev.assign(static_cast<size_t>(nb), f0_hz);
    q_tprev.assign(static_cast<size_t>(nb), -1.0);
    q_seg.assign(static_cast<size_t>(nb), -1.0);

    q_sys_hist.clear();
    q_sys_seg = -1.0;
    q_f_sys = f0_hz;
    q_rocof = 0.0;
    q_vmin = 2.0;
    q_meas_t = -1.0;
    q_fail = 0;
    q_restart = 1;

    q_ok_since = -1.0;
    q_stop_t = -1.0;
    q_stop_held = 0.0;
    q_fail_since = -1.0;
    q_rearm_t = -1.0;
    q_rearm_f = 0.0;
    q_rearm_v = 0.0;
    q_rearm_n = 0;
    q_rearm_why = 0;
    q_stop_f = 0.0;
    q_stop_r = 0.0;
    q_stop_v = 0.0;
    q_pass_t.clear();
    q_was_pass = 0;
    q_stop_done = 0;
    q_gra_prev = 1;

    sev_th.assign(static_cast<size_t>(nibr), 0.0);
    sev_f.assign(static_cast<size_t>(nibr), 0.0);
    sev_vm.assign(static_cast<size_t>(nibr), 0.0);
    sev_t_hist.assign(static_cast<size_t>(nibr), -1.0);
    sev_t_seg.assign(static_cast<size_t>(nibr), -1.0);
    sev_restart.assign(static_cast<size_t>(nibr), 0);
    sev_rate_dirty = 1;
    sev_records.assign(static_cast<size_t>(nibr), {});
    f_coi_hz = f0_hz;

    sync_meters.assign(static_cast<size_t>(nsg), {});
}

void FreqEstimator::reset_sync_meters() {
    for (auto& m : sync_meters) m.reset();
}

void FreqEstimator::mark_discontinuity(int specific_ibr) {
    q_restart = 1;
    sev_rate_dirty = 1;
    if (specific_ibr >= 0 && specific_ibr < n_ibr) {
        sev_restart[static_cast<size_t>(specific_ibr)] = 1;
        sev_t_hist[static_cast<size_t>(specific_ibr)] = -1.0;
    }
}

double FreqEstimator::compute_coi_hz(double f0,
                                     const dev::DeviceRuntimeAllocation& alloc,
                                     const std::vector<double>& xs,
                                     const std::vector<int>& sg_online,
                                     const std::vector<int>& ibr_online,
                                     const std::vector<IbrMode>& ibr_mode) {
    double hsum = 0.0, hfsum = 0.0;
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!sg_online[static_cast<size_t>(k)]) continue;
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        const double w = xs[static_cast<size_t>(sg.state_offset + 1)];
        double H = 0.0;
        if (sg.spec.model == SgModelType::Kundur6) {
            H = sg.spec.kundur6.machine.H *
                (sg.spec.kundur6.machine.Mbase_MVA / sg.spec.kundur6.system_base_MVA);
        } else {
            H = sg.spec.classical.H;
        }
        if (!(H > 0.0)) continue;
        hsum += H;
        hfsum += H * f0 * w;
    }
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (!ibr_online[static_cast<size_t>(q)] ||
            ibr_mode[static_cast<size_t>(q)] != IbrMode::GFM) {
            continue;
        }
        const auto& ibr = alloc.ibrs[static_cast<size_t>(q)];
        const double w = xs[static_cast<size_t>(ibr.state_offset + 10)];
        const double H = 0.5 * ibr.resolved_params.M / ibr.resolved_params.kappa;
        if (!(H > 0.0)) continue;
        hsum += H;
        hfsum += H * f0 * w;
    }
    return (hsum > 0.0) ? (hfsum / hsum) : f0;
}

void FreqEstimator::update_quality_and_severity(double t,
                                                const QStopConfig& qcfg,
                                                const MethodConfig& mcfg,
                                                bool release_enabled,
                                                const dev::DeviceRuntimeAllocation& alloc,
                                                const std::vector<double>& xs,
                                                const std::vector<double>& ys,
                                                const std::vector<double>& v0_mag,
                                                const std::vector<int>& sg_online,
                                                const std::vector<int>& ibr_online,
                                                const std::vector<IbrMode>& ibr_mode,
                                                const std::vector<double>& j_scr_vec,
                                                bool scr_sufficient_now,
                                                int gra_now) {
    f_coi_hz = compute_coi_hz(f0_hz, alloc, xs, sg_online, ibr_online, ibr_mode);

    // 1. Always evaluate 100 ms unwrapped bus-angle quality (unifies Fixed-GFL & Adaptive)
    const bool qstop_active = (qcfg.mode != "off");
    const bool disc = (sev_rate_dirty != 0) || (q_restart != 0);
    q_restart = 0;
    if (disc) q_ok_since = -1.0;
    if (qstop_active) {
        if (gra_now != 0 || q_gra_prev != 0) {
            q_stop_done = 0;
            q_stop_t = -1.0;
            q_stop_held = 0.0;
            q_stop_f = 0.0;
            q_stop_r = 0.0;
            q_stop_v = 0.0;
            q_pass_t.clear();
        }
        q_gra_prev = gra_now;
    }

    constexpr double kWin = 0.10;
    if (disc) {
        q_sys_hist.clear();
        q_sys_seg = t;
    }
    double fsum = 0.0;
    double vmin = 1e300;
    for (int b = 0; b < n_bus; ++b) {
        const size_t bi = static_cast<size_t>(b);
        const double vr = ys[2 * bi];
        const double vi = ys[2 * bi + 1];
        const double th = std::atan2(vi, vr);
        const double vm = std::hypot(vr, vi);
        if (disc || q_tprev[bi] < 0.0) {
            const bool first = (q_tprev[bi] < 0.0);
            const double held = qstop_restart_frequency(!first, q_f100[bi], f0_hz);
            q_hist[bi].clear();
            q_hist[bi].emplace_back(t, th);
            q_ang[bi] = th;
            q_f100[bi] = held;
            q_fprev[bi] = held;
            q_tprev[bi] = t;
            q_seg[bi] = t;
            fsum += q_f100[bi];
            if (vm < vmin) vmin = vm;
            continue;
        }
        if (t > q_tprev[bi] + 1e-12) {
            double dth = th - q_ang[bi];
            while (dth > kPi) dth -= kTwoPi;
            while (dth < -kPi) dth += kTwoPi;
            const double unw = q_hist[bi].back().second + dth;
            q_hist[bi].emplace_back(t, unw);
            q_ang[bi] = th;
            while (q_hist[bi].size() >= 2 && q_hist[bi][1].first <= t - kWin) {
                q_hist[bi].pop_front();
            }
            const double t0 = q_hist[bi].front().first;
            double f = f0_hz;
            if (t - t0 > 1e-9) {
                f = f0_hz + (unw - q_hist[bi].front().second) / (kTwoPi * (t - t0));
            }
            q_f100[bi] = f;
            q_fprev[bi] = f;
            q_tprev[bi] = t;
        }
        fsum += q_f100[bi];
        if (vm < vmin) vmin = vm;
    }

    if (n_bus > 0) {
        q_f_sys = fsum / static_cast<double>(n_bus);
        q_vmin = vmin;
        q_sys_hist.emplace_back(t, q_f_sys);
        while (q_sys_hist.size() >= 2 && q_sys_hist[1].first <= t - kWin) {
            q_sys_hist.pop_front();
        }
        q_rocof = qstop_system_rocof(true, t, q_sys_hist.front().first,
                                     q_f_sys, q_sys_hist.front().second,
                                     q_sys_seg, 0.02);
        q_meas_t = t;
        q_fail = ((std::fabs(q_f_sys - f0_hz) > qcfg.df_hz) ? 1 : 0) |
                 ((q_rocof > qcfg.rocof_hz_s) ? 2 : 0) |
                 ((q_vmin < qcfg.vmin_pu) ? 4 : 0);

        if (qstop_active) {
            if (q_fail == 0) {
                q_fail_since = -1.0;
                if (q_ok_since < 0.0) {
                    q_ok_since = t;
                } else if (t - q_ok_since >= qcfg.t_meas_s) {
                    if (!q_was_pass) {
                        q_was_pass = 1;
                        if (q_pass_t.size() < 8) q_pass_t.push_back(t);
                    }
                    const bool is_band_scr = (qcfg.mode == "band_scr");
                    if (!q_stop_done && (!is_band_scr || scr_sufficient_now)) {
                        q_stop_done = 1;
                        if (q_stop_t < 0.0) {
                            q_stop_t = t;
                            q_stop_held = t - q_ok_since;
                            q_stop_f = q_f_sys;
                            q_stop_r = q_rocof;
                            q_stop_v = q_vmin;
                        }
                    }
                }
            } else {
                q_ok_since = -1.0;
                q_was_pass = 0;
                if (q_fail_since < 0.0) q_fail_since = t;
                if (q_stop_done && t - q_fail_since >= qcfg.t_meas_s) {
                    q_stop_done = 0;
                    q_rearm_n += 1;
                    q_rearm_t = t;
                    q_rearm_f = q_f_sys;
                    q_rearm_v = q_vmin;
                    q_rearm_why = q_fail;
                }
            }
        }
    }

    // 2. Per-IBR causal backward differences and weighted/legacy severity S_i
    constexpr double kSevDv = 0.10;
    constexpr double kSevDrf = 1.0;
    constexpr double kSevDrv = 1.0;
    const bool sev_weighted = (mcfg.severity_mode != "legacy");
    const bool sev_scr = (mcfg.severity_mode == "weighted_scr");
    const double band_hz = (mcfg.jf_mode == "band") ? mcfg.jf_band_hz : 0.0;

    for (int q = 0; q < n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        if (!ibr_online[qi]) continue;
        const int bb = alloc.ibrs[qi].bus_idx;
        const double vr = ys[static_cast<size_t>(2 * bb)];
        const double vi = ys[static_cast<size_t>(2 * bb + 1)];
        const double vm = std::hypot(vr, vi);
        const double vref = v0_mag[static_cast<size_t>(bb)];
        const double jv = std::fabs(vm - vref) / kSevDv;

        if (ibr_mode[qi] == IbrMode::GFM && !release_enabled) {
            sev_records[qi].S = -1.0;
            continue;
        }

        double f_loc = f0_hz, jrf = 0.0, jrv = 0.0;
        const double th = std::atan2(vi, vr);
        if (sev_rate_dirty || sev_restart[qi] || sev_t_hist[qi] < 0.0) {
            sev_t_seg[qi] = t;
            sev_t_hist[qi] = t;
            sev_th[qi] = th;
            sev_vm[qi] = vm;
            sev_f[qi] = f0_hz;
            sev_restart[qi] = 0;
        } else if (t > sev_t_hist[qi] + 1e-12) {
            const double dt = t - sev_t_hist[qi];
            double dth = th - sev_th[qi];
            while (dth > kPi) dth -= kTwoPi;
            while (dth < -kPi) dth += kTwoPi;
            const double f_new = f0_hz + dth / (kTwoPi * dt);
            const double rocof = (f_new - sev_f[qi]) / dt;
            const double rocov = (vm - sev_vm[qi]) / dt;
            sev_f[qi] = f_new;
            sev_vm[qi] = vm;
            sev_th[qi] = th;
            sev_t_hist[qi] = t;
            f_loc = f_new;
            if (t - sev_t_seg[qi] >= 0.02) {
                jrf = std::fabs(rocof) / kSevDrf;
                jrv = std::fabs(rocov) / kSevDrv;
            }
        }

        double jf = 0.0, S = 0.0, jscr = -1.0;
        if (sev_weighted) {
            jf = severity_jf(f_loc, f0_hz, mcfg.sev_df_hz, band_hz);
            if (sev_scr) {
                jscr = (qi < j_scr_vec.size()) ? j_scr_vec[qi] : 0.0;
                S = mcfg.severity_weights[0] * jscr +
                    mcfg.severity_weights[1] * jv +
                    mcfg.severity_weights[2] * jf +
                    mcfg.severity_weights[3] * jrf +
                    mcfg.severity_weights[4] * jrv;
            } else {
                S = mcfg.severity_weights[1] * jv +
                    mcfg.severity_weights[2] * jf +
                    mcfg.severity_weights[3] * jrf +
                    mcfg.severity_weights[4] * jrv;
            }
        } else {
            jf = std::fabs(f_coi_hz - f0_hz) / mcfg.sev_df_hz;
            S = 0.5 * jv + 0.5 * jf;
        }
        if (S < 0.0) S = 0.0;
        if (S > 1.0) S = 1.0;
        sev_records[qi] = {S, jv, jf, jrf, jrv, f_loc, jscr};
    }

    sev_rate_dirty = 0;
}

void FreqEstimator::update_sync_meters(double t,
                                        const dev::DeviceRuntimeAllocation& alloc,
                                        const std::vector<double>& ys) {
    for (int k = 0; k < n_sg; ++k) {
        const auto& sg = alloc.sgs[static_cast<size_t>(k)];
        if (sg.spec.model != SgModelType::Kundur6) continue;
        const int b = sg.bus_idx;
        sync_meters[static_cast<size_t>(k)].sample(
            t,
            ys[static_cast<size_t>(2 * b)],
            ys[static_cast<size_t>(2 * b + 1)],
            sg.spec.kundur6.machine.fbase_Hz);
    }
}

} // namespace gfl::obs
