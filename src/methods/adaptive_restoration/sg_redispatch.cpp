#include "methods/adaptive_restoration/sg_redispatch.h"

#include "devices/sg_kundur6_gov.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gfl::methods::adaptive {

namespace {

inline bool is_busy(RdStatus s) {
    return s == RdStatus::Armed || s == RdStatus::Active;
}

inline bool is_terminal(RdStatus s) {
    return s == RdStatus::Full || s == RdStatus::Assisted || s == RdStatus::Aborted;
}

inline double slew_val(double current, double target, double step) {
    if (step < 0.0) step = 0.0;
    return current + std::clamp(target - current, -step, step);
}

inline double device_target_val(double target_total, double share, double cap,
                                double base_ref, double base_ref_total) {
    const double tol = 1e-9 * (1.0 + std::fabs(base_ref_total));
    if (std::fabs(target_total - base_ref_total) <= tol) {
        return std::clamp(base_ref, 0.0, cap);
    }
    return std::clamp(target_total * share, 0.0, cap);
}

struct FleetMeasured {
    double t = 0.0, h = 0.0;
    double sg_pe = 0.0, sg_pe_total = 0.0;
    double mechanical_max = 0.0;
    double cap = 0.0, cap_total = 0.0;
    double base_ref = 0.0, base_ref_total = 0.0;
    double ref = 0.0;
    double ibr_scheduled = 0.0, ibr_ref = 0.0, ibr_actual = 0.0;
    double frequency = 60.0, rocof = 0.0, vmin = 2.0;
    bool quality_valid = true, quality_pass = true, normal_load = false;
};

struct FleetCmd {
    bool sg_turn = false;
    bool ibr_turn = false;
    double support = 0.0;
    double allowance = 0.0;
};

FleetCmd fleet_update(RdFleetState& f, const RedispatchConfig& c, const FleetMeasured& m, double f0_hz) {
    FleetCmd out;
    out.support = f.support_ref;
    const double ferr = f0_hz - m.frequency;

    if (!f.active) {
        f.support_ref = std::max(0.0, m.ibr_ref - m.ibr_scheduled);
        f.filtered = false;
        out.support = f.support_ref;
        return out;
    }

    const bool bad_now = (!m.quality_valid) || (!(m.vmin >= 0.9)) || (m.rocof > 1.0);
    f.bad_run = bad_now ? (f.bad_run + m.h) : 0.0;
    if (f.bad_run >= 0.20) {
        if (!f.filtered) {
            f.support_ref = std::max(0.0, m.ibr_ref - m.ibr_scheduled);
            f.filtered = true;
        }
        out.support = f.support_ref;
        return out;
    }

    const double demand = m.sg_pe_total + m.ibr_actual;
    if (!f.filtered) {
        f.demand_f = demand;
        f.pe_f = m.sg_pe_total;
        f.credit = 0.0;
        f.pe_start = f.pe_f;
        f.demand_start = f.demand_f;
        f.credit_pe_seen = 0.0;
        f.credit_dem_seen = 0.0;
        f.support_ref = std::max(0.0, m.ibr_ref - m.ibr_scheduled);
        f.filtered = true;
    }

    constexpr double kTau = 2.0;
    const double a = m.h / (kTau + m.h);
    f.demand_f += a * (demand - f.demand_f);
    f.pe_f += a * (m.sg_pe_total - f.pe_f);

    constexpr double kNoise = 1e-3;
    if (f.pe_start == f.pe_start) {
        const double net_pe = f.pe_f - f.pe_start;
        const double net_dem = f.demand_f - f.demand_start;
        if (net_pe > f.credit_pe_seen + kNoise) {
            f.credit += net_pe - f.credit_pe_seen;
            f.credit_pe_seen = net_pe;
        }
        if (net_dem < -(f.credit_dem_seen + kNoise)) {
            f.credit += -(net_dem - f.credit_dem_seen);
            f.credit_dem_seen = net_dem;
        } else if (net_dem > f.credit_dem_seen + kNoise) {
            f.credit = std::max(0.0, f.credit - (net_dem - f.credit_dem_seen));
            f.credit_dem_seen = net_dem;
        }
    }
    if (f.credit < 0.0) f.credit = 0.0;

    f.cap_total = (m.cap_total > 1e-9) ? m.cap_total : m.cap;
    const double ref_total_now = m.base_ref_total - m.base_ref + m.ref;
    const double needed = f.demand_f - m.ibr_scheduled;
    if (m.normal_load && c.restore_schedule) {
        f.target_total = std::min(m.base_ref_total, f.cap_total);
        f.saturated = m.base_ref_total > f.cap_total;
        f.support_target = std::max(0.0, m.base_ref_total - f.target_total);
    } else if (m.normal_load) {
        double want = std::max(m.base_ref_total, needed);
        f.saturated = want > f.cap_total;
        want = std::min(want, f.cap_total);
        f.target_total = want;
        f.support_target = std::max(0.0, needed - want);
    } else {
        double want = std::max(needed, m.base_ref_total);
        f.saturated = want > f.cap_total;
        want = std::min(want, f.cap_total);
        if (ferr < -c.deadband_hz && want > ref_total_now) want = ref_total_now;
        if (std::fabs(want - ref_total_now) < 0.02) want = ref_total_now;
        f.target_total = want;
        f.support_target = std::max(0.0, f.demand_f - m.ibr_scheduled - want);
    }

    const double allot_ibr = 2.0 * c.support_rate_pu_s * m.h;
    if (f.support_target < f.support_ref) {
        double budget = std::max(0.0, f.support_ref - f.support_target);
        if (budget > f.credit) budget = f.credit;
        if (budget > allot_ibr) budget = allot_ibr;
        if (m.normal_load && c.restore_schedule && m.quality_pass && std::fabs(ferr) <= c.fband_hz) {
            budget = std::min(std::max(0.0, f.support_ref - f.support_target), allot_ibr);
        }
        if (ferr < -c.deadband_hz) {
            const double boost = (ferr < -0.25) ? 2.0 : 1.5;
            const double fast = std::min(std::max(0.0, f.support_ref - f.support_target), boost * allot_ibr);
            if (fast > budget) budget = fast;
        }
        f.credit = std::max(0.0, f.credit - budget);
        f.support_ref = std::max(0.0, f.support_ref - budget);
    } else if (f.support_target > f.support_ref) {
        const double add = std::min(f.support_target - f.support_ref, allot_ibr);
        f.support_ref += add;
    }

    if (f.active) {
        if (f.parity == 0) out.sg_turn = true;
        else out.ibr_turn = true;
        f.parity = 1 - f.parity;
    }
    out.allowance = out.ibr_turn ? allot_ibr : 2.0 * c.rate_pu_s * m.h;
    out.support = f.support_ref;
    return out;
}

struct DeviceCmd {
    bool sg_turn = false;
    bool transition = false;
    double sg_ref = 0.0;
};

DeviceCmd device_step(RdSgState& s, const RdFleetState& f, const RedispatchConfig& c,
                      const FleetMeasured& m, double share, bool sg_turn, double f0_hz) {
    DeviceCmd out;
    out.sg_ref = m.ref;
    if (s.status == RdStatus::Idle || s.status == RdStatus::Aborted || s.status == RdStatus::Full) {
        return out;
    }
    if (s.status == RdStatus::Assisted) {
        if (!m.normal_load) return out;
        s.status = RdStatus::Active;
        s.start = m.t;
        s.since = -1.0;
        out.transition = true;
    }
    if (s.status == RdStatus::Armed) {
        if (m.t < s.start || !m.quality_valid) return out;
        s.status = RdStatus::Active;
        s.since = -1.0;
        out.transition = true;
    }
    if (!m.quality_valid || !(m.vmin >= 0.9) || m.rocof > 1.0) {
        s.since = -1.0;
        if (m.t - s.start > c.timeout_s) {
            s.status = RdStatus::Aborted;
            s.since = -1.0;
            out.transition = true;
        }
        return out;
    }

    s.target = device_target_val(f.target_total, share, m.cap, m.base_ref, m.base_ref_total);
    if (!m.normal_load && std::fabs(s.target - m.ref) < 0.02) {
        s.target = m.ref;
    }

    const double allot = 2.0 * c.rate_pu_s * m.h;
    if (sg_turn) {
        out.sg_turn = true;
        out.sg_ref = slew_val(m.ref, s.target, allot);
    }

    const double ferr = f0_hz - m.frequency;
    const double ref_total_now = m.base_ref_total - m.base_ref + m.ref;
    const bool refs_ok = std::fabs(ref_total_now - f.target_total) <= c.eps_pu;
    const bool support_ok = std::fabs(f.support_ref - f.support_target) <=
                            std::max(c.eps_pu, 2.0 * c.support_rate_pu_s * m.h);
    const bool freq_ok = std::fabs(ferr) <= c.fband_hz;

    const bool full_ok = m.normal_load && refs_ok && support_ok &&
                         (f.support_ref <= c.eps_pu) &&
                         (std::fabs(m.ref - m.base_ref) <= c.eps_pu) && freq_ok;
    const bool at_cap = m.ref >= f.cap_total - std::max(0.05, 2.0 * c.eps_pu);
    const bool assisted_ok = f.saturated && refs_ok && at_cap && support_ok && (f.support_target > c.eps_pu);

    if (full_ok || assisted_ok) {
        if (s.since < 0.0) s.since = m.t;
        if (m.t - s.since >= c.hold_s) {
            s.status = full_ok ? RdStatus::Full : RdStatus::Assisted;
            out.sg_turn = false;
            out.sg_ref = m.ref;
            out.transition = true;
        }
    } else {
        s.since = -1.0;
    }
    if (s.status == RdStatus::Active && m.t - s.start > c.timeout_s) {
        s.status = RdStatus::Aborted;
        s.since = -1.0;
        out.sg_turn = false;
        out.transition = true;
    }
    return out;
}

} // namespace

