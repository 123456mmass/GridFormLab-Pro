#include "engine/simulation_session.h"

#include "devices/ibr_dual.h"
#include "devices/sg_kundur6_gov.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace gfl::engine {

bool SimulationSession::init(const net::NetworkModel& net,
                             const dev::CaseDevices& case_devices,
                             const StudyConfig& study_cfg,
                             IMethod* method,
                             const std::string& out_dir,
                             std::string* err_out) {
    auto fail = [&](const std::string& msg) {
        last_error_ = msg;
        if (err_out) *err_out = msg;
        return false;
    };

    initialized_ = false;
    finalized_ = false;
    halted_ = false;
    converged_ = true;

    net_ = net;
    case_devs_ = case_devices;
    cfg_ = study_cfg;
    out_dir_ = out_dir;
    method_ = method;

    if (net::solve_power_flow(net_, cfg_.pf, pf_res_) != OK || !pf_res_.converged) {
        return fail("Power flow failed: " + pf_res_.error_message);
    }

    std::string dev_err;
    if (!dev::materialize_device_allocation(net_, pf_res_, case_devs_, alloc_, dev_err)) {
        return fail("Device allocation failed: " + dev_err);
    }

    v0_complex_ = pf_res_.v_complex;
    v0_mag_.resize(static_cast<size_t>(alloc_.n_bus));
    for (int b = 0; b < alloc_.n_bus; ++b) {
        v0_mag_[static_cast<size_t>(b)] = std::abs(v0_complex_[static_cast<size_t>(b)]);
    }

    has_kundur6_ = false;
    for (const auto& sg : alloc_.sgs) {
        if (sg.spec.model == SgModelType::Kundur6) has_kundur6_ = true;
    }

    // Sort events chronologically while preserving original relative order
    sorted_events_ = cfg_.events;
    std::stable_sort(sorted_events_.begin(), sorted_events_.end(),
                     [](const ScheduledEvent& a, const ScheduledEvent& b) {
                         return a.t_s < b.t_s;
                     });

    // Populate EngineMutableState
    st_ = EngineMutableState{};
    st_.t_s = 0.0;
    st_.adaptive_dt_s = cfg_.solver.dt_s;
    st_.xs.assign(alloc_.y0.begin(), alloc_.y0.begin() + alloc_.nx_dyn);
    st_.ys.assign(alloc_.y0.begin() + alloc_.nx_dyn, alloc_.y0.end());
    st_.f0.assign(static_cast<size_t>(alloc_.nx_dyn), 0.0);

    st_.u_live.resize(static_cast<size_t>(3 * alloc_.n_ibr));
    st_.ibr_online.resize(static_cast<size_t>(alloc_.n_ibr));
    st_.ibr_mode.resize(static_cast<size_t>(alloc_.n_ibr));
    st_.ibr_frz.assign(static_cast<size_t>(alloc_.n_ibr), {});
    st_.ibr_a0.resize(static_cast<size_t>(alloc_.n_ibr));
    st_.ibr_turn.assign(static_cast<size_t>(alloc_.n_ibr), 0);
    for (int q = 0; q < alloc_.n_ibr; ++q) {
        const auto& ibr = alloc_.ibrs[static_cast<size_t>(q)];
        st_.u_live[static_cast<size_t>(3 * q + 0)] = ibr.u0[0];
        st_.u_live[static_cast<size_t>(3 * q + 1)] = ibr.u0[1];
        st_.u_live[static_cast<size_t>(3 * q + 2)] = ibr.u0[2];
        st_.ibr_online[static_cast<size_t>(q)] = ibr.spec.initial_online;
        st_.ibr_mode[static_cast<size_t>(q)] = ibr.spec.initial_mode;
        if (ibr.spec.initial_mode == IbrMode::GFM && ibr.spec.initial_online && st_.ibr_ref_owner < 0) {
            st_.ibr_ref_owner = q;
        }
        st_.ibr_a0[static_cast<size_t>(q)] = std::arg(v0_complex_[static_cast<size_t>(ibr.bus_idx)]);
    }

    st_.u_sg.resize(static_cast<size_t>(2 * alloc_.n_sg));
    st_.sg_external_trim.assign(static_cast<size_t>(alloc_.n_sg), 0.0);
    st_.sg_base_ref.resize(static_cast<size_t>(alloc_.n_sg));
    st_.sg_online.resize(static_cast<size_t>(alloc_.n_sg));
    st_.sg_turn.assign(static_cast<size_t>(alloc_.n_sg), 0);
    st_.sg_pll_turn.assign(static_cast<size_t>(alloc_.n_sg), 0);
    for (int k = 0; k < alloc_.n_sg; ++k) {
        const auto& sg = alloc_.sgs[static_cast<size_t>(k)];
        st_.u_sg[static_cast<size_t>(2 * k + 0)] = sg.u0[0];
        st_.u_sg[static_cast<size_t>(2 * k + 1)] = sg.u0[1];
        // Critical legacy contract: sg_base_ref holds terminal PF active dispatch, not governor air-gap reference
        st_.sg_base_ref[static_cast<size_t>(k)] = sg.p0_sys_pu;
        st_.sg_online[static_cast<size_t>(k)] = sg.spec.initial_online;
    }

    st_.ref_follower.assign(static_cast<size_t>(alloc_.n_ibr), 0);
    st_.gfm_aw_gain = cfg_.method.gfm_aw_gain;
    st_.gfm_aw_active = (cfg_.method.gfm_aw_gain > 0.0);

    st_.br_open.resize(static_cast<size_t>(net_.num_branches()), 0);
    for (int b = 0; b < net_.num_branches(); ++b) {
        if (net_.branches[static_cast<size_t>(b)].status == 0) {
            st_.br_open[static_cast<size_t>(b)] = 1;
            ++st_.n_branch_open;
        }
    }
    st_.ld_scale.assign(static_cast<size_t>(alloc_.n_bus), 1.0);
    net_.build_dynamic_ybus(v0_complex_, st_.Ynet);
    st_.Ytopo = st_.Ynet;
    st_.Ycur = st_.Ytopo;

    st_.freq_obs.init(alloc_.n_bus, alloc_.n_sg, alloc_.n_ibr, net_.f_base_hz);
    st_.prot_state.init(alloc_.n_sg, net_.num_branches());

    const bool coordinated_possible = (cfg_.method.gfm_family == GfmFamily::Coordinated);
    jws_.initialize(alloc_, st_.Ynet, cfg_.solver, coordinated_possible);
    integrator_.initialize(alloc_, cfg_.solver, has_kundur6_);
    scr_screener_.reset(alloc_.n_ibr);

    // Warm-point verification
    auto& sc = jws_.main_scratch();
    sc.ff_bad = 0;
    jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
    jws_.eval_g(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), sc.g1.data());
    double gmax = 0.0, fmax = 0.0;
    for (double v : sc.g1) {
        if (!std::isfinite(v)) return fail("Non-finite initial KCL residual.");
        gmax = std::max(gmax, std::fabs(v));
    }
    for (double v : st_.f0) {
        if (!std::isfinite(v)) return fail("Non-finite initial RHS residual.");
        fmax = std::max(fmax, std::fabs(v));
    }
    const double kcl_limit = has_kundur6_ ? 1e-9 : 1e-6;
    if (sc.ff_bad || gmax > kcl_limit) {
        return fail("Warm-point KCL mismatch too large: " + std::to_string(gmax));
    }
    if (has_kundur6_ && fmax > 1e-9) {
        return fail("Kundur6 initial equilibrium RHS mismatch: " + std::to_string(fmax));
    }

    std::string telem_err;
    if (!telemetry_.open_outputs(out_dir, cfg_, net_, alloc_, has_kundur6_, telem_err)) {
        return fail(telem_err);
    }

    // Seed initial frequency/quality measurement at t = 0
    scr_screener_.update_if_needed(st_.ycur_epoch, st_.Ycur, alloc_, v0_mag_,
                                   st_.sg_online, st_.ibr_online, st_.ibr_mode,
                                   cfg_.method.scr_screening.scr_star, 0.10);
    telemetry_.record_row(0, net_, alloc_, st_, cfg_, has_kundur6_);

    if (method_) {
        method_->on_init(snapshot_view());
    }

    initialized_ = true;
    return true;
}

