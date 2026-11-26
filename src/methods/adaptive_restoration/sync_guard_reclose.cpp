#include "methods/adaptive_restoration/sync_guard_reclose.h"

#include "devices/sg_kundur6_gov.h"
#include "network/json_reader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gfl::methods::adaptive {

namespace {
constexpr double kRadToDeg = 57.2957795130823208768;
constexpr double kDegToRad = 0.01745329251994329577;
} // namespace

void SyncGuardReclose::init(int n_sg) {
    armed_.assign(static_cast<size_t>(n_sg), false);
    armed_t_.assign(static_cast<size_t>(n_sg), -1.0);
    sync_ok_since_.assign(static_cast<size_t>(n_sg), -1.0);
    slip_ok_since_.assign(static_cast<size_t>(n_sg), -1.0);

    fired_.assign(static_cast<size_t>(n_sg), false);
    t_fire_.assign(static_cast<size_t>(n_sg), -1.0);
    p0_accepted_.assign(static_cast<size_t>(n_sg), false);
    p0_rejected_count_.assign(static_cast<size_t>(n_sg), 0);
    p0_neg_run_.assign(static_cast<size_t>(n_sg), 0.0);
    p0_pos_run_.assign(static_cast<size_t>(n_sg), 0.0);
    p0_pos_best_.assign(static_cast<size_t>(n_sg), 0.0);
    p0_min_pe_.assign(static_cast<size_t>(n_sg), 1e300);

    logs_.clear();
    last_reclose_t_ = -1e30;
    t_close_edge_ = -1e30;
    t_close_actual_ = -1e30;
    any_reclosed_ = false;
    sg_ever_off_ = false;
    release_window_ = false;
    load_restore_scheduled_ = false;
    load_restore_done_ = false;
}

void SyncGuardReclose::arm_sg_close(int sg_idx, double t_s) {
    if (sg_idx < 0 || sg_idx >= static_cast<int>(armed_.size())) return;
    const size_t ki = static_cast<size_t>(sg_idx);
    armed_[ki] = true;
    armed_t_[ki] = t_s;
    sync_ok_since_[ki] = -1.0;
    slip_ok_since_[ki] = -1.0;
}

void SyncGuardReclose::on_sg_trip(int sg_idx) {
    sg_ever_off_ = true;
    if (sg_idx < 0 || sg_idx >= static_cast<int>(armed_.size())) return;
    const size_t ki = static_cast<size_t>(sg_idx);
    fired_[ki] = false;
    p0_accepted_[ki] = false;
}

bool SyncGuardReclose::any_p0_pending(const engine::EngineMutableState& st) const {
    for (size_t k = 0; k < fired_.size() && k < st.sg_online.size(); ++k) {
        if (fired_[k] && st.sg_online[k] == 1 && !p0_accepted_[k]) return true;
    }
    return false;
}

bool SyncGuardReclose::fleet_back(const engine::EngineMutableState& st) const {
    if (!load_restore_done_) return false;
    for (size_t k = 0; k < st.sg_online.size(); ++k) {
        if (st.sg_online[k] != 1) return false;
        if (k < fired_.size() && fired_[k] && !p0_accepted_[k]) return false;
    }
    return true;
}

void SyncGuardReclose::maybe_open_calm_window(const engine::SimulationSession& session,
                                              const MethodConfig& mcfg,
                                              bool rd_busy,
                                              const std::vector<double>& sev_dn_since) {
    if (!mcfg.release.enabled || release_window_ || sg_ever_off_) return;
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    if (rd_busy || any_p0_pending(st)) return;
    for (int k = 0; k < alloc.n_sg; ++k) {
        if (st.sg_online[static_cast<size_t>(k)] != 1) return;
    }
    const double t = st.t_s;
    for (int q = 0; q < alloc.n_ibr; ++q) {
        const size_t qi = static_cast<size_t>(q);
        if (st.ibr_online[qi] && st.ibr_mode[qi] == IbrMode::GFM) {
            if (qi >= sev_dn_since.size() || sev_dn_since[qi] < 0.0 ||
                (t - sev_dn_since[qi]) < mcfg.release.dwell_off_s - 1e-12) {
                return;
            }
        }
    }
    bool had_up = false;
    for (const auto& ev : st.mode_events) {
        if (ev.committed == 1 && ev.from_mode == IbrMode::GFL && ev.to_mode == IbrMode::GFM) {
            had_up = true;
            break;
        }
    }
    if (had_up) {
        release_window_ = true;
    }
}