void SgRedispatchCoordinator::init(int n_sg) {
    states_.assign(static_cast<size_t>(n_sg), {});
    fleet_ = RdFleetState{};
}

void SgRedispatchCoordinator::arm_all_online(const engine::SimulationSession& session, double t_next, double delay_s) {
    const auto& st = session.state();
    bool episode_open = false;
    for (const auto& s : states_) {
        if (is_busy(s.status)) {
            episode_open = true;
            break;
        }
    }
    if (!episode_open) {
        fleet_ = RdFleetState{};
    }
    for (size_t k = 0; k < states_.size() && k < st.sg_online.size(); ++k) {
        if (st.sg_online[k] != 1) continue;
        states_[k] = RdSgState{RdStatus::Armed, t_next + delay_s, -1.0, 0.0};
    }
}

void SgRedispatchCoordinator::halt_busy() {
    for (auto& s : states_) {
        if (is_busy(s.status)) {
            s.status = RdStatus::Aborted;
            s.since = -1.0;
        }
    }
}

bool SgRedispatchCoordinator::any_busy() const {
    for (const auto& s : states_) {
        if (is_busy(s.status)) return true;
    }
    return false;
}

bool SgRedispatchCoordinator::all_full(int n_sg) const {
    if (n_sg <= 0 || static_cast<int>(states_.size()) < n_sg) return false;
    for (int k = 0; k < n_sg; ++k) {
        if (states_[static_cast<size_t>(k)].status != RdStatus::Full) return false;
    }
    return true;
}