void SimulationSession::stamp_quality_on_mode_event(ModeEventRecord& rec) const {
    if (cfg_.method.qstop.mode == "off") return;
    rec.q_t = st_.freq_obs.q_meas_t;
    rec.q_f = st_.freq_obs.q_f_sys;
    rec.q_rocof = st_.freq_obs.q_rocof;
    rec.q_vmin = st_.freq_obs.q_vmin;
    rec.q_valid = 1;
    rec.q_fail = st_.freq_obs.q_fail;
}

void SimulationSession::update_coordinated_ref_constraints() {
    st_.ref_constraint_on = false;
    std::fill(st_.ref_follower.begin(), st_.ref_follower.end(), 0);
    if (cfg_.method.gfm_family == GfmFamily::Independent || st_.ibr_ref_owner < 0) return;

    int sg_left = 0, gfm_online = 0;
    for (int on : st_.sg_online) sg_left += (on != 0) ? 1 : 0;
    for (int q = 0; q < alloc_.n_ibr; ++q) {
        if (st_.ibr_online[static_cast<size_t>(q)] && st_.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM) {
            ++gfm_online;
        }
    }
    if (sg_left == 0 && gfm_online >= 2) {
        st_.ref_constraint_on = true;
        st_.ref_constraint_used = true;
        for (int q = 0; q < alloc_.n_ibr; ++q) {
            if (st_.ibr_online[static_cast<size_t>(q)] &&
                st_.ibr_mode[static_cast<size_t>(q)] == IbrMode::GFM &&
                q != st_.ibr_ref_owner) {
                st_.ref_follower[static_cast<size_t>(q)] = 1;
            }
        }
    }
}

Status SimulationSession::try_switch_ibr_mode(int ibr_idx,
                                              IbrMode target_mode,
                                              double tol,
                                              const std::string& evidence,
                                              bool check_kcl,
                                              ModeEventRecord* rec_out) {
    if (ibr_idx < 0 || ibr_idx >= alloc_.n_ibr) return ERR_INPUT;
    if (target_mode != IbrMode::GFL && target_mode != IbrMode::GFM) return ERR_INPUT;

    const size_t qi = static_cast<size_t>(ibr_idx);
    if (!st_.ibr_online[qi] || st_.ibr_mode[qi] == target_mode) return ERR_INPUT;

    ModeEventRecord rec;
    rec.t_s = st_.t_s;
    rec.device_index = ibr_idx;
    rec.from_mode = st_.ibr_mode[qi];
    rec.to_mode = target_mode;
    rec.policy = cfg_.method.name;
    rec.evidence = evidence;
    rec.ref_owner = st_.ibr_ref_owner;
    rec.tol = tol;
    if (qi < st_.freq_obs.sev_records.size()) {
        const auto& sr = st_.freq_obs.sev_records[qi];
        rec.S_i = sr.S;
        rec.Jv = sr.Jv;
        rec.Jf = sr.Jf;
        rec.Jrocof = sr.Jrocof;
        rec.Jrocov = sr.Jrocov;
        rec.f_local = sr.f_local;
        rec.f_coi = st_.freq_obs.f_coi_hz;
    }
    stamp_quality_on_mode_event(rec);

    const auto& ibr = alloc_.ibrs[qi];
    const int bo = ibr.state_offset;
    const int bb = ibr.bus_idx;
    const TerminalPhasor v{st_.ys[static_cast<size_t>(2 * bb)], st_.ys[static_cast<size_t>(2 * bb + 1)]};

    double xr[dev::kIbrDualNx];
    dev::IbrTransferInfo ti;
    const Status rc = ibr.device->transfer_mode(&st_.xs[static_cast<size_t>(bo)], v,
                                                &st_.u_live[static_cast<size_t>(3 * ibr_idx)],
                                                st_.ibr_mode[qi], 1, target_mode, tol, xr, &ti);
    rec.jump = ti.jump;
    rec.P_left = ti.P_left;
    rec.Q_left = ti.Q_left;
    rec.P_right = ti.P_right;
    rec.Q_right = ti.Q_right;
    rec.Vdc_left = ti.Vdc_left;
    rec.Vdc_right = ti.Vdc_right;
    rec.Idc_left = ti.Idc_left;
    rec.Idc_right = ti.Idc_right;

    if (rc != OK) {
        rec.committed = 0;
        rec.reason = (rc == ERR_CONTINUITY) ? "continuity_breach" : "transfer_input_error";
        st_.mode_events.push_back(rec);
        if (rec_out) *rec_out = rec;
        return rc;
    }

    StateTransaction txn(st_);
    for (int j = 0; j < dev::kIbrDualNx; ++j) st_.xs[static_cast<size_t>(bo + j)] = xr[j];
    st_.ibr_mode[qi] = target_mode;
    if (target_mode == IbrMode::GFM) {
        if (st_.ibr_ref_owner < 0) st_.ibr_ref_owner = ibr_idx;
    } else if (st_.ibr_ref_owner == ibr_idx) {
        st_.ibr_ref_owner = -1;
        for (int q2 = 0; q2 < alloc_.n_ibr; ++q2) {
            if (q2 != ibr_idx && st_.ibr_online[static_cast<size_t>(q2)] &&
                st_.ibr_mode[static_cast<size_t>(q2)] == IbrMode::GFM) {
                st_.ibr_ref_owner = q2;
                break;
            }
        }
    }

    if (check_kcl) {
        double gmax = -1.0;
        const double kcl_tol = has_kundur6_ ? 1e-9 : 1e-8;
        if (!jws_.kcl_resolve(alloc_, st_, st_.ys, kcl_tol, &gmax)) {
            txn.rollback();
            rec.committed = 0;
            rec.kcl_max_g = gmax;
            rec.reason = "kcl_resolve_failed";
            st_.mode_events.push_back(rec);
            if (rec_out) *rec_out = rec;
            return ERR_CONVERGENCE;
        }
        rec.kcl_max_g = gmax;
    }

    // Recompute f0 & verify RHS finite
    auto& sc = jws_.main_scratch();
    sc.ff_bad = 0;
    jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
    if (sc.ff_bad) {
        txn.rollback();
        rec.committed = 0;
        rec.reason = "rhs_domain_failed";
        st_.mode_events.push_back(rec);
        if (rec_out) *rec_out = rec;
        return ERR_DOMAIN;
    }

    txn.commit();
    st_.f0_dirty = false;
    st_.bdf2_has_prev = false;
    st_.freq_obs.reset_sync_meters();
    st_.freq_obs.mark_discontinuity(ibr_idx);
    rec.committed = 1;
    rec.ref_owner = st_.ibr_ref_owner;
    st_.mode_events.push_back(rec);
    if (rec_out) *rec_out = rec;
    return OK;
}

