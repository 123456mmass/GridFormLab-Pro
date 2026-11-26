#include "engine/study_loader.h"

#include "network/json_reader.h"

#include <algorithm>
#include <cctype>

namespace gfl::engine {

namespace {

std::string lower_copy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

void read_num(const net::JsonValue* obj, const char* key, double& dst) {
    if (!obj) return;
    const auto* v = obj->find(key);
    if (v) v->as_number(dst);
}

void read_int(const net::JsonValue* obj, const char* key, int& dst) {
    if (!obj) return;
    const auto* v = obj->find(key);
    if (v) v->as_int(dst);
}

void read_bool(const net::JsonValue* obj, const char* key, bool& dst) {
    if (!obj) return;
    const auto* v = obj->find(key);
    if (v) v->as_bool(dst);
}

void read_str(const net::JsonValue* obj, const char* key, std::string& dst) {
    if (!obj) return;
    const auto* v = obj->find(key);
    if (v) v->as_string(dst);
}

bool parse_event_kind(const std::string& s, EventKind& out) {
    const std::string k = lower_copy(s);
    if (k == "sg_trip" || k == "sgtrip" || k == "trip_sg") { out = EventKind::SgTrip; return true; }
    if (k == "bus_fault" || k == "busfault" || k == "fault") { out = EventKind::BusFault; return true; }
    if (k == "fault_clear" || k == "faultclear" || k == "clear") { out = EventKind::FaultClear; return true; }
    if (k == "ibr_trip" || k == "ibrtrip" || k == "trip_ibr") { out = EventKind::IbrTrip; return true; }
    if (k == "sg_close" || k == "sgclose" || k == "sg_close_arm" || k == "reclose_sg") {
        out = EventKind::SgClose;
        return true;
    }
    if (k == "branch_open" || k == "branchopen" || k == "line_open") { out = EventKind::BranchOpen; return true; }
    if (k == "branch_close" || k == "branchclose" || k == "line_close") { out = EventKind::BranchClose; return true; }
    if (k == "load_scale" || k == "loadscale") { out = EventKind::LoadScale; return true; }
    if (k == "bus_load_restore" || k == "busloadrestore" || k == "load_restore") {
        out = EventKind::BusLoadRestore;
        return true;
    }
    return false;
}

} // namespace

bool load_study_config_from_json_string(const std::string& json_text,
                                        StudyConfig& out,
                                        std::string& err_out) {
    net::JsonValue root;
    if (!net::parse_json(json_text, root, err_out)) return false;
    if (root.type != net::JsonValue::Object) {
        err_out = "Study JSON root must be an object.";
        return false;
    }

    out = StudyConfig{};
    read_int(&root, "schema_version", out.schema_version);
    read_str(&root, "study_id", out.study_id);
    read_str(&root, "case_dir", out.case_dir);

    if (const auto* pf = root.find("pf")) {
        std::string ms;
        read_str(pf, "method", ms);
        if (!ms.empty() && !gfl::parse_pf_method(lower_copy(ms), out.pf.method)) {
            err_out = "Unknown pf.method: " + ms;
            return false;
        }
        read_num(pf, "tol", out.pf.tol);
        read_int(pf, "max_iters", out.pf.max_iters);
        read_num(pf, "gs_accel", out.pf.gs_accel);
        read_bool(pf, "enforce_q_limits", out.pf.enforce_q_limits);
        read_bool(pf, "exact_jacobian", out.pf.exact_jacobian);
        read_int(pf, "max_backtrack", out.pf.max_backtrack);
        read_bool(pf, "lm_fallback", out.pf.lm_fallback);
        read_num(pf, "v_base_kv_default", out.pf.v_base_kv_default);
    }

    if (const auto* sv = root.find("solver")) {
        std::string ts;
        read_str(sv, "integrator", ts);
        if (!ts.empty() && !gfl::parse_ts_integrator(lower_copy(ts), out.solver.integrator)) {
            err_out = "Unknown solver.integrator: " + ts;
            return false;
        }
        read_num(sv, "t_end_s", out.solver.t_end_s);
        read_num(sv, "dt_s", out.solver.dt_s);
        read_num(sv, "newton_tol", out.solver.newton_tol);
        read_num(sv, "newton_rtol", out.solver.newton_rtol);
        read_int(sv, "newton_max_iters", out.solver.newton_max_iters);
        read_bool(sv, "jacobian_coloring", out.solver.jacobian_coloring);
        read_bool(sv, "jacobian_verify", out.solver.jacobian_verify);
        read_int(sv, "jacobian_verify_every", out.solver.jacobian_verify_every);
        read_bool(sv, "jacobian_reuse", out.solver.jacobian_reuse);
        read_int(sv, "jacobian_max_reuse", out.solver.jacobian_max_reuse);
        read_bool(sv, "warm_start", out.solver.warm_start);
        read_bool(sv, "robust", out.solver.robust);
        read_int(sv, "max_backtrack", out.solver.max_backtrack);
        read_int(sv, "max_substeps", out.solver.max_substeps);
        read_bool(sv, "kcl_project", out.solver.kcl_project);
        read_bool(sv, "branch_fd_safe", out.solver.branch_fd_safe);
        read_bool(sv, "refresh_f0", out.solver.refresh_f0);
        read_bool(sv, "stop_on_failure", out.solver.stop_on_failure);
        read_bool(sv, "phase_rebase", out.solver.phase_rebase);
        read_num(sv, "adaptive_atol", out.solver.adaptive_atol);
        read_num(sv, "adaptive_rtol", out.solver.adaptive_rtol);
        read_num(sv, "adaptive_dt_min_s", out.solver.adaptive_dt_min_s);
        read_num(sv, "adaptive_dt_max_s", out.solver.adaptive_dt_max_s);
        read_int(sv, "save_every_k_steps", out.solver.save_every_k_steps);
        read_bool(sv, "device_trace", out.solver.device_trace);
        read_bool(sv, "severity_trace", out.solver.severity_trace);
        read_bool(sv, "numerical_trace", out.solver.numerical_trace);
        read_int(sv, "omp_threads", out.solver.omp_threads);
    }

    if (const auto* pr = root.find("protection")) {
        read_num(pr, "uv_pu", out.protection.uv_pu);
        read_num(pr, "uv_t_s", out.protection.uv_t_s);
        read_num(pr, "oc_pu", out.protection.oc_pu);
        read_num(pr, "oc_delay_s", out.protection.oc_delay_s);
        read_bool(pr, "oc_isolate", out.protection.oc_isolate);
        read_num(pr, "us_pu", out.protection.us_pu);
        read_num(pr, "us_t_s", out.protection.us_t_s);
        read_num(pr, "os_pu", out.protection.os_pu);
        read_num(pr, "os_t_s", out.protection.os_t_s);
        read_num(pr, "fault_iso_v_pu", out.protection.fault_iso_v_pu);
        read_num(pr, "fault_iso_delay_s", out.protection.fault_iso_delay_s);
    }

    if (const auto* mc = root.find("method")) {
        read_str(mc, "name", out.method.name);
        out.method.name = lower_copy(out.method.name);
        std::string fam;
        read_str(mc, "gfm_family", fam);
        if (!fam.empty()) {
            const std::string fl = lower_copy(fam);
            if (fl == "independent" || fl == "indep") {
                out.method.gfm_family = GfmFamily::Independent;
            } else {
                out.method.gfm_family = GfmFamily::Coordinated;
            }
        }
        read_num(mc, "trigger_t_s", out.method.trigger_t_s);
        read_num(mc, "transfer_tol", out.method.transfer_tol);
        read_str(mc, "selector_mode", out.method.selector_mode);
        if (const auto* mg = mc->find("manual_gfm_set")) {
            if (mg->type == net::JsonValue::Array) {
                for (const auto& item : mg->arr_val) {
                    int idx = -1;
                    if (item.as_int(idx)) out.method.manual_gfm_set.push_back(idx);
                }
            }
        }
        read_str(mc, "arm_mode", out.method.arm_mode);
        read_str(mc, "severity_mode", out.method.severity_mode);
        if (const auto* sw = mc->find("severity_weights")) {
            if (sw->type == net::JsonValue::Array && !sw->arr_val.empty()) {
                out.method.severity_weights_custom = true;
                if (sw->arr_val.size() == 4) {
                    out.method.severity_weights[0] = 0.0;
                    for (size_t i = 0; i < 4; ++i) sw->arr_val[i].as_number(out.method.severity_weights[i + 1]);
                } else {
                    for (size_t i = 0; i < std::min<size_t>(5, sw->arr_val.size()); ++i) {
                        sw->arr_val[i].as_number(out.method.severity_weights[i]);
                    }
                }
            }
        }
        read_str(mc, "jf_mode", out.method.jf_mode);
        read_num(mc, "jf_band_hz", out.method.jf_band_hz);
        read_num(mc, "sev_df_hz", out.method.sev_df_hz);
        read_num(mc, "sev_hyst", out.method.sev_hyst);
        read_bool(mc, "full_handback", out.method.full_handback);
        read_num(mc, "gfm_aw_gain", out.method.gfm_aw_gain);

        if (const auto* qs = mc->find("qstop")) {
            read_str(qs, "mode", out.method.qstop.mode);
            read_num(qs, "df_hz", out.method.qstop.df_hz);
            read_num(qs, "rocof_hz_s", out.method.qstop.rocof_hz_s);
            read_num(qs, "vmin_pu", out.method.qstop.vmin_pu);
            read_num(qs, "t_meas_s", out.method.qstop.t_meas_s);
            read_num(qs, "t_dwell_s", out.method.qstop.t_dwell_s);
        }
        if (const auto* sc = mc->find("scr_screening")) {
            read_bool(sc, "enabled", out.method.scr_screening.enabled);
            read_num(sc, "scr_star", out.method.scr_screening.scr_star);
            read_int(sc, "n_required", out.method.scr_screening.n_required);
            read_bool(sc, "record_scr_star", out.method.scr_screening.record_scr_star);
        }
        if (const auto* ss = mc->find("sssa_gate")) {
            read_bool(ss, "enabled", out.method.sssa_gate.enabled);
            read_bool(ss, "equilibrium_solve", out.method.sssa_gate.equilibrium_solve);
            read_bool(ss, "continuation", out.method.sssa_gate.continuation);
            read_num(ss, "zeta_min", out.method.sssa_gate.zeta_min);
        }
        if (const auto* rl = mc->find("release")) {
            read_bool(rl, "enabled", out.method.release.enabled);
            read_num(rl, "gamma_on", out.method.release.gamma_on);
            read_num(rl, "gamma_off", out.method.release.gamma_off);
            read_num(rl, "dwell_on_s", out.method.release.dwell_on_s);
            read_num(rl, "dwell_off_s", out.method.release.dwell_off_s);
            read_num(rl, "gfm_hold_s", out.method.release.gfm_hold_s);
            read_num(rl, "commit_settle_s", out.method.release.commit_settle_s);
            read_num(rl, "settle_s", out.method.release.settle_s);
            read_num(rl, "release_band_hz", out.method.release.release_band_hz);
        }
        if (const auto* rg = mc->find("reclose_guard")) {
            read_num(rg, "dV_max_pu", out.method.reclose_guard.dV_max_pu);
            read_num(rg, "df_max_hz", out.method.reclose_guard.df_max_hz);
            read_num(rg, "dtheta_max_deg", out.method.reclose_guard.dtheta_max_deg);
            read_num(rg, "dwell_s", out.method.reclose_guard.dwell_s);
            read_bool(rg, "p0_gate", out.method.reclose_guard.p0_gate);
            read_num(rg, "p0_window_s", out.method.reclose_guard.p0_window_s);
            read_num(rg, "p0_neg_hold_s", out.method.reclose_guard.p0_neg_hold_s);
            read_str(rg, "p0_mode", out.method.reclose_guard.p0_mode);
            read_num(rg, "p0_recover_hold_s", out.method.reclose_guard.p0_recover_hold_s);
            read_num(rg, "sg_reclose_p0_frac", out.method.reclose_guard.sg_reclose_p0_frac);
            read_num(rg, "load_restore_after_reclose_s", out.method.reclose_guard.load_restore_after_reclose_s);
            read_bool(rg, "guard_slip", out.method.reclose_guard.guard_slip);
            read_num(rg, "guard_slip_pu", out.method.reclose_guard.guard_slip_pu);
            read_num(rg, "guard_slip_dwell_s", out.method.reclose_guard.guard_slip_dwell_s);
            read_bool(rg, "guard_df_droop", out.method.reclose_guard.guard_df_droop);
            read_num(rg, "nominal_band_hz", out.method.reclose_guard.nominal_band_hz);
        }
        if (const auto* rd = mc->find("redispatch")) {
            read_bool(rd, "enabled", out.method.redispatch.enabled);
            read_str(rd, "target_mode", out.method.redispatch.target_mode);
            read_num(rd, "delay_s", out.method.redispatch.delay_s);
            read_num(rd, "ramp_s", out.method.redispatch.ramp_s);
            read_num(rd, "rate_pu_s", out.method.redispatch.rate_pu_s);
            read_num(rd, "support_rate_pu_s", out.method.redispatch.support_rate_pu_s);
            read_num(rd, "ki", out.method.redispatch.ki);
            read_num(rd, "deadband_hz", out.method.redispatch.deadband_hz);
            read_num(rd, "eps_pu", out.method.redispatch.eps_pu);
            read_num(rd, "fband_hz", out.method.redispatch.fband_hz);
            read_num(rd, "hold_s", out.method.redispatch.hold_s);
            read_num(rd, "timeout_s", out.method.redispatch.timeout_s);
            read_num(rd, "margin_pu", out.method.redispatch.margin_pu);
            read_bool(rd, "restore_schedule", out.method.redispatch.restore_schedule);
        }
        if (const auto* fr = mc->find("freq_restore")) {
            read_bool(fr, "gfm_enabled", out.method.freq_restore.gfm_enabled);
            read_bool(fr, "gfm_additive", out.method.freq_restore.gfm_additive);
            read_num(fr, "gfm_ki", out.method.freq_restore.gfm_ki);
            read_num(fr, "gfm_deadband_hz", out.method.freq_restore.gfm_deadband_hz);
            read_num(fr, "gfm_max_trim_pu", out.method.freq_restore.gfm_max_trim_pu);
            read_num(fr, "gfm_rate_pu_s", out.method.freq_restore.gfm_rate_pu_s);
            read_bool(fr, "sg_enabled", out.method.freq_restore.sg_enabled);
            read_num(fr, "sg_ki", out.method.freq_restore.sg_ki);
            read_num(fr, "sg_deadband_hz", out.method.freq_restore.sg_deadband_hz);
            read_num(fr, "sg_max_trim_pu", out.method.freq_restore.sg_max_trim_pu);
            read_num(fr, "sg_rate_pu_s", out.method.freq_restore.sg_rate_pu_s);
            read_bool(fr, "derive_from_plant", out.method.freq_restore.derive_from_plant);
        }
        if (const auto* rc = mc->find("recovery")) {
            read_bool(rc, "enabled", out.method.recovery.enabled);
            read_num(rc, "q_return_s", out.method.recovery.q_return_s);
            read_num(rc, "sg_return_s", out.method.recovery.sg_return_s);
        }
    }

    if (const auto* evs = root.find("events")) {
        if (evs->type != net::JsonValue::Array) {
            err_out = "'events' must be an array.";
            return false;
        }
        for (const auto& item : evs->arr_val) {
            ScheduledEvent ev;
            read_num(&item, "t_s", ev.t_s);
            std::string ks;
            read_str(&item, "kind", ks);
            if (!parse_event_kind(ks, ev.kind)) {
                err_out = "Unknown event kind: " + ks;
                return false;
            }
            read_int(&item, "device_index", ev.device_index);
            read_str(&item, "device_id", ev.device_id);
            read_int(&item, "bus_ext", ev.bus_ext);
            read_int(&item, "branch_index", ev.branch_index);
            read_int(&item, "from_ext", ev.from_ext);
            read_int(&item, "to_ext", ev.to_ext);
            read_num(&item, "r_pu", ev.r_pu);
            read_num(&item, "x_pu", ev.x_pu);
            read_num(&item, "load_scale", ev.load_scale);
            out.events.push_back(ev);
        }
    }

    if (const auto* rs = root.find("ratio_study")) {
        read_str(rs, "mode", out.ratio_study.mode);
        if (const auto* sp = rs->find("shares_pct")) {
            if (sp->type == net::JsonValue::Array) {
                for (const auto& v : sp->arr_val) {
                    double d = 0.0;
                    if (v.as_number(d)) out.ratio_study.shares_pct.push_back(d);
                }
            }
        }
        if (const auto* kz = rs->find("k_z_grid")) {
            if (kz->type == net::JsonValue::Array) {
                for (const auto& v : kz->arr_val) {
                    double d = 0.0;
                    if (v.as_number(d)) out.ratio_study.k_z_grid.push_back(d);
                }
            }
        }
        read_num(rs, "uniform_total_ibr_MVA", out.ratio_study.uniform_total_ibr_mva);
        read_num(rs, "uniform_total_ibr_mva", out.ratio_study.uniform_total_ibr_mva);
        read_num(rs, "event_t_s", out.ratio_study.event_t_s);
        read_num(rs, "first_swing_s", out.ratio_study.first_swing_s);
        read_num(rs, "observe_s", out.ratio_study.observe_s);
        read_num(rs, "dt_s", out.ratio_study.dt_s);
        read_num(rs, "zeta_target_pct", out.ratio_study.zeta_target_pct);
        read_num(rs, "angle_limit_deg", out.ratio_study.angle_limit_deg);
        read_num(rs, "service_coverage_min", out.ratio_study.service_coverage_min);
        read_bool(rs, "find_critical_scr", out.ratio_study.find_critical_scr);
        read_num(rs, "k_z_bracket_min", out.ratio_study.k_z_bracket_min);
        read_num(rs, "k_z_bracket_max", out.ratio_study.k_z_bracket_max);
        read_num(rs, "scr_rel_tol", out.ratio_study.scr_rel_tol);
    }

    return true;
}

bool load_study_config_from_json_file(const std::string& path,
                                      StudyConfig& out,
                                      std::string& err_out) {
    net::JsonValue unused;
    // Read raw JSON via parse_json_file then re-use string parser? Wait: parse_json_file works directly!
    // Actually we can share parsing helper; keep simple file read via C++ fstream or share parse_json_file.
    std::string raw;
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        err_out = "Unable to open study file: " + path;
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    const long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz > 0) {
        raw.resize(static_cast<size_t>(sz));
        const size_t nr = std::fread(&raw[0], 1, static_cast<size_t>(sz), fp);
        raw.resize(nr);
    }
    std::fclose(fp);
    (void)unused;
    return load_study_config_from_json_string(raw, out, err_out);
}

} // namespace gfl::engine