void SgRedispatchCoordinator::step(engine::SimulationSession& session,
                                   const MethodConfig& mcfg,
                                   double h_s,
                                   bool load_restore_done) {
    const auto& rd = mcfg.redispatch;
    const auto& alloc = session.allocation();
    if (!rd.enabled || alloc.n_ibr <= 0 || !(h_s > 0.0)) return;

    const auto& st = session.state();
    const double t = st.t_s;
    const double f0 = session.network().f_base_hz;
    const bool qstop_active = (mcfg.qstop.mode != "off");

    // 1. Online IBR scheduled, live ref, actual power, and rating weights
    double ibr_sched = 0.0, ibr_refsum = 0.0, ibr_actual = 0.0;
    double wsum = 0.0;
    std::vector<double> ibr_weights(static_cast<size_t>(alloc.n_ibr), 0.0);
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        if (!st.ibr_online[qi]) continue;
        const auto& ibr = alloc.ibrs[qi];
        ibr_sched += ibr.u0[0];
        ibr_refsum += st.u_live[3 * qi + 0];
        const double kap = ibr.resolved_params.kappa;
        const double wq = (kap > 0.0) ? (1.0 / kap) : 1.0;
        ibr_weights[qi] = wq;
        wsum += wq;

        const int bb = ibr.bus_idx;
        const double vr = st.ys[static_cast<size_t>(2 * bb)];
        const double vi = st.ys[static_cast<size_t>(2 * bb + 1)];
        DeviceRuntimeView rt{1, st.ibr_mode[qi], &st.u_live[3 * qi], 3, {}, 0.0};
        CurrentPhasor ic{};
        if (ibr.device->eval_network_current(&st.xs[static_cast<size_t>(ibr.state_offset)], {vr, vi}, rt, ic) == OK) {
            ibr_actual += vr * ic.ir + vi * ic.ii;
        }
    }

    // 2. Per-SG affine conversion & controlled totals (armed/active/full/assisted)
    std::vector<double> sg_gain(static_cast<size_t>(alloc.n_sg), 1.0);
    std::vector<double> sg_offset(static_cast<size_t>(alloc.n_sg), 0.0);
    std::vector<double> sg_pe(static_cast<size_t>(alloc.n_sg), 0.0);
    std::vector<double> sg_cap(static_cast<size_t>(alloc.n_sg), 1e300);
    std::vector<double> sg_ref(static_cast<size_t>(alloc.n_sg), 0.0);
    std::vector<double> sg_mech_max(static_cast<size_t>(alloc.n_sg), 1e300);

    double sg_pe_total = 0.0, cap_total = 0.0, base_total = 0.0, ref_total = 0.0;
    int ctrl_count = 0;
    for (int k = 0; k < alloc.n_sg; ++k) {
        const size_t ki = static_cast<size_t>(k);
        if (st.sg_online[ki] != 1) continue;
        const RdStatus rs = states_[ki].status;
        if (rs == RdStatus::Idle || rs == RdStatus::Aborted) continue;

        const auto& sg = alloc.sgs[ki];
        const int bb = sg.bus_idx;
        const double vr = st.ys[static_cast<size_t>(2 * bb)];
        const double vi = st.ys[static_cast<size_t>(2 * bb + 1)];
        double u3[3] = {st.u_sg[2 * ki], st.u_sg[2 * ki + 1], st.sg_external_trim[ki]};
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            u3[1] = st.xs[static_cast<size_t>(sg.exc_state_offset + 1)];
        }
        DeviceRuntimeView rt{1, IbrMode::GFL, u3, 3, {}, 0.0};
        CurrentPhasor ic{};
        sg.device->eval_network_current(&st.xs[static_cast<size_t>(sg.state_offset)], {vr, vi}, rt, ic);
        sg_pe[ki] = vr * ic.ir + vi * ic.ii;

        if (sg.spec.model == SgModelType::Kundur6) {
            const auto* k6 = static_cast<const dev::SgKundur6Device*>(sg.device.get());
            if (!k6->reference_affine(&st.xs[static_cast<size_t>(sg.state_offset)],
                                      vr, vi, st.sg_external_trim[ki], sg_gain[ki], sg_offset[ki]) ||
                !(sg_gain[ki] > 0.0)) {
                continue;
            }
            sg_mech_max[ki] = k6->pmax_sys();
            const double raw_cap = k6->reference_cap(&st.xs[static_cast<size_t>(sg.state_offset)],
                                                     st.sg_external_trim[ki], rd.margin_pu);
            sg_cap[ki] = std::max(0.0, (raw_cap - sg_offset[ki]) / sg_gain[ki]);
        }
        sg_ref[ki] = (st.u_sg[2 * ki] - sg_offset[ki]) / sg_gain[ki];

        sg_pe_total += sg_pe[ki];
        cap_total += sg_cap[ki];
        base_total += st.sg_base_ref[ki];
        ref_total += sg_ref[ki];
        ++ctrl_count;
    }
    if (ctrl_count == 0) {
        sg_pe_total = 0.0;
        cap_total = 1e-9;
    }

    // 3. Fleet update
    FleetCmd fleet_cmd;
    {
        FleetMeasured fm;
        fm.t = t;
        fm.h = h_s;
        fm.sg_pe_total = sg_pe_total;
        fm.cap_total = cap_total;
        fm.base_ref_total = base_total;
        fm.base_ref = base_total;
        fm.ref = ref_total;
        fm.ibr_scheduled = ibr_sched;
        fm.ibr_ref = ibr_refsum;
        fm.ibr_actual = ibr_actual;
        fm.frequency = st.freq_obs.q_f_sys;
        fm.rocof = st.freq_obs.q_rocof;
        fm.vmin = st.freq_obs.q_vmin;
        fm.quality_valid = !qstop_active || (st.freq_obs.q_meas_t > 0.0);
        fm.quality_pass = !qstop_active || (st.freq_obs.q_fail == 0);
        fm.normal_load = load_restore_done;

        if (any_busy() && ibr_actual != 0.0) {
            fleet_.active = true;
            fleet_cmd = fleet_update(fleet_, rd, fm, f0);
        } else {
            fleet_.active = false;
            fleet_cmd.support = fleet_.support_ref;
        }
    }

    // 4. Per-SG steps & reference writes
    bool any_trans = false;
    for (int k = 0; k < alloc.n_sg; ++k) {
        const size_t ki = static_cast<size_t>(k);
        if (is_terminal(states_[ki].status) || states_[ki].status == RdStatus::Idle) continue;
        if (st.sg_online[ki] != 1) continue;

        FleetMeasured m;
        m.t = t;
        m.h = h_s;
        m.sg_pe = sg_pe[ki];
        m.sg_pe_total = sg_pe_total;
        m.mechanical_max = sg_mech_max[ki];
        m.cap = sg_cap[ki];
        m.cap_total = cap_total;
        m.base_ref = st.sg_base_ref[ki];
        m.base_ref_total = base_total;
        m.ref = sg_ref[ki];
        m.ibr_scheduled = ibr_sched;
        m.ibr_ref = ibr_refsum;
        m.ibr_actual = ibr_actual;
        m.frequency = st.freq_obs.q_f_sys;
        m.rocof = st.freq_obs.q_rocof;
        m.vmin = st.freq_obs.q_vmin;
        m.quality_valid = !qstop_active || (st.freq_obs.q_meas_t > 0.0);
        m.quality_pass = !qstop_active || (st.freq_obs.q_fail == 0);
        m.normal_load = load_restore_done;

        const double share = (cap_total > 1e-9) ? (m.cap / cap_total) : 1.0;
        const DeviceCmd cmd = device_step(states_[ki], fleet_, rd, m, share, fleet_cmd.sg_turn, f0);
        if (cmd.sg_turn) {
            const double p_gov = std::max(0.0, sg_gain[ki] * cmd.sg_ref + sg_offset[ki]);
            session.set_sg_ref_and_trim(k, p_gov, st.sg_external_trim[ki]);
        }
        if (cmd.transition) any_trans = true;
    }

    // 5. Alternating IBR turn (updates active power only; leaves Q_ref untouched for recovery_ramps)
    if (fleet_cmd.ibr_turn && wsum > 0.0) {
        const double total_supp = std::max(0.0, fleet_cmd.support);
        for (int q = 0; q < alloc.n_ibr; ++q) {
            const size_t qi = static_cast<size_t>(q);
            if (!st.ibr_online[qi]) continue;
            const double w = ibr_weights[qi] / wsum;
            const double p_cmd = alloc.ibrs[qi].u0[0] + total_supp * w;
            session.set_ibr_ref(q, p_cmd, st.u_live[3 * qi + 1], 0.0);
        }
    }

    if (any_trans) {
        session.mutable_freq_obs().mark_discontinuity(-1);
    }
}

} // namespace gfl::methods::adaptive