Status SimulationSession::try_close_sg_breaker(int sg_idx,
                                               double p_ref_frac,
                                               const std::string& reason) {
    if (sg_idx < 0 || sg_idx >= alloc_.n_sg) return ERR_INPUT;
    const size_t ki = static_cast<size_t>(sg_idx);
    if (st_.sg_online[ki] != 0) return OK;

    StateTransaction txn(st_);
    st_.sg_online[ki] = 1;

    double gmax = 0.0;
    const double kcl_tol = has_kundur6_ ? 1e-9 : 1e-8;
    if (!jws_.kcl_resolve(alloc_, st_, st_.ys, kcl_tol, &gmax)) {
        txn.rollback();
        return ERR_CONVERGENCE;
    }

    const auto& sg = alloc_.sgs[ki];
    if (sg.spec.model == SgModelType::Kundur6 && p_ref_frac < 1.0) {
        const auto* k6 = static_cast<const dev::SgKundur6Device*>(sg.device.get());
        double gain = 0.0, offset = 0.0;
        const int bb = sg.bus_idx;
        const double vr = st_.ys[static_cast<size_t>(2 * bb)];
        const double vi = st_.ys[static_cast<size_t>(2 * bb + 1)];
        if (!k6->reference_affine(&st_.xs[static_cast<size_t>(sg.state_offset)],
                                  vr, vi, st_.sg_external_trim[ki], gain, offset)) {
            txn.rollback();
            return ERR_DOMAIN;
        }
        const double ref = gain * p_ref_frac * st_.sg_base_ref[ki] + offset;
        if (!std::isfinite(ref) || ref < 0.0 || ref > k6->pmax_sys()) {
            txn.rollback();
            return ERR_DOMAIN;
        }
        st_.u_sg[2 * ki] = ref;
    }

    auto& sc = jws_.main_scratch();
    sc.ff_bad = 0;
    jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
    jws_.eval_g(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), sc.g1.data());
    if (sc.ff_bad) {
        txn.rollback();
        return ERR_DOMAIN;
    }
    for (double v : st_.f0) {
        if (!std::isfinite(v)) { txn.rollback(); return ERR_DOMAIN; }
    }
    for (double v : sc.g1) {
        if (!std::isfinite(v) || std::fabs(v) > kcl_tol) { txn.rollback(); return ERR_CONVERGENCE; }
    }

    txn.commit();
    st_.f0_dirty = false;
    st_.bdf2_has_prev = false;
    st_.freq_obs.reset_sync_meters();
    st_.freq_obs.mark_discontinuity(-1);
    st_.runtime_events.push_back({st_.t_s, "sg_close", static_cast<double>(sg_idx), p_ref_frac, reason});
    return OK;
}

Status SimulationSession::reopen_sg_breaker(int sg_idx, const std::string& reason) {
    if (sg_idx < 0 || sg_idx >= alloc_.n_sg) return ERR_INPUT;
    const size_t ki = static_cast<size_t>(sg_idx);
    if (st_.sg_online[ki] == 0) return OK;

    StateTransaction txn(st_);
    st_.sg_online[ki] = 0;

    double gmax = 0.0;
    const double kcl_tol = has_kundur6_ ? 1e-9 : 1e-8;
    if (!jws_.kcl_resolve(alloc_, st_, st_.ys, kcl_tol, &gmax)) {
        txn.rollback();
        return ERR_CONVERGENCE;
    }

    auto& sc = jws_.main_scratch();
    sc.ff_bad = 0;
    jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
    if (sc.ff_bad) {
        txn.rollback();
        return ERR_DOMAIN;
    }

    txn.commit();
    st_.f0_dirty = false;
    st_.bdf2_has_prev = false;
    st_.freq_obs.reset_sync_meters();
    st_.freq_obs.mark_discontinuity(-1);
    st_.runtime_events.push_back({st_.t_s, "sg_reopen", static_cast<double>(sg_idx), 0.0, reason});
    return OK;
}

Status SimulationSession::apply_event(const ScheduledEvent& ev, std::string* reason_out) {
    return apply_event_batch({ev}, reason_out);
}

