#include "gfl_hybrid/gfl_hybrid_api.h"

#include "analysis/gfm_gfl_ratio.h"
#include "devices/device_registry.h"
#include "engine/simulation_session.h"
#include "engine/study_loader.h"
#include "methods/method_registry.h"
#include "network/case_loader.h"
#include "network/json_reader.h"
#include "network/power_flow.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>

namespace {

thread_local std::string g_last_error;

char* dup_cstr(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (!p) return nullptr;
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
    return p;
}

void set_err(const std::string& msg) { g_last_error = msg; }

} // namespace

struct GflSessionHandle {
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    gfl::StudyConfig cfg;
    gfl::engine::SimulationSession session;
    std::unique_ptr<gfl::IMethod> method;
};

extern "C" {

GFL_HYBRID_API const char* gfl_hybrid_last_error(void) {
    return g_last_error.c_str();
}

GFL_HYBRID_API void gfl_hybrid_free_string(char* ptr) {
    std::free(ptr);
}

GFL_HYBRID_API char* gfl_hybrid_list_solvers_json(void) {
    const char* j =
        "{\"pf_methods\":[\"newton_raphson\",\"damped_newton\",\"gauss_seidel\","
        "\"fast_decoupled_xb\",\"fast_decoupled_bx\",\"dc_power_flow\"],"
        "\"ts_integrators\":[\"trapezoidal\",\"trbdf2\",\"backward_euler\","
        "\"bdf2\",\"implicit_midpoint\",\"adaptive_trapezoidal\"]}";
    return dup_cstr(j);
}

GFL_HYBRID_API char* gfl_hybrid_list_methods_json(void) {
    const auto ms = gfl::methods::list_registered_methods();
    std::ostringstream oss;
    oss << "{\"methods\":[";
    for (size_t i = 0; i < ms.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << gfl::net::json_escape(ms[i]) << "\"";
    }
    oss << "]}";
    return dup_cstr(oss.str());
}

GFL_HYBRID_API int gfl_hybrid_solve_pf_json(const char* network_json_path,
                                            const char* pf_config_json,
                                            char** out_json) {
    if (!network_json_path || !out_json) {
        set_err("Null pointer passed to gfl_hybrid_solve_pf_json.");
        return gfl::ERR_INPUT;
    }
    *out_json = nullptr;
    gfl::net::NetworkModel net;
    std::string err;
    if (!gfl::net::load_network_from_json_file(network_json_path, net, err)) {
        set_err(err);
        return gfl::ERR_INPUT;
    }
    gfl::PfConfig pf_cfg;
    if (pf_config_json && pf_config_json[0] != '\0') {
        std::string wrap = std::string("{\"pf\":") + pf_config_json + "}";
        gfl::StudyConfig tmp;
        if (!gfl::engine::load_study_config_from_json_string(wrap, tmp, err)) {
            set_err(err);
            return gfl::ERR_INPUT;
        }
        pf_cfg = tmp.pf;
    }
    gfl::net::PfResult res;
    const int rc = gfl::net::solve_power_flow(net, pf_cfg, res);
    if (rc != gfl::OK) {
        set_err(res.error_message);
        return rc;
    }
    std::ostringstream oss;
    oss << "{\"converged\":" << (res.converged ? "true" : "false")
        << ",\"iterations\":" << res.iterations
        << ",\"max_mismatch\":" << res.final_mismatch_inf
        << ",\"v_mag\":[";
    for (size_t i = 0; i < res.v_complex.size(); ++i) {
        if (i) oss << ",";
        oss << std::abs(res.v_complex[i]);
    }
    oss << "],\"v_ang_rad\":[";
    for (size_t i = 0; i < res.v_complex.size(); ++i) {
        if (i) oss << ",";
        oss << std::arg(res.v_complex[i]);
    }
    oss << "]}";
    *out_json = dup_cstr(oss.str());
    return gfl::OK;
}

GFL_HYBRID_API int gfl_hybrid_run_study_json(const char* network_json_path,
                                             const char* devices_json_path,
                                             const char* study_json_path,
                                             const char* out_dir,
                                             char** summary_json_out) {
    if (!network_json_path || !devices_json_path || !study_json_path) {
        set_err("Null path passed to gfl_hybrid_run_study_json.");
        return gfl::ERR_INPUT;
    }
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    gfl::StudyConfig cfg;
    std::string err;
    if (!gfl::net::load_network_from_json_file(network_json_path, net, err) ||
        !gfl::dev::load_devices_from_json_file(devices_json_path, devs, err) ||
        !gfl::engine::load_study_config_from_json_file(study_json_path, cfg, err)) {
        set_err(err);
        return gfl::ERR_INPUT;
    }

    gfl::engine::SimulationSession sess;
    auto method = gfl::methods::create_method(cfg.method, &sess);
    const std::string odir = out_dir ? out_dir : "";
    if (!sess.init(net, devs, cfg, method.get(), odir, &err)) {
        set_err(err);
        return gfl::ERR_INTERNAL;
    }
    const gfl::Status rc = sess.run_to(cfg.solver.t_end_s);
    sess.finalize(&err);

    if (summary_json_out) {
        const auto& st = sess.state();
        std::ostringstream oss;
        oss << "{\"converged\":" << (sess.converged() ? "true" : "false")
            << ",\"halted\":" << (sess.halted() ? "true" : "false")
            << ",\"t_s\":" << st.t_s
            << ",\"steps_accepted\":" << st.steps_accepted
            << ",\"steps_failed\":" << st.steps_failed
            << ",\"n_mode_events\":" << st.mode_events.size()
            << ",\"mode_events\":[";
        for (size_t i = 0; i < st.mode_events.size(); ++i) {
            const auto& m = st.mode_events[i];
            if (i) oss << ",";
            oss << "{\"t_s\":" << m.t_s
                << ",\"device_index\":" << m.device_index
                << ",\"from_mode\":" << static_cast<int>(m.from_mode)
                << ",\"to_mode\":" << static_cast<int>(m.to_mode)
                << ",\"committed\":" << m.committed
                << ",\"evidence\":\"" << gfl::net::json_escape(m.evidence) << "\"}";
        }
        oss << "],\"last_error\":\"" << gfl::net::json_escape(sess.last_error()) << "\"}";
        *summary_json_out = dup_cstr(oss.str());
    }
    return rc;
}

GFL_HYBRID_API int gfl_hybrid_run_gfm_ratio_json(const char* network_json_path,
                                                 const char* devices_json_path,
                                                 const char* study_json_path,
                                                 const char* out_dir,
                                                 char** report_json_out) {
    if (!network_json_path || !devices_json_path || !study_json_path) {
        set_err("Null path passed to gfl_hybrid_run_gfm_ratio_json.");
        return gfl::ERR_INPUT;
    }
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    gfl::StudyConfig cfg;
    std::string err;
    if (!gfl::net::load_network_from_json_file(network_json_path, net, err) ||
        !gfl::dev::load_devices_from_json_file(devices_json_path, devs, err) ||
        !gfl::engine::load_study_config_from_json_file(study_json_path, cfg, err)) {
        set_err(err);
        return gfl::ERR_INPUT;
    }

    gfl::analysis::RatioStudyReport rep;
    const std::string odir = out_dir ? out_dir : "";
    if (!gfl::analysis::run_gfm_gfl_ratio_study(net, devs, cfg, odir, rep, err)) {
        set_err(err);
        return gfl::ERR_INTERNAL;
    }
    if (report_json_out) {
        std::ostringstream oss;
        oss << "{\"points\":[";
        for (size_t i = 0; i < rep.points.size(); ++i) {
            const auto& p = rep.points[i];
            if (i) oss << ",";
            oss << "{\"label\":\"" << gfl::net::json_escape(p.label) << "\""
                << ",\"rho_gfm_pct\":" << p.rho_gfm_pct
                << ",\"k_z\":" << p.k_z
                << ",\"m1_valid\":" << (p.m1_valid ? "true" : "false")
                << ",\"m1_passed\":" << (p.m1_passed ? "true" : "false")
                << ",\"zeta_min_pct\":" << p.zeta_min_pct
                << ",\"scr_min_gfl\":" << p.scr_min_gfl
                << ",\"m2_converged\":" << (p.m2_converged ? "true" : "false")
                << ",\"m2_passed\":" << (p.m2_passed ? "true" : "false")
                << ",\"dtheta_observe_deg\":" << p.dtheta_observe_deg
                << ",\"service_coverage\":" << p.service_coverage
                << ",\"v_min_pu\":" << p.v_min_pu
                << ",\"j_gfm_peak\":" << p.j_gfm_peak << "}";
        }
        oss << "],\"critical_scr\":[";
        for (size_t i = 0; i < rep.critical_scr.size(); ++i) {
            const auto& c = rep.critical_scr[i];
            if (i) oss << ",";
            oss << "{\"rho_gfm_pct\":" << c.rho_gfm_pct
                << ",\"found_m1_boundary\":" << (c.found_m1_boundary ? "true" : "false")
                << ",\"m1_crit_k_z\":" << c.m1_crit_k_z
                << ",\"m1_crit_scr_min\":" << c.m1_crit_scr_min
                << ",\"found_m2_boundary\":" << (c.found_m2_boundary ? "true" : "false")
                << ",\"m2_crit_k_z\":" << c.m2_crit_k_z
                << ",\"m2_crit_scr_min\":" << c.m2_crit_scr_min << "}";
        }
        oss << "]}";
        *report_json_out = dup_cstr(oss.str());
    }
    return gfl::OK;
}

GFL_HYBRID_API GflSessionHandle* gfl_session_create(const char* network_json_path,
                                                    const char* devices_json_path,
                                                    const char* study_json_path,
                                                    const char* out_dir) {
    if (!network_json_path || !devices_json_path || !study_json_path) {
        set_err("Null path passed to gfl_session_create.");
        return nullptr;
    }
    auto h = std::make_unique<GflSessionHandle>();
    std::string err;
    if (!gfl::net::load_network_from_json_file(network_json_path, h->net, err) ||
        !gfl::dev::load_devices_from_json_file(devices_json_path, h->devs, err) ||
        !gfl::engine::load_study_config_from_json_file(study_json_path, h->cfg, err)) {
        set_err(err);
        return nullptr;
    }
    if (h->cfg.method.name != "external") {
        h->method = gfl::methods::create_method(h->cfg.method, &h->session);
    }
    const std::string odir = out_dir ? out_dir : "";
    if (!h->session.init(h->net, h->devs, h->cfg, h->method.get(), odir, &err)) {
        set_err(err);
        return nullptr;
    }
    return h.release();
}

GFL_HYBRID_API void gfl_session_destroy(GflSessionHandle* sess) {
    delete sess;
}

GFL_HYBRID_API int gfl_session_step(GflSessionHandle* sess, double dt_override_s) {
    if (!sess) return gfl::ERR_INPUT;
    const gfl::Status rc = sess->session.step(dt_override_s);
    if (rc != gfl::OK) set_err(sess->session.last_error());
    return rc;
}

GFL_HYBRID_API int gfl_session_run_to(GflSessionHandle* sess, double t_end_s) {
    if (!sess) return gfl::ERR_INPUT;
    const gfl::Status rc = sess->session.run_to(t_end_s);
    if (rc != gfl::OK) set_err(sess->session.last_error());
    return rc;
}

GFL_HYBRID_API int gfl_session_finalize(GflSessionHandle* sess) {
    if (!sess) return gfl::ERR_INPUT;
    std::string err;
    if (!sess->session.finalize(&err)) {
        set_err(err);
        return gfl::ERR_INTERNAL;
    }
    return gfl::OK;
}

GFL_HYBRID_API int gfl_session_apply_event_json(GflSessionHandle* sess, const char* event_json) {
    if (!sess || !event_json) return gfl::ERR_INPUT;
    const std::string wrap = std::string("{\"events\":[") + event_json + "]}";
    gfl::StudyConfig tmp;
    std::string err;
    if (!gfl::engine::load_study_config_from_json_string(wrap, tmp, err) || tmp.events.empty()) {
        set_err(err);
        return gfl::ERR_INPUT;
    }
    std::string reason;
    const gfl::Status rc = sess->session.apply_event(tmp.events[0], &reason);
    if (rc != gfl::OK) set_err(reason);
    return rc;
}

GFL_HYBRID_API int gfl_session_switch_ibr(GflSessionHandle* sess,
                                          int ibr_index,
                                          int target_mode,
                                          double tol,
                                          const char* evidence) {
    if (!sess) return gfl::ERR_INPUT;
    const auto m = (target_mode == static_cast<int>(gfl::IbrMode::GFM)) ? gfl::IbrMode::GFM : gfl::IbrMode::GFL;
    return sess->session.try_switch_ibr_mode(ibr_index, m, tol, evidence ? evidence : "python_step_api", true);
}

GFL_HYBRID_API int gfl_session_close_sg(GflSessionHandle* sess,
                                        int sg_index,
                                        double p_ref_frac,
                                        const char* reason) {
    if (!sess) return gfl::ERR_INPUT;
    return sess->session.try_close_sg_breaker(sg_index, p_ref_frac, reason ? reason : "python_step_api");
}

GFL_HYBRID_API int gfl_session_set_ibr_ref(GflSessionHandle* sess,
                                           int ibr_index,
                                           double p_ref_pu,
                                           double q_ref_pu,
                                           double dw_ref_pu) {
    if (!sess) return gfl::ERR_INPUT;
    return sess->session.set_ibr_ref(ibr_index, p_ref_pu, q_ref_pu, dw_ref_pu);
}

GFL_HYBRID_API int gfl_session_set_sg_ref(GflSessionHandle* sess,
                                          int sg_index,
                                          double p_ref_sys_pu,
                                          double external_trim_sys_pu) {
    if (!sess) return gfl::ERR_INPUT;
    return sess->session.set_sg_ref_and_trim(sg_index, p_ref_sys_pu, external_trim_sys_pu);
}

GFL_HYBRID_API char* gfl_session_snapshot_json(GflSessionHandle* sess) {
    if (!sess) return nullptr;
    const auto v = sess->session.snapshot_view();
    std::ostringstream oss;
    oss << "{\"t_s\":" << v.t_s
        << ",\"dt_s\":" << v.dt_s
        << ",\"gra\":" << v.gra
        << ",\"ref_owner_ibr\":" << v.ref_owner_ibr
        << ",\"f_sys_hz\":" << v.f_sys_hz
        << ",\"rocof_hz_s\":" << v.rocof_hz_s
        << ",\"v_min_pu\":" << v.v_min_pu
        << ",\"v_max_pu\":" << v.v_max_pu
        << ",\"qstop_passing\":" << (v.qstop_passing ? "true" : "false")
        << ",\"qstop_fail_mask\":" << v.qstop_fail_mask
        << ",\"bus_v_mag\":[";
    for (size_t i = 0; i < v.bus_v_mag.size(); ++i) {
        if (i) oss << ",";
        oss << v.bus_v_mag[i];
    }
    oss << "],\"bus_v_ang_rad\":[";
    for (size_t i = 0; i < v.bus_v_ang_rad.size(); ++i) {
        if (i) oss << ",";
        oss << v.bus_v_ang_rad[i];
    }
    oss << "],\"sgs\":[";
    for (size_t i = 0; i < v.sgs.size(); ++i) {
        const auto& s = v.sgs[i];
        if (i) oss << ",";
        oss << "{\"index\":" << s.index << ",\"id\":\"" << gfl::net::json_escape(s.id) << "\""
            << ",\"bus_ext\":" << s.bus_ext << ",\"online\":" << s.online
            << ",\"delta_rad\":" << s.delta_rad << ",\"omega_pu\":" << s.omega_pu
            << ",\"p_sys_pu\":" << s.p_sys_pu << ",\"q_sys_pu\":" << s.q_sys_pu
            << ",\"p_ref_pu\":" << s.p_ref_pu << ",\"external_trim_pu\":" << s.external_trim_pu << "}";
    }
    oss << "],\"ibrs\":[";
    for (size_t i = 0; i < v.ibrs.size(); ++i) {
        const auto& r = v.ibrs[i];
        if (i) oss << ",";
        oss << "{\"index\":" << r.index << ",\"id\":\"" << gfl::net::json_escape(r.id) << "\""
            << ",\"bus_ext\":" << r.bus_ext << ",\"mode\":" << static_cast<int>(r.mode)
            << ",\"online\":" << r.online << ",\"rating_mva\":" << r.rating_mva
            << ",\"kappa\":" << r.kappa << ",\"v_mag_pu\":" << r.v_mag_pu
            << ",\"f_local_hz\":" << r.f_local_hz
            << ",\"p_sys_pu\":" << r.p_sys_pu << ",\"q_sys_pu\":" << r.q_sys_pu
            << ",\"p_ref_pu\":" << r.p_ref_pu << ",\"q_ref_pu\":" << r.q_ref_pu
            << ",\"scr_local\":" << r.scr_local << ",\"severity_index\":" << r.severity_index << "}";
    }
    oss << "]}";
    return dup_cstr(oss.str());
}

GFL_HYBRID_API char* gfl_session_evaluate_sssa_json(GflSessionHandle* sess,
                                                    const int* gfm_indices,
                                                    int n_gfm,
                                                    int solve_equil,
                                                    int continuation,
                                                    double zeta_min_target) {
    if (!sess) return nullptr;
    std::vector<int> gs;
    if (gfm_indices && n_gfm > 0) gs.assign(gfm_indices, gfm_indices + n_gfm);
    const auto r = sess->session.evaluate_candidate_sssa(gs, solve_equil != 0, continuation != 0, zeta_min_target);
    std::ostringstream oss;
    oss << "{\"valid\":" << (r.valid ? "true" : "false")
        << ",\"passed\":" << (r.passed ? "true" : "false")
        << ",\"zeta_min\":" << r.zeta_min
        << ",\"re_max\":" << r.re_max
        << ",\"f_min_hz\":" << r.f_min_hz
        << ",\"f_crit_hz\":" << r.f_crit_hz
        << ",\"n_mode\":" << r.n_mode
        << ",\"n_neg\":" << r.n_neg << "}";
    return dup_cstr(oss.str());
}

GFL_HYBRID_API char* gfl_session_export_state_matrix_json(GflSessionHandle* sess,
                                                          const int* gfm_indices,
                                                          int n_gfm,
                                                          int solve_equil,
                                                          int continuation) {
    if (!sess) return nullptr;
    std::vector<int> gs;
    if (gfm_indices && n_gfm > 0) gs.assign(gfm_indices, gfm_indices + n_gfm);
    const auto r = sess->session.export_candidate_state_matrix(gs, solve_equil != 0, continuation != 0);
    std::ostringstream oss;
    oss.precision(17);
    oss << "{\"valid\":" << (r.valid ? "true" : "false")
        << ",\"nx\":" << r.nx
        << ",\"df_equil_hz\":" << r.df_equil_hz
        << ",\"equil_max_residual\":" << r.equil_max_residual
        << ",\"fail_reason\":\"" << gfl::net::json_escape(r.fail_reason) << "\""
        << ",\"state_labels\":[";
    for (size_t i = 0; i < r.state_labels.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << gfl::net::json_escape(r.state_labels[i]) << "\"";
    }
    oss << "],\"device_tags\":[";
    for (size_t i = 0; i < r.device_tags.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << gfl::net::json_escape(r.device_tags[i]) << "\"";
    }
    oss << "],\"is_angle_state\":[";
    for (size_t i = 0; i < r.is_angle_state.size(); ++i) {
        if (i) oss << ",";
        oss << r.is_angle_state[i];
    }
    oss << "],\"rotational_gauge\":[";
    for (size_t i = 0; i < r.rotational_gauge.size(); ++i) {
        if (i) oss << ",";
        oss << r.rotational_gauge[i];
    }
    oss << "],\"ass_col_major\":[";
    for (size_t i = 0; i < r.ass_col_major.size(); ++i) {
        if (i) oss << ",";
        oss << r.ass_col_major[i];
    }
    oss << "]}";
    return dup_cstr(oss.str());
}

GFL_HYBRID_API double gfl_session_time(GflSessionHandle* sess) {
    return sess ? sess->session.state().t_s : 0.0;
}

GFL_HYBRID_API int gfl_session_converged(GflSessionHandle* sess) {
    return (sess && sess->session.converged()) ? 1 : 0;
}

GFL_HYBRID_API int gfl_session_halted(GflSessionHandle* sess) {
    return (sess && sess->session.halted()) ? 1 : 0;
}

} // extern "C"
