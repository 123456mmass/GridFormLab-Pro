#include "methods/adaptive_restoration/severity_release.h"

#include "observers/scr_screener.h"

#include <cmath>
#include <queue>
#include <vector>

namespace gfl::methods::adaptive {

void SeverityReleaseCoordinator::init(int n_ibr) {
    sev_dn_since_.assign(static_cast<size_t>(n_ibr), -1.0);
    last_release_t_ = -1e30;
    fr_ok_since_ = -1.0;
}

bool SeverityReleaseCoordinator::sg_in_island_of(int ibr_idx, const engine::SimulationSession& session) const {
    const auto& alloc = session.allocation();
    const auto& net = session.network();
    const auto& st = session.state();
    if (ibr_idx < 0 || ibr_idx >= alloc.n_ibr) return false;
    const int nb = alloc.n_bus;
    const int start_bus = alloc.ibrs[static_cast<size_t>(ibr_idx)].bus_idx;
    if (start_bus < 0 || start_bus >= nb) return false;

    std::vector<char> vis(static_cast<size_t>(nb), 0);
    std::queue<int> q;
    vis[static_cast<size_t>(start_bus)] = 1;
    q.push(start_bus);

    while (!q.empty()) {
        const int u = q.front();
        q.pop();
        for (int b = 0; b < net.num_branches(); ++b) {
            if (b < static_cast<int>(st.br_open.size()) && st.br_open[static_cast<size_t>(b)]) continue;
            const auto& br = net.branches[static_cast<size_t>(b)];
            const int f = net.find_bus_index(br.from_ext);
            const int to = net.find_bus_index(br.to_ext);
            if (f == u && to >= 0 && !vis[static_cast<size_t>(to)]) {
                vis[static_cast<size_t>(to)] = 1;
                q.push(to);
            } else if (to == u && f >= 0 && !vis[static_cast<size_t>(f)]) {
                vis[static_cast<size_t>(f)] = 1;
                q.push(f);
            }
        }
    }

    for (int k = 0; k < alloc.n_sg; ++k) {
        if (!st.sg_online[static_cast<size_t>(k)]) continue;
        const int sb = alloc.sgs[static_cast<size_t>(k)].bus_idx;
        if (sb >= 0 && sb < nb && vis[static_cast<size_t>(sb)]) return true;
    }
    return false;
}

void SeverityReleaseCoordinator::update_down_dwell(const engine::SimulationSession& session,
                                                   const MethodConfig& mcfg) {
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    const double t = st.t_s;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        const double S = (qi < st.freq_obs.sev_records.size()) ? st.freq_obs.sev_records[qi].S : -1.0;
        if (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFM && S >= 0.0 && S < mcfg.release.gamma_off) {
            if (sev_dn_since_[qi] < 0.0) sev_dn_since_[qi] = t;
        } else if (sev_dn_since_[qi] >= 0.0 &&
                   (S < 0.0 || S > mcfg.release.gamma_off * (1.0 + mcfg.sev_hyst)) &&
                   (t - sev_dn_since_[qi]) < mcfg.release.dwell_off_s) {
            sev_dn_since_[qi] = -1.0;
        } else if (!st.ibr_online[qi] || st.ibr_mode[qi] != IbrMode::GFM) {
            sev_dn_since_[qi] = -1.0;
        }
    }
}

bool SeverityReleaseCoordinator::maybe_release(engine::SimulationSession& session,
                                               const MethodConfig& mcfg,
                                               bool& release_window,
                                               bool handback_pending,
                                               double last_up_commit_t,
                                               double t_close_edge) {
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    int sg_up = 0;
    for (int on : st.sg_online) {
        if (on) ++sg_up;
    }
    if (!mcfg.release.enabled || sg_up <= 0 || !release_window) return false;

    int gfm_count = 0;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        if (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFM) {
            ++gfm_count;
        }
    }
    if (gfm_count == 0) {
        release_window = false;
        return false;
    }

    const double t = st.t_s;
    const double f0 = session.network().f_base_hz;
    bool ref_holder_locked = false;
    if (mcfg.release.settle_s > 0.0) {
        if (st.freq_obs.q_meas_t >= 0.0 &&
            std::fabs(st.freq_obs.q_f_sys - f0) <= mcfg.release.release_band_hz) {
            if (fr_ok_since_ < 0.0) fr_ok_since_ = t;
        } else {
            fr_ok_since_ = -1.0;
        }
        ref_holder_locked = !(fr_ok_since_ >= 0.0 && (t - fr_ok_since_) >= mcfg.release.settle_s);
    }

    if (handback_pending) return false;

    const bool qstop_active = (mcfg.qstop.mode != "off");
    const bool q_f_bad = (qstop_active && (st.freq_obs.q_fail & 1) != 0);
    if (q_f_bad) return false;
    if (last_release_t_ > -1e20 && (t - last_release_t_) < 2.0 - 1e-12) return false;
    if (mcfg.release.gfm_hold_s > 0.0) {
        if (last_up_commit_t >= 0.0 && (t - last_up_commit_t) < mcfg.release.gfm_hold_s - 1e-12) return false;
        if (t_close_edge > -1e20 && (t - t_close_edge) < mcfg.release.gfm_hold_s - 1e-12) return false;
    }

    std::vector<double> v0(static_cast<size_t>(alloc.n_bus), 1.0);
    for (int b = 0; b < alloc.n_bus; ++b) v0[static_cast<size_t>(b)] = session.v0_mag(b);

    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        if (!st.ibr_online[qi] || st.ibr_mode[qi] != IbrMode::GFM) continue;
        if (!(q != st.ibr_ref_owner || gfm_count <= 1)) continue;
        if (q == st.ibr_ref_owner && ref_holder_locked) continue;
        if (!mcfg.full_handback && q == st.ibr_ref_owner) continue;
        if (sev_dn_since_[qi] < 0.0 || (t - sev_dn_since_[qi]) < mcfg.release.dwell_off_s - 1e-12) continue;

        const double S = (qi < st.freq_obs.sev_records.size()) ? st.freq_obs.sev_records[qi].S : -1.0;
        if (!(S >= 0.0 && S < mcfg.release.gamma_off)) continue;
        if (!sg_in_island_of(q, session)) continue;

        if (mcfg.scr_screening.enabled || mcfg.sssa_gate.enabled) {
            std::vector<int> next_gfm;
            for (int q2 = 0; q2 < alloc.n_ibr; ++q2) {
                if (q2 != q && st.ibr_online[static_cast<size_t>(q2)] &&
                    st.ibr_mode[static_cast<size_t>(q2)] == IbrMode::GFM) {
                    next_gfm.push_back(q2);
                }
            }
            if (mcfg.scr_screening.enabled) {
                if (!obs::scr_subset_admissible(next_gfm, st.Ycur, alloc, v0, st.sg_online, st.ibr_online,
                                                mcfg.scr_screening.scr_star, 0.10)) {
                    continue;
                }
            }
            if (mcfg.sssa_gate.enabled) {
                const auto sssa = session.evaluate_candidate_sssa(
                    next_gfm, mcfg.sssa_gate.equilibrium_solve, mcfg.sssa_gate.continuation, mcfg.sssa_gate.zeta_min);
                if (!sssa.valid || !sssa.passed) continue;
            }
        }

        if (session.try_switch_ibr_mode(q, IbrMode::GFL, mcfg.transfer_tol,
                                        "severity_down", true) == OK) {
            sev_dn_since_[qi] = -1.0;
            last_release_t_ = t;
            return true;
        } else {
            sev_dn_since_[qi] = t;
        }
    }
    return false;
}

} // namespace gfl::methods::adaptive