Status SimulationSession::apply_event_batch(const std::vector<ScheduledEvent>& batch, std::string* reason_out) {
    if (batch.empty()) return OK;

    StateTransaction txn(st_);
    bool need_settle = false;
    bool ytopo_dirty = false;
    bool ycur_dirty = false;
    std::vector<char> on_event_called(batch.size(), 0);

    for (size_t idx = 0; idx < batch.size(); ++idx) {
        const auto& ev = batch[idx];
        auto resolve_sg_idx = [&]() -> int {
            if (ev.device_index >= 0 && ev.device_index < alloc_.n_sg) return ev.device_index;
            if (!ev.device_id.empty()) {
                for (int k = 0; k < alloc_.n_sg; ++k) {
                    if (alloc_.sgs[static_cast<size_t>(k)].spec.id == ev.device_id) return k;
                }
            }
            if (ev.bus_ext > 0) {
                for (int k = 0; k < alloc_.n_sg; ++k) {
                    if (alloc_.sgs[static_cast<size_t>(k)].spec.bus_ext == ev.bus_ext) return k;
                }
            }
            return (alloc_.n_sg > 0) ? 0 : -1;
        };

        switch (ev.kind) {
            case EventKind::SgTrip: {
                const int sd = resolve_sg_idx();
                if (sd >= 0) {
                    st_.sg_online[static_cast<size_t>(sd)] = 0;
                    double pm_tot = 0.0;
                    for (int k = 0; k < alloc_.n_sg; ++k) pm_tot += st_.sg_base_ref[static_cast<size_t>(k)];
                    const double lost = st_.sg_base_ref[static_cast<size_t>(sd)];
                    const double w = (pm_tot > 0.0) ? (lost / pm_tot) : 0.0;
                    for (int q = 0; q < alloc_.n_ibr; ++q) {
                        const auto& ibr = alloc_.ibrs[static_cast<size_t>(q)];
                        if (!ibr.has_u_post_trip) continue;
                        for (int m = 0; m < 3; ++m) {
                            if (ibr.post_trip_inc) {
                                st_.u_live[static_cast<size_t>(3 * q + m)] += (ibr.u_post_trip[m] - ibr.u0[m]) * w;
                            } else {
                                st_.u_live[static_cast<size_t>(3 * q + m)] = ibr.u_post_trip[m];
                            }
                        }
                    }
                    if (method_) {
                        // Trip transaction runs before post-trip KCL settle so mode transfers see pre-trip port values
                        method_->on_event(ev, snapshot_view());
                        on_event_called[idx] = 1;
                    }
                    need_settle = true;
                }
                break;
            }
            case EventKind::BusFault: {
                const int fb = net_.find_bus_index(ev.bus_ext);
                if (fb >= 0) {
                    const std::complex<double> zf(ev.r_pu, ev.x_pu);
                    st_.fault_bus_idx = fb;
                    st_.fault_zf = zf;
                    st_.fault_zf_valid = true;
                    st_.prot_state.flt_iso_done = false;
                    ycur_dirty = true;
                    need_settle = true;
                }
                break;
            }
            case EventKind::FaultClear: {
                st_.fault_zf_valid = false;
                st_.fault_bus_idx = -1;
                ycur_dirty = true;
                need_settle = true;
                break;
            }
            case EventKind::IbrTrip: {
                int iq = ev.device_index;
                if (iq < 0 || iq >= alloc_.n_ibr) {
                    for (int q = 0; q < alloc_.n_ibr; ++q) {
                        if (alloc_.ibrs[static_cast<size_t>(q)].spec.id == ev.device_id ||
                            (ev.bus_ext > 0 && alloc_.ibrs[static_cast<size_t>(q)].spec.bus_ext == ev.bus_ext)) {
                            iq = q;
                            break;
                        }
                    }
                }
                if (iq >= 0 && iq < alloc_.n_ibr) {
                    st_.ibr_online[static_cast<size_t>(iq)] = 0;
                    st_.ibr_mode[static_cast<size_t>(iq)] = IbrMode::Tripped;
                    if (st_.ibr_ref_owner == iq) {
                        st_.ibr_ref_owner = -1;
                        for (int q2 = 0; q2 < alloc_.n_ibr; ++q2) {
                            if (q2 != iq && st_.ibr_online[static_cast<size_t>(q2)] &&
                                st_.ibr_mode[static_cast<size_t>(q2)] == IbrMode::GFM) {
                                st_.ibr_ref_owner = q2;
                                break;
                            }
                        }
                    }
                    need_settle = true;
                }
                break;
            }
            case EventKind::SgClose: {
                const int sd = resolve_sg_idx();
                if (sd >= 0 && alloc_.sgs[static_cast<size_t>(sd)].spec.model == SgModelType::Classical) {
                    st_.sg_online[static_cast<size_t>(sd)] = 1;
                    need_settle = true;
                }
                // Note: Kundur6 closes are gated by guard / method via on_event -> pending flag
                break;
            }
            case EventKind::BranchOpen:
            case EventKind::BranchClose: {
                int bidx = ev.branch_index >= 1 ? (ev.branch_index - 1) : -1;
                if (bidx < 0 && ev.from_ext > 0 && ev.to_ext > 0) {
                    for (int k = 0; k < net_.num_branches(); ++k) {
                        const auto& br = net_.branches[static_cast<size_t>(k)];
                        if ((br.from_ext == ev.from_ext && br.to_ext == ev.to_ext) ||
                            (br.from_ext == ev.to_ext && br.to_ext == ev.from_ext)) {
                            bidx = k;
                            break;
                        }
                    }
                }
                if (bidx >= 0 && bidx < net_.num_branches()) {
                    const char want_open = (ev.kind == EventKind::BranchOpen) ? 1 : 0;
                    if (st_.br_open[static_cast<size_t>(bidx)] != want_open) {
                        st_.br_open[static_cast<size_t>(bidx)] = want_open;
                        st_.n_branch_open += want_open ? 1 : -1;
                        ytopo_dirty = true;
                        ycur_dirty = true;
                        need_settle = true;
                    }
                }
                break;
            }
            case EventKind::LoadScale: {
                const int lb = net_.find_bus_index(ev.bus_ext);
                if (lb >= 0 && ev.load_scale > 0.0) {
                    st_.ld_scale[static_cast<size_t>(lb)] *= ev.load_scale;
                    ytopo_dirty = true;
                    ycur_dirty = true;
                    need_settle = true;
                }
                break;
            }
            case EventKind::BusLoadRestore: {
                bool changed = false;
                for (int b = 0; b < alloc_.n_bus; ++b) {
                    if (std::fabs(st_.ld_scale[static_cast<size_t>(b)] - 1.0) > 1e-12) {
                        st_.ld_scale[static_cast<size_t>(b)] = 1.0;
                        changed = true;
                    }
                }
                if (changed) {
                    ytopo_dirty = true;
                    ycur_dirty = true;
                    need_settle = true;
                }
                break;
            }
        }
    }

    if (ytopo_dirty) {
        net_.build_dynamic_ybus(v0_complex_, st_.Ytopo, &st_.br_open, &st_.ld_scale);
    }
    if (ycur_dirty) {
        st_.Ycur = st_.Ytopo;
        if (st_.fault_zf_valid && st_.fault_bus_idx >= 0) {
            st_.Ycur[static_cast<size_t>(st_.fault_bus_idx) * alloc_.n_bus +
                     static_cast<size_t>(st_.fault_bus_idx)] += 1.0 / st_.fault_zf;
        }
        ++st_.ycur_epoch;
    }

    if (need_settle) {
        if (has_kundur6_) {
            double gmax = 0.0;
            if (!jws_.kcl_resolve(alloc_, st_, st_.ys, 1e-9, &gmax)) {
                txn.rollback();
                if (reason_out) *reason_out = "event right-KCL solve failed";
                return ERR_CONVERGENCE;
            }
            auto& sc = jws_.main_scratch();
            sc.ff_bad = 0;
            jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
            if (sc.ff_bad) {
                txn.rollback();
                if (reason_out) *reason_out = "event RHS domain failed";
                return ERR_DOMAIN;
            }
            st_.freq_obs.reset_sync_meters();
        } else {
            st_.f0_dirty = true;
        }
        st_.bdf2_has_prev = false;
        st_.freq_obs.mark_discontinuity(-1);
        jws_.invalidate_pattern();
    }

    st_.freq_obs.sev_rate_dirty = 1;
    txn.commit();
    st_.n_events_applied += static_cast<long long>(batch.size());
    if (need_settle) {
        refresh_scr();
    }

    if (method_) {
        for (size_t idx = 0; idx < batch.size(); ++idx) {
            if (!on_event_called[idx]) {
                method_->on_event(batch[idx], snapshot_view());
            }
        }
    }
    return OK;
}