void SyncGuardReclose::step(engine::SimulationSession& session,
                            const MethodConfig& mcfg,
                            double h_s,
                            int& first_accept_sg_out,
                            int& p0_rejected_sg_out) {
    first_accept_sg_out = -1;
    p0_rejected_sg_out = -1;
    const auto& st = session.state();
    const auto& alloc = session.allocation();
    const auto& rg = mcfg.reclose_guard;
    const double t = st.t_s;
    const double f0 = session.network().f_base_hz;

    // 1. Evaluate synchronism guard on armed offline SGs
    for (int k = 0; k < alloc.n_sg; ++k) {
        const size_t ki = static_cast<size_t>(k);
        if (!armed_[ki]) continue;
        if (st.sg_online[ki]) {
            armed_[ki] = false;
            continue;
        }
        const auto& sg = alloc.sgs[ki];
        if (sg.spec.model != SgModelType::Kundur6) {
            if (session.try_close_sg_breaker(k, 1.0, "classical_reclose") == OK) {
                armed_[ki] = false;
                fired_[ki] = true;
                t_fire_[ki] = t;
                p0_accepted_[ki] = true;
                release_window_ = true;
                t_close_edge_ = t;
                last_reclose_t_ = t;
                any_reclosed_ = true;
                first_accept_sg_out = k;
            }
            continue;
        }

        const auto* k6 = static_cast<const dev::SgKundur6Device*>(sg.device.get());
        const int bb = sg.bus_idx;
        const double vr = st.ys[static_cast<size_t>(2 * bb)];
        const double vi = st.ys[static_cast<size_t>(2 * bb + 1)];

        double efd = st.u_sg[2 * ki + 1];
        if (alloc.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            efd = st.xs[static_cast<size_t>(sg.exc_state_offset + 1)];
        }
        const dev::SgKundur6Inputs u{st.u_sg[2 * ki], efd, st.sg_external_trim[ki]};
        dev::SgKundur6PlantObs obs{};
        if (dev::sg_kundur6_plant_observe(&st.xs[static_cast<size_t>(sg.state_offset)],
                                         vr, vi, u, 0, k6->params(), obs) != OK) {
            sync_ok_since_[ki] = -1.0;
            slip_ok_since_[ki] = -1.0;
            continue;
        }

        const auto& meter = st.freq_obs.sync_meters[ki];
        const int meter_valid = (meter.valid && std::fabs(meter.stamp - t) <= std::max(1e-6, h_s) + 1e-12) ? 1 : 0;
        const dev::SgKundur6SyncLimits lim{rg.dV_max_pu, rg.dtheta_max_deg * kDegToRad, rg.df_max_hz};
        dev::SgKundur6SyncResult sres{};
        if (dev::sg_kundur6_plant_sync(obs, vr, vi, meter.frequency, meter_valid, lim, sres) != OK ||
            !sres.measurement_valid) {
            sync_ok_since_[ki] = -1.0;
            slip_ok_since_[ki] = -1.0;
            continue;
        }

        if (mcfg.full_handback) {
            if (!std::isfinite(obs.frequency_machine_Hz) || !std::isfinite(meter.frequency) ||
                std::fabs(obs.frequency_machine_Hz - f0) > rg.nominal_band_hz ||
                std::fabs(meter.frequency - f0) > rg.nominal_band_hz) {
                sync_ok_since_[ki] = -1.0;
                slip_ok_since_[ki] = -1.0;
                continue;
            }
        }

        bool cond_ok = (sres.permitted != 0);
        if (rg.guard_slip) {
            const double w = st.xs[static_cast<size_t>(sg.state_offset + 1)];
            if (std::fabs(w - 1.0) <= rg.guard_slip_pu) {
                if (slip_ok_since_[ki] < 0.0) slip_ok_since_[ki] = t;
            } else {
                slip_ok_since_[ki] = -1.0;
            }
            if (slip_ok_since_[ki] < 0.0 || (t - slip_ok_since_[ki]) < rg.guard_slip_dwell_s - 1e-12) {
                cond_ok = false;
            }
        }
        if (rg.guard_df_droop && std::fabs(st.freq_obs.f_coi_hz - f0) > rg.nominal_band_hz) {
            cond_ok = false;
        }

        if (cond_ok) {
            if (sync_ok_since_[ki] < 0.0) sync_ok_since_[ki] = t;
            if ((t - sync_ok_since_[ki]) >= rg.dwell_s - 1e-12) {
                const Status rc = session.try_close_sg_breaker(k, rg.sg_reclose_p0_frac, "sync_guard_reclose");
                if (rc == OK) {
                    logs_.push_back({t, k, true, sres.delta_voltage_system_pu, sres.delta_frequency_Hz,
                                     sres.delta_angle_rad * kRadToDeg, "committed"});
                    armed_[ki] = false;
                    fired_[ki] = true;
                    t_fire_[ki] = t;
                    p0_accepted_[ki] = false;
                    p0_neg_run_[ki] = 0.0;
                    p0_pos_run_[ki] = 0.0;
                    p0_pos_best_[ki] = 0.0;
                    p0_min_pe_[ki] = 1e300;
                    last_reclose_t_ = t;
                    any_reclosed_ = true;
                } else {
                    logs_.push_back({t, k, false, sres.delta_voltage_system_pu, sres.delta_frequency_Hz,
                                     sres.delta_angle_rad * kRadToDeg, "breaker_close_rejected"});
                    sync_ok_since_[ki] = -1.0;
                }
            }
        } else {
            sync_ok_since_[ki] = -1.0;
        }
    }

    // 2. Post-close P0 first-swing window verification (`reclose_p0_gate`)
    for (int k = 0; k < alloc.n_sg; ++k) {
        const size_t ki = static_cast<size_t>(k);
        if (!fired_[ki] || st.sg_online[ki] != 1 || p0_accepted_[ki]) continue;

        auto accept_close = [&]() {
            p0_accepted_[ki] = true;
            release_window_ = true;
            t_close_edge_ = t;
            first_accept_sg_out = k;
            if (!load_restore_done_ && !load_restore_scheduled_ && rg.load_restore_after_reclose_s >= 0.0) {
                t_close_actual_ = t_fire_[ki];
                ScheduledEvent lev;
                lev.t_s = t_fire_[ki] + rg.load_restore_after_reclose_s;
                lev.kind = EventKind::BusLoadRestore;
                session.schedule_runtime_event(lev);
                load_restore_scheduled_ = true;
            }
        };

        if (!rg.p0_gate) {
            accept_close();
            continue;
        }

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
        const double Pe = vr * ic.ir + vi * ic.ii;
        if (Pe < p0_min_pe_[ki]) p0_min_pe_[ki] = Pe;

        const double dt_fire = t - t_fire_[ki];
        const bool is_recovery = (rg.p0_mode == "recovery");
        if (dt_fire <= rg.p0_window_s) {
            p0_neg_run_[ki] = (Pe < 0.0) ? (p0_neg_run_[ki] + h_s) : 0.0;
            if (is_recovery) {
                p0_pos_run_[ki] = (Pe >= 0.0) ? (p0_pos_run_[ki] + h_s) : 0.0;
                p0_pos_best_[ki] = std::max(p0_pos_best_[ki], p0_pos_run_[ki]);
            } else if (Pe < 0.0 && p0_neg_run_[ki] >= rg.p0_neg_hold_s) {
                session.reopen_sg_breaker(k, "p0_negative_reject");
                fired_[ki] = false;
                armed_[ki] = true;
                sync_ok_since_[ki] = -1.0;
                p0_rejected_count_[ki] += 1;
                p0_rejected_sg_out = k;
            }
        } else {
            if (is_recovery && p0_pos_best_[ki] < rg.p0_recover_hold_s) {
                session.reopen_sg_breaker(k, "p0_recovery_expired");
                fired_[ki] = false;
                armed_[ki] = true;
                sync_ok_since_[ki] = -1.0;
                p0_rejected_count_[ki] += 1;
                p0_rejected_sg_out = k;
            } else {
                accept_close();
            }
        }
    }
}

bool SyncGuardReclose::write_guard_json(const std::string& out_dir) const {
    if (out_dir.empty()) return true;
    const std::string path = out_dir + "/guard_stage2.json";
    std::FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    std::fprintf(fp, "{\n  \"any_reclosed\": %s,\n  \"last_reclose_t_s\": %.9f,\n  \"events\": [\n",
                 any_reclosed_ ? "true" : "false", any_reclosed_ ? last_reclose_t_ : -1.0);
    for (size_t i = 0; i < logs_.size(); ++i) {
        const auto& l = logs_[i];
        std::fprintf(fp,
            "    {\"t_s\": %.9f, \"sg_index\": %d, \"permitted\": %s, "
            "\"dV_pu\": %.9g, \"df_hz\": %.9g, \"dtheta_deg\": %.9g, \"status\": \"%s\"}%s\n",
            l.t_s, l.sg_index, l.permitted ? "true" : "false",
            l.dv_pu, l.df_hz, l.dtheta_deg, net::json_escape(l.status).c_str(),
            (i + 1 < logs_.size()) ? "," : "");
    }
    std::fprintf(fp, "  ]\n}\n");
    std::fclose(fp);
    return true;
}

} // namespace gfl::methods::adaptive
