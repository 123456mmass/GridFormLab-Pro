#include "methods/adaptive_restoration/scr_recruiter.h"

#include "observers/scr_screener.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gfl::methods::adaptive {

void ScrRecruiter::init(int n_ibr) {
    sev_on_since_.assign(static_cast<size_t>(n_ibr), -1.0);
}

bool ScrRecruiter::update_and_maybe_recruit(engine::SimulationSession& session,
                                            const MethodConfig& mcfg,
                                            bool pending_restore,
                                            double& last_up_commit_t,
                                            double& commit_settle_until) {
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    const double t = st.t_s;
    const bool qstop_active = (mcfg.qstop.mode != "off");
    const bool qstop_band_scr = (mcfg.qstop.mode == "band_scr");

    int gra_now = 0;
    for (int on : st.sg_online) {
        if (on) { gra_now = 1; break; }
    }

    // 1. Update per-IBR upward dwell timers on every step
    bool any_hot = false;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        const double S = (qi < st.freq_obs.sev_records.size()) ? st.freq_obs.sev_records[qi].S : -1.0;
        if (S >= 0.0 && S >= mcfg.release.gamma_on) {
            any_hot = true;
        }
        const bool is_gfl = (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFL);
        bool armed = false;
        if (is_gfl) {
            if (qstop_active) {
                armed = !st.freq_obs.q_stop_done && (gra_now == 0 || st.freq_obs.q_fail != 0);
            } else {
                const bool sev_arm = (S >= 0.0 && S >= mcfg.release.gamma_on);
                const bool gra_arm = (mcfg.arm_mode != "none") && (gra_now == 0);
                if (mcfg.arm_mode == "gra") armed = gra_arm;
                else if (mcfg.arm_mode == "either") armed = sev_arm || gra_arm;
                else armed = sev_arm;
            }
        }
        if (is_gfl && armed) {
            if (sev_on_since_[qi] < 0.0) sev_on_since_[qi] = t;
        } else {
            sev_on_since_[qi] = -1.0;
        }
    }

    // 2. Determine whether up-line authority (`up`) is active
    bool up = false;
    const bool scr_sufficient = session.scr_screener().all_gfl_sufficient(
        mcfg.scr_screening.scr_star, st.ibr_online, st.ibr_mode);
    if (qstop_active) {
        if (!st.freq_obs.q_stop_done) {
            if (st.freq_obs.q_fail != 0) up = true;
            else if (qstop_band_scr && !scr_sufficient) up = true;
        }
    } else {
        up = any_hot || ((mcfg.arm_mode != "none") && gra_now == 0);
    }

    if (up && mcfg.release.commit_settle_s > 0.0 && last_up_commit_t >= 0.0 &&
        (t - last_up_commit_t) < mcfg.release.commit_settle_s - 1e-12) {
        up = false;
    }
    if (up && t < commit_settle_until - 1e-12) {
        up = false;
    }

    if (!up) return false;
    if (mcfg.selector_mode == "off") return true;

    // 3. Collect current GFMs and pick baseline candidate `tpick`
    std::vector<double> v0(static_cast<size_t>(alloc.n_bus), 1.0);
    for (int b = 0; b < alloc.n_bus; ++b) v0[static_cast<size_t>(b)] = session.v0_mag(b);

    std::vector<int> cur_gfm;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        if (st.ibr_online[static_cast<size_t>(q)] && st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) {
            cur_gfm.push_back(q);
        }
    }

    auto dwell_met = [&](int q) -> bool {
        const size_t qi = static_cast<size_t>(q);
        return st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFL &&
               sev_on_since_[qi] >= 0.0 &&
               (t - sev_on_since_[qi]) >= mcfg.release.dwell_on_s;
    };

    int tpick = -1;
    std::vector<int> scr_cert_set;
    if (mcfg.selector_mode == "manual_override") {
        for (int idx : mcfg.manual_gfm_set) {
            if (idx >= 0 && idx < alloc.n_ibr && dwell_met(idx)) {
                tpick = idx;
                break;
            }
        }
    } else if (mcfg.selector_mode == "scr_search") {
        scr_cert_set = obs::find_min_scr_gfm_set(st.Ycur, alloc, v0, st.sg_online, st.ibr_online,
                                                 mcfg.scr_screening.scr_star,
                                                 mcfg.scr_screening.n_required, 0.10);
        for (int idx : scr_cert_set) {
            if (idx >= 0 && idx < alloc.n_ibr && dwell_met(idx)) {
                tpick = idx;
                break;
            }
        }
    } else {
        // Automatic mode: ascending device index (prefer SCR-admissible when scr_screening enabled)
        int fallback = -1;
        for (int q = 0; q < alloc.n_ibr; ++q) {
            if (!dwell_met(q)) continue;
            if (fallback < 0) fallback = q;
            if (!mcfg.scr_screening.enabled) {
                tpick = q;
                break;
            }
            std::vector<int> trial = cur_gfm;
            trial.push_back(q);
            if (obs::scr_subset_admissible(trial, st.Ycur, alloc, v0, st.sg_online, st.ibr_online,
                                           mcfg.scr_screening.scr_star, 0.10)) {
                tpick = q;
                break;
            }
        }
        if (tpick < 0) tpick = fallback;
    }

    // 4. QSTOP dwell spacing & pending-restore gate
    if (qstop_active && last_up_commit_t >= 0.0 &&
        (t - last_up_commit_t) < mcfg.qstop.t_dwell_s) {
        tpick = -1;
    }
    if (mcfg.release.enabled && gra_now > 0 && pending_restore) {
        tpick = -1;
    }

    const bool cert_member = (mcfg.selector_mode == "scr_search") &&
        (std::find(scr_cert_set.begin(), scr_cert_set.end(), tpick) != scr_cert_set.end());

    if (mcfg.scr_screening.enabled && !qstop_active && tpick >= 0 && !cert_member && scr_sufficient) {
        tpick = -1;
    }

    // 5. Legacy SCR helper & max-min weakest-remaining-SCR selection (active under QSTOP or SCR gate)
    bool cand_helps = false;
    if ((mcfg.scr_screening.enabled || qstop_active) && tpick >= 0 && !cert_member) {
        auto helps = [&](int v) -> bool {
            std::vector<int> trial = cur_gfm;
            trial.push_back(v);
            return obs::scr_subset_admissible(trial, st.Ycur, alloc, v0, st.sg_online, st.ibr_online,
                                              mcfg.scr_screening.scr_star, 0.10);
        };
        if (helps(tpick)) {
            cand_helps = true;
        } else {
            int alt = -1;
            for (int q = 0; q < alloc.n_ibr && alt < 0; ++q) {
                if (q == tpick || !st.ibr_online[static_cast<size_t>(q)] ||
                    st.ibr_mode[static_cast<size_t>(q)] != IbrMode::GFL) {
                    continue;
                }
                if (mcfg.selector_mode == "manual_override" &&
                    std::find(mcfg.manual_gfm_set.begin(), mcfg.manual_gfm_set.end(), q) == mcfg.manual_gfm_set.end()) {
                    continue;
                }
                if (helps(q)) alt = q;
            }
            if (alt >= 0) {
                tpick = alt;
                cand_helps = true;
            } else {
                auto weakest_remaining_scr = [&](int v) -> double {
                    std::vector<int> sset = cur_gfm;
                    sset.push_back(v);
                    double worst = 1e300;
                    for (int q = 0; q < alloc.n_ibr; ++q) {
                        if (!st.ibr_online[static_cast<size_t>(q)]) continue;
                        if (std::find(sset.begin(), sset.end(), q) != sset.end()) continue;
                        obs::ScrEval sev;
                        const double sc = obs::evaluate_pcc_scr(
                            q, sset, st.Ycur, alloc, v0, st.sg_online, 0.10, sev) ? sev.scr : -1.0;
                        if (sc < worst) worst = sc;
                    }
                    return worst;
                };
                int pick = -1;
                double pick_score = -1e300;
                for (int q = 0; q < alloc.n_ibr; ++q) {
                    if (!st.ibr_online[static_cast<size_t>(q)] ||
                        st.ibr_mode[static_cast<size_t>(q)] != IbrMode::GFL) {
                        continue;
                    }
                    if (mcfg.selector_mode == "manual_override" &&
                        std::find(mcfg.manual_gfm_set.begin(), mcfg.manual_gfm_set.end(), q) == mcfg.manual_gfm_set.end()) {
                        continue;
                    }
                    const double sc = weakest_remaining_scr(q);
                    if (sc > pick_score) {
                        pick_score = sc;
                        pick = q;
                    }
                }
                if (pick >= 0) {
                    tpick = pick;
                    cand_helps = true;
                }
            }
        }
    }

    if (mcfg.scr_screening.enabled && tpick >= 0 && !cert_member && !scr_sufficient && !cand_helps) {
        sev_on_since_[static_cast<size_t>(tpick)] = t;
        tpick = -1;
    }

    if (tpick < 0) return true;

    // 6. Optional SSSA damping gate + fail-closed transfer
    if (mcfg.sssa_gate.enabled) {
        std::vector<int> trial = cur_gfm;
        trial.push_back(tpick);
        const auto sssa = session.evaluate_candidate_sssa(
            trial, mcfg.sssa_gate.equilibrium_solve, mcfg.sssa_gate.continuation, mcfg.sssa_gate.zeta_min);
        if (!sssa.valid || !sssa.passed) {
            sev_on_since_[static_cast<size_t>(tpick)] = t;
            return true;
        }
    }

    const char* ev_label = qstop_active ? "quality_up" : "severity_up";
    if (session.try_switch_ibr_mode(tpick, IbrMode::GFM, mcfg.transfer_tol, ev_label, true) == OK) {
        sev_on_since_[static_cast<size_t>(tpick)] = -1.0;
        last_up_commit_t = t;
        if (mcfg.release.commit_settle_s > 0.0) {
            commit_settle_until = std::max(commit_settle_until, t + mcfg.release.commit_settle_s);
        }
        if (mcfg.arm_mode != "none") {
            for (int q = 0; q < alloc.n_ibr; ++q) {
                if (q != tpick && st.ibr_online[static_cast<size_t>(q)] &&
                    st.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFL) {
                    sev_on_since_[static_cast<size_t>(q)] = t;
                }
            }
        }
    } else {
        sev_on_since_[static_cast<size_t>(tpick)] = t;
    }
    return true;
}

} // namespace gfl::methods::adaptive