void SimulationSession::refresh_scr() {
    scr_screener_.update_if_needed(st_.ycur_epoch, st_.Ycur, alloc_, v0_mag_,
                                   st_.sg_online, st_.ibr_online, st_.ibr_mode,
                                   cfg_.method.scr_screening.scr_star, 0.10);
}

void SimulationSession::refresh_quality_and_severity() {
    refresh_scr();
    int gra_now = 0;
    for (int on : st_.sg_online) {
        if (on) { gra_now = 1; break; }
    }
    const bool release_enabled = cfg_.method.release.enabled && (cfg_.method.name == "adaptive_restoration");
    st_.freq_obs.update_quality_and_severity(
        st_.t_s, cfg_.method.qstop, cfg_.method, release_enabled,
        alloc_, st_.xs, st_.ys, v0_mag_, st_.sg_online, st_.ibr_online, st_.ibr_mode,
        scr_screener_.j_scr_values(),
        scr_screener_.all_gfl_sufficient(cfg_.method.scr_screening.scr_star, st_.ibr_online, st_.ibr_mode),
        gra_now);
}

void SimulationSession::schedule_runtime_event(const ScheduledEvent& ev) {
    auto it = sorted_events_.begin() + static_cast<std::ptrdiff_t>(st_.next_event_idx);
    while (it != sorted_events_.end() && it->t_s <= ev.t_s) {
        ++it;
    }
    sorted_events_.insert(it, ev);
}

Status SimulationSession::set_ibr_ref(int ibr_idx, double p_ref_pu, double q_ref_pu, double /*dw_ref_pu*/) {
    if (ibr_idx < 0 || ibr_idx >= alloc_.n_ibr) return ERR_INPUT;
    if (!std::isfinite(p_ref_pu) || !std::isfinite(q_ref_pu)) return ERR_INPUT;
    const size_t base = static_cast<size_t>(3 * ibr_idx);
    if (st_.u_live[base] != p_ref_pu || st_.u_live[base + 1] != q_ref_pu) {
        st_.u_live[base] = p_ref_pu;
        st_.u_live[base + 1] = q_ref_pu;
        st_.f0_dirty = true;
    }
    return OK;
}

Status SimulationSession::set_sg_ref_and_trim(int sg_idx, double p_ref_sys_pu, double external_trim_sys_pu) {
    if (sg_idx < 0 || sg_idx >= alloc_.n_sg) return ERR_INPUT;
    if (!std::isfinite(p_ref_sys_pu) || !std::isfinite(external_trim_sys_pu)) return ERR_INPUT;
    const size_t ki = static_cast<size_t>(sg_idx);
    if (st_.u_sg[2 * ki] != p_ref_sys_pu || st_.sg_external_trim[ki] != external_trim_sys_pu) {
        st_.u_sg[2 * ki] = p_ref_sys_pu;
        st_.sg_external_trim[ki] = external_trim_sys_pu;
        st_.f0_dirty = true;
    }
    return OK;
}

void SimulationSession::set_gfm_aw_active(bool active) {
    if (st_.gfm_aw_active != active) {
        st_.gfm_aw_active = active;
        st_.f0_dirty = true;
    }
}

void SimulationSession::set_ref_constraints(bool enable_coordinated) {
    if (!enable_coordinated) {
        st_.ref_constraint_on = false;
        std::fill(st_.ref_follower.begin(), st_.ref_follower.end(), 0);
    } else {
        update_coordinated_ref_constraints();
    }
}

bool SimulationSession::execute_action_queue(const ControlActionQueue& actions) {
    for (const auto& mt : actions.mode_transfers) {
        const Status rc = try_switch_ibr_mode(mt.ibr_index, mt.target_mode, mt.tol, mt.evidence, true);
        (void)rc; // Refused transfers are recorded in mode_events and leave device untouched
    }
    for (const auto& sc : actions.sg_closes) {
        try_close_sg_breaker(sc.sg_index, sc.p_ref_sys_pu, sc.reason);
    }
    for (const auto& ir : actions.ibr_refs) {
        set_ibr_ref(ir.ibr_index, ir.p_ref_pu, ir.q_ref_pu, ir.dw_ref_pu);
    }
    for (const auto& st_upd : actions.sg_trims) {
        set_sg_ref_and_trim(st_upd.sg_index, st_upd.p_ref_sys_pu, st_upd.external_trim_sys_pu);
    }
    return true;
}

Status SimulationSession::step(double dt_override_s) {
    if (!initialized_) return ERR_INPUT;
    if (halted_) return ERR_CONVERGENCE;

    const double t_boundary = st_.t_s;
    if (has_kundur6_) {
        st_.freq_obs.update_sync_meters(t_boundary, alloc_, st_.ys);
    }

    // 1. Apply any scheduled events due at t_boundary as one atomic batch
    {
        std::vector<ScheduledEvent> due;
        while (st_.next_event_idx < sorted_events_.size() &&
               sorted_events_[st_.next_event_idx].t_s <= t_boundary + 1e-15) {
            due.push_back(sorted_events_[st_.next_event_idx]);
            ++st_.next_event_idx;
        }
        if (!due.empty()) {
            std::string reason;
            const Status ev_rc = apply_event_batch(due, &reason);
            if (ev_rc != OK) {
                halted_ = true;
                converged_ = false;
                last_error_ = reason;
                return ev_rc;
            }
        }
    }

    // 2. Update SCR screener & system quality / causal per-IBR severity observer
    if (!method_ || !method_->manages_quality_refresh()) {
        refresh_quality_and_severity();
    }

    // 3. Call pluggable IMethod on_step_decision & commit actions atomically
    if (method_) {
        ControlActionQueue actions;
        method_->on_step_decision(snapshot_view(), actions);
        execute_action_queue(actions);
    }

    // 4. Refresh f0 if references changed; update coordinated reference constraints
    if (st_.f0_dirty) {
        st_.f0_dirty = false;
        auto& sc = jws_.main_scratch();
        sc.ff_bad = 0;
        jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
    }
    update_coordinated_ref_constraints();

    // 5. Determine step size (bounding to next event for AdaptiveTrapezoidal)
    double max_dt = (dt_override_s > 0.0) ? dt_override_s : cfg_.solver.dt_s;
    if (cfg_.solver.integrator == TsIntegrator::AdaptiveTrapezoidal) {
        double dt_cap = cfg_.solver.adaptive_dt_max_s;
        if (st_.next_event_idx < sorted_events_.size()) {
            const double dt_ev = sorted_events_[st_.next_event_idx].t_s - t_boundary;
            if (dt_ev > 1e-12 && dt_ev < dt_cap) dt_cap = dt_ev;
        }
        max_dt = (dt_override_s > 0.0) ? std::min(dt_override_s, dt_cap) : dt_cap;
    }

    // 6. Integrate one step via selected TS integrator
    const StepSolveResult solve_res = integrator_.advance_step(alloc_, cfg_.solver, jws_, st_, max_dt);
    ++st_.steps_attempted;
    st_.jacobian_evaluations += solve_res.jac_evals;
    st_.newton_iters_total += solve_res.newton_iters;

    if (!solve_res.converged) {
        ++st_.steps_failed;
        converged_ = false;
        if (cfg_.solver.stop_on_failure) {
            halted_ = true;
            st_.failure.occurred = true;
            st_.failure.first_failed_t_s = t_boundary + solve_res.dt_used_s;
            st_.failure.last_accepted_t_s = t_boundary;
            st_.failure.requested_t_end_s = cfg_.solver.t_end_s;
            st_.failure.steps_attempted = st_.steps_attempted;
            st_.failure.steps_accepted = st_.steps_accepted;
            st_.failure.steps_failed = st_.steps_failed;
            last_error_ = "DAE step failed to converge at t=" + std::to_string(st_.failure.first_failed_t_s);
            return ERR_CONVERGENCE;
        }
        return ERR_CONVERGENCE;
    }

    ++st_.steps_accepted;
    ++st_.step_count;
    if (cfg_.solver.integrator != TsIntegrator::AdaptiveTrapezoidal && dt_override_s <= 0.0) {
        st_.t_s = static_cast<double>(st_.step_count) * cfg_.solver.dt_s;
    } else {
        st_.t_s = t_boundary + solve_res.dt_used_s;
    }

    // 7. Protection relays on accepted post-step state
    obs::ProtectionStepActions p_acts;
    obs::evaluate_protection_relays(
        st_.t_s, cfg_.protection, net_, alloc_, st_.xs, st_.ys,
        st_.sg_online, st_.ibr_online, st_.fault_zf_valid, st_.fault_bus_idx,
        st_.br_open, st_.n_branch_open, st_.prot_state, p_acts);
    for (const auto& sg_tr : p_acts.sg_trips) {
        ScheduledEvent ev;
        ev.t_s = st_.t_s;
        ev.kind = EventKind::SgTrip;
        ev.device_index = sg_tr.sg_index;
        apply_event(ev);
    }
    if (p_acts.topology_changed) {
        net_.build_dynamic_ybus(v0_complex_, st_.Ytopo, &st_.br_open, &st_.ld_scale);
        st_.Ycur = st_.Ytopo;
        if (st_.fault_zf_valid && st_.fault_bus_idx >= 0) {
            st_.Ycur[static_cast<size_t>(st_.fault_bus_idx) * alloc_.n_bus +
                     static_cast<size_t>(st_.fault_bus_idx)] += 1.0 / st_.fault_zf;
        }
        ++st_.ycur_epoch;
        st_.bdf2_has_prev = false;
        st_.freq_obs.mark_discontinuity(-1);
        jws_.invalidate_pattern();
        if (has_kundur6_) {
            jws_.kcl_resolve(alloc_, st_, st_.ys, 1e-9);
            auto& sc = jws_.main_scratch();
            sc.ff_bad = 0;
            jws_.eval_f(sc, alloc_, st_, st_.xs.data(), st_.ys.data(), st_.ibr_frz, st_.f0.data());
        } else {
            st_.f0_dirty = true;
        }
    }

    // 8. Record accepted telemetry row on requested cadence
    const int ksave = std::max(1, cfg_.solver.save_every_k_steps);
    if ((st_.step_count % ksave) == 0) {
        telemetry_.record_row(st_.step_count, net_, alloc_, st_, cfg_, has_kundur6_);
    }

    return OK;
}

Status SimulationSession::run_to(double t_end_s) {
    if (!initialized_) return ERR_INPUT;
    while (!halted_ && st_.t_s < t_end_s - 1e-12) {
        double dt_arg = 0.0;
        if (cfg_.solver.integrator == TsIntegrator::AdaptiveTrapezoidal) {
            const double rem = t_end_s - st_.t_s;
            if (rem < cfg_.solver.adaptive_dt_max_s) dt_arg = rem;
        } else {
            const double rem = t_end_s - st_.t_s;
            if (rem < cfg_.solver.dt_s - 1e-12) dt_arg = rem;
        }
        const Status rc = step(dt_arg);
        if (rc != OK && cfg_.solver.stop_on_failure) return rc;
    }
    // Apply any terminal event sitting exactly at t_end_s (legacy Kundur6 terminal boundary contract)
    {
        std::vector<ScheduledEvent> term_due;
        while (!halted_ && st_.next_event_idx < sorted_events_.size() &&
               sorted_events_[st_.next_event_idx].t_s <= t_end_s + 1e-12) {
            term_due.push_back(sorted_events_[st_.next_event_idx]);
            ++st_.next_event_idx;
        }
        if (!term_due.empty()) {
            apply_event_batch(term_due);
        }
    }
    if (method_) {
        method_->on_finish(snapshot_view());
    }
    return halted_ ? ERR_CONVERGENCE : OK;
}

bool SimulationSession::finalize(std::string* err_out) {
    if (finalized_) return true;
    std::string err;
    if (!telemetry_.finalize_outputs(cfg_, alloc_, st_, converged_, err)) {
        if (err_out) *err_out = err;
        return false;
    }
    finalized_ = true;
    return true;
}

SystemSnapshotView SimulationSession::snapshot_view() const {
    SystemSnapshotView view;
    view.t_s = st_.t_s;
    view.dt_s = (cfg_.solver.integrator == TsIntegrator::AdaptiveTrapezoidal) ? st_.adaptive_dt_s : cfg_.solver.dt_s;
    view.gra = 0;
    for (int on : st_.sg_online) {
        if (on) { view.gra = 1; break; }
    }
    view.ref_owner_ibr = st_.ibr_ref_owner;
    view.f_sys_hz = st_.freq_obs.q_f_sys;
    view.rocof_hz_s = st_.freq_obs.q_rocof;
    view.v_min_pu = st_.freq_obs.q_vmin;
    view.qstop_fail_mask = st_.freq_obs.q_fail;
    view.qstop_passing = (st_.freq_obs.q_fail == 0);

    view.bus_v_mag.resize(static_cast<size_t>(alloc_.n_bus));
    view.bus_v_ang_rad.resize(static_cast<size_t>(alloc_.n_bus));
    double vmax = 0.0;
    for (int b = 0; b < alloc_.n_bus; ++b) {
        const double vr = st_.ys[static_cast<size_t>(2 * b)];
        const double vi = st_.ys[static_cast<size_t>(2 * b + 1)];
        const double vm = std::hypot(vr, vi);
        view.bus_v_mag[static_cast<size_t>(b)] = vm;
        view.bus_v_ang_rad[static_cast<size_t>(b)] = std::atan2(vi, vr);
        if (vm > vmax) vmax = vm;
    }
    view.v_max_pu = vmax;

    view.sgs.resize(static_cast<size_t>(alloc_.n_sg));
    for (int k = 0; k < alloc_.n_sg; ++k) {
        const auto& sg = alloc_.sgs[static_cast<size_t>(k)];
        auto& dst = view.sgs[static_cast<size_t>(k)];
        dst.index = k;
        dst.id = sg.spec.id;
        dst.bus_ext = sg.spec.bus_ext;
        dst.bus_idx = sg.bus_idx;
        dst.online = st_.sg_online[static_cast<size_t>(k)];
        dst.delta_rad = st_.xs[static_cast<size_t>(sg.state_offset)];
        dst.omega_pu = st_.xs[static_cast<size_t>(sg.state_offset + 1)];
        dst.p_ref_pu = st_.u_sg[static_cast<size_t>(2 * k)];
        dst.external_trim_pu = st_.sg_external_trim[static_cast<size_t>(k)];

        const TerminalPhasor v{st_.ys[static_cast<size_t>(2 * sg.bus_idx)],
                               st_.ys[static_cast<size_t>(2 * sg.bus_idx + 1)]};
        double u3[3] = {dst.p_ref_pu, st_.u_sg[static_cast<size_t>(2 * k + 1)], dst.external_trim_pu};
        if (alloc_.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            u3[1] = st_.xs[static_cast<size_t>(sg.exc_state_offset + 1)];
        }
        DeviceRuntimeView rt{dst.online, IbrMode::GFL, u3, 3, {}, 0.0};
        CurrentPhasor ic{};
        sg.device->eval_network_current(&st_.xs[static_cast<size_t>(sg.state_offset)], v, rt, ic);
        const auto S = std::complex<double>(v.vr, v.vi) * std::conj(std::complex<double>(ic.ir, ic.ii));
        dst.p_sys_pu = S.real();
        dst.q_sys_pu = S.imag();
    }

    const auto& scrs = scr_screener_.scr_values();
    view.ibrs.resize(static_cast<size_t>(alloc_.n_ibr));
    for (int q = 0; q < alloc_.n_ibr; ++q) {
        const auto& ibr = alloc_.ibrs[static_cast<size_t>(q)];
        auto& dst = view.ibrs[static_cast<size_t>(q)];
        dst.index = q;
        dst.id = ibr.spec.id;
        dst.bus_ext = ibr.spec.bus_ext;
        dst.bus_idx = ibr.bus_idx;
        dst.mode = st_.ibr_mode[static_cast<size_t>(q)];
        dst.online = st_.ibr_online[static_cast<size_t>(q)];
        dst.rating_mva = ibr.resolved_rating_mva;
        dst.kappa = ibr.resolved_params.kappa;
        dst.v_mag_pu = view.bus_v_mag[static_cast<size_t>(ibr.bus_idx)];
        dst.p_ref_pu = st_.u_live[static_cast<size_t>(3 * q + 0)];
        dst.q_ref_pu = st_.u_live[static_cast<size_t>(3 * q + 1)];
        dst.scr_local = (static_cast<size_t>(q) < scrs.size()) ? scrs[static_cast<size_t>(q)] : 0.0;
        if (static_cast<size_t>(q) < st_.freq_obs.sev_records.size()) {
            dst.severity_index = st_.freq_obs.sev_records[static_cast<size_t>(q)].S;
            dst.f_local_hz = st_.freq_obs.sev_records[static_cast<size_t>(q)].f_local;
        }
        const TerminalPhasor v{st_.ys[static_cast<size_t>(2 * ibr.bus_idx)],
                               st_.ys[static_cast<size_t>(2 * ibr.bus_idx + 1)]};
        DeviceRuntimeView rt{dst.online, dst.mode, &st_.u_live[static_cast<size_t>(3 * q)], 3, {}, 0.0};
        CurrentPhasor ic{};
        ibr.device->eval_network_current(&st_.xs[static_cast<size_t>(ibr.state_offset)], v, rt, ic);
        const auto S = std::complex<double>(v.vr, v.vi) * std::conj(std::complex<double>(ic.ir, ic.ii));
        dst.p_sys_pu = S.real();
        dst.q_sys_pu = S.imag();
    }

    return view;
}

obs::SssaResult SimulationSession::evaluate_candidate_sssa(const std::vector<int>& gfm_set,
                                                           bool solve_equil,
                                                           bool continuation,
                                                           double zeta_min_target) {
    StateTransaction txn(st_);
    if (solve_equil) {
        for (auto& fr : st_.ibr_frz) fr = {};
    }
    for (int q = 0; q < alloc_.n_ibr; ++q) {
        if (!st_.ibr_online[static_cast<size_t>(q)]) continue;
        IbrMode want = IbrMode::GFL;
        for (int g : gfm_set) {
            if (g == q) { want = IbrMode::GFM; break; }
        }
        if (st_.ibr_mode[static_cast<size_t>(q)] != want) {
            const auto& ibr = alloc_.ibrs[static_cast<size_t>(q)];
            const int bo = ibr.state_offset;
            const int bb = ibr.bus_idx;
            const TerminalPhasor v{st_.ys[static_cast<size_t>(2 * bb)], st_.ys[static_cast<size_t>(2 * bb + 1)]};
            double xr[dev::kIbrDualNx];
            if (ibr.device->transfer_mode(&st_.xs[static_cast<size_t>(bo)], v,
                                          &st_.u_live[static_cast<size_t>(3 * q)],
                                          st_.ibr_mode[static_cast<size_t>(q)], 1, want, 1e-6, xr) == OK) {
                for (int j = 0; j < dev::kIbrDualNx; ++j) st_.xs[static_cast<size_t>(bo + j)] = xr[j];
            }
            st_.ibr_mode[static_cast<size_t>(q)] = want;
        }
    }

    EvalScratch local_sc;
    local_sc.resize(alloc_.nx_dyn, alloc_.n_bus);
    obs::ResidualFn eval_fg = [&](const std::vector<double>& x,
                                  const std::vector<double>& y,
                                  const std::vector<double>* u_ibr_override,
                                  std::vector<double>& f_out,
                                  std::vector<double>& g_out) -> bool {
        local_sc.ff_bad = 0;
        const std::vector<double> saved_u = st_.u_live;
        if (u_ibr_override) {
            st_.u_live = *u_ibr_override;
        }
        jws_.eval_f(local_sc, alloc_, st_, x.data(), y.data(), {}, f_out.data());
        jws_.eval_g(local_sc, alloc_, st_, x.data(), y.data(), g_out.data());
        if (u_ibr_override) {
            st_.u_live = saved_u;
        }
        return local_sc.ff_bad == 0;
    };

    const obs::SssaResult res = obs::evaluate_configuration_sssa(
        alloc_, st_.xs, st_.ys, st_.sg_online, st_.ibr_online, st_.ibr_mode,
        st_.u_live, eval_fg, solve_equil, continuation, zeta_min_target);
    txn.rollback();
    return res;
}

obs::StateMatrixExport SimulationSession::export_candidate_state_matrix(
    const std::vector<int>& gfm_set,
    bool solve_equil,
    bool continuation) {
    StateTransaction txn(st_);
    if (solve_equil) {
        for (auto& fr : st_.ibr_frz) fr = {};
    }
    for (int q = 0; q < alloc_.n_ibr; ++q) {
        if (!st_.ibr_online[static_cast<size_t>(q)]) continue;
        IbrMode want = IbrMode::GFL;
        for (int g : gfm_set) {
            if (g == q) { want = IbrMode::GFM; break; }
        }
        if (st_.ibr_mode[static_cast<size_t>(q)] != want) {
            const auto& ibr = alloc_.ibrs[static_cast<size_t>(q)];
            const int bo = ibr.state_offset;
            const int bb = ibr.bus_idx;
            const TerminalPhasor v{st_.ys[static_cast<size_t>(2 * bb)], st_.ys[static_cast<size_t>(2 * bb + 1)]};
            double xr[dev::kIbrDualNx];
            if (ibr.device->transfer_mode(&st_.xs[static_cast<size_t>(bo)], v,
                                          &st_.u_live[static_cast<size_t>(3 * q)],
                                          st_.ibr_mode[static_cast<size_t>(q)], 1, want, 1e-6, xr) == OK) {
                for (int j = 0; j < dev::kIbrDualNx; ++j) st_.xs[static_cast<size_t>(bo + j)] = xr[j];
            }
            st_.ibr_mode[static_cast<size_t>(q)] = want;
        }
    }

    EvalScratch local_sc;
    local_sc.resize(alloc_.nx_dyn, alloc_.n_bus);
    obs::ResidualFn eval_fg = [&](const std::vector<double>& x,
                                  const std::vector<double>& y,
                                  const std::vector<double>* u_ibr_override,
                                  std::vector<double>& f_out,
                                  std::vector<double>& g_out) -> bool {
        local_sc.ff_bad = 0;
        const std::vector<double> saved_u = st_.u_live;
        if (u_ibr_override) {
            st_.u_live = *u_ibr_override;
        }
        jws_.eval_f(local_sc, alloc_, st_, x.data(), y.data(), {}, f_out.data());
        jws_.eval_g(local_sc, alloc_, st_, x.data(), y.data(), g_out.data());
        if (u_ibr_override) {
            st_.u_live = saved_u;
        }
        return local_sc.ff_bad == 0;
    };

    const obs::StateMatrixExport res = obs::export_configuration_state_matrix(
        alloc_, st_.xs, st_.ys, st_.sg_online, st_.ibr_online, st_.ibr_mode,
        st_.u_live, eval_fg, solve_equil, continuation);
    txn.rollback();
    return res;
}

} // namespace gfl::engine
