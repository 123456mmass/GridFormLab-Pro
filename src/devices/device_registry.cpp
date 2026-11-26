#include "devices/device_registry.h"

#include "network/json_reader.h"

#include <cmath>
#include <filesystem>

namespace gfl::dev {

namespace {

using net::JsonValue;

constexpr double kPi = 3.14159265358979323846;

bool get_number_opt(const JsonValue* obj, const char* key, double& out) {
    if (!obj) return false;
    const JsonValue* v = obj->find(key);
    if (!v || v->type == JsonValue::Null) return false;
    return v->as_number(out);
}

bool get_int_opt(const JsonValue* obj, const char* key, int& out) {
    if (!obj) return false;
    const JsonValue* v = obj->find(key);
    if (!v || v->type == JsonValue::Null) return false;
    return v->as_int(out);
}

bool get_bool_opt(const JsonValue* obj, const char* key, bool& out) {
    if (!obj) return false;
    const JsonValue* v = obj->find(key);
    if (!v || v->type == JsonValue::Null) return false;
    if (v->type == JsonValue::Bool) {
        out = v->bool_val;
        return true;
    }
    int iv = 0;
    if (v->as_int(iv)) {
        out = (iv != 0);
        return true;
    }
    return false;
}

bool get_string_opt(const JsonValue* obj, const char* key, std::string& out) {
    if (!obj) return false;
    const JsonValue* v = obj->find(key);
    if (!v || v->type == JsonValue::Null) return false;
    return v->as_string(out);
}

bool parse_ibr_mode(const std::string& s, IbrMode& out) {
    if (s == "GFL" || s == "gfl") { out = IbrMode::GFL; return true; }
    if (s == "GFM" || s == "gfm") { out = IbrMode::GFM; return true; }
    if (s == "Tripped" || s == "tripped" || s == "TRIPPED") { out = IbrMode::Tripped; return true; }
    return false;
}

bool parse_rating_rule(const std::string& s, IbrRatingRule& out) {
    if (s == "explicit") { out = IbrRatingRule::Explicit; return true; }
    if (s == "round10_125pct" || s == "125pct_round10") { out = IbrRatingRule::Round10_125Pct; return true; }
    if (s == "design" || s == "design_n1") { out = IbrRatingRule::DesignN1; return true; }
    if (s == "uniform_total") { out = IbrRatingRule::UniformTotal; return true; }
    return false;
}

bool parse_post_trip_rule(const std::string& s, PostTripRule& out) {
    if (s == "none") { out = PostTripRule::None; return true; }
    if (s == "explicit") { out = PostTripRule::Explicit; return true; }
    if (s == "rating_proportional") { out = PostTripRule::RatingProportional; return true; }
    if (s == "pmax_proportional") { out = PostTripRule::PmaxProportional; return true; }
    if (s == "explicit_weight") { out = PostTripRule::ExplicitWeight; return true; }
    return false;
}

bool parse_kundur6_entry(const JsonValue& jsg, double sys_base_mva, double f_base_hz,
                         SgKundur6PlantParams& out, std::string& err_out) {
    out = SgKundur6PlantParams{};
    out.system_base_MVA = sys_base_mva;
    get_number_opt(&jsg, "system_base_MVA", out.system_base_MVA);
    out.system_voltage_base_kV = 1.0;
    get_number_opt(&jsg, "system_voltage_base_kV", out.system_voltage_base_kV);

    const JsonValue* jm = jsg.find("machine");
    if (!jm || jm->type != JsonValue::Object) {
        err_out = "sg_kundur6 entry requires object 'machine'.";
        return false;
    }
    auto& m = out.machine;
    m.fbase_Hz = f_base_hz;
    get_number_opt(jm, "Mbase_MVA", m.Mbase_MVA);
    get_number_opt(jm, "Vbase_kV", m.Vbase_kV);
    get_number_opt(jm, "fbase_Hz", m.fbase_Hz);
    get_number_opt(jm, "H", m.H);
    get_number_opt(jm, "D", m.D);
    get_number_opt(jm, "Ra", m.Ra);
    get_number_opt(jm, "Xl", m.Xl);
    get_number_opt(jm, "Lad", m.Lad);
    get_number_opt(jm, "Lfd", m.Lfd);
    get_number_opt(jm, "L1d", m.L1d);
    get_number_opt(jm, "Rfd", m.Rfd);
    get_number_opt(jm, "R1d", m.R1d);
    get_number_opt(jm, "Laq", m.Laq);
    get_number_opt(jm, "L1q", m.L1q);
    get_number_opt(jm, "L2q", m.L2q);
    get_number_opt(jm, "R1q", m.R1q);
    get_number_opt(jm, "R2q", m.R2q);
    m.Ladu = m.Lad;
    get_number_opt(jm, "Ladu", m.Ladu);

    const JsonValue* jc = jsg.find("control");
    if (!jc || jc->type != JsonValue::Object) {
        err_out = "sg_kundur6 entry requires object 'control'.";
        return false;
    }
    auto& c = out.control;
    get_number_opt(jc, "no_load_loss_pu", c.no_load_loss_pu);
    get_number_opt(jc, "Pmax_pu", c.Pmax_pu);
    get_number_opt(jc, "Tsv_s", c.Tsv_s);
    get_number_opt(jc, "Tch_s", c.Tch_s);
    get_number_opt(jc, "Komega", c.Komega);
    get_number_opt(jc, "Ktheta", c.Ktheta);
    get_number_opt(jc, "K_online_droop", c.K_online_droop);
    get_number_opt(jc, "pll_Kp_rad_s", c.pll_Kp_rad_s);
    get_number_opt(jc, "pll_Ki_rad_s2", c.pll_Ki_rad_s2);
    get_number_opt(jc, "pll_phase_limit_rad", c.pll_phase_limit_rad);
    get_number_opt(jc, "pll_frequency_limit_pu", c.pll_frequency_limit_pu);
    get_number_opt(jc, "omega_min_pu", c.omega_min_pu);
    std::string trim_owner;
    if (get_string_opt(jc, "trim_owner", trim_owner)) {
        if (trim_owner == "none") c.trim_owner = SG_TRIM_NONE;
        else if (trim_owner == "embedded") c.trim_owner = SG_TRIM_EMBEDDED;
        else c.trim_owner = SG_TRIM_EXTERNAL;
    }
    get_number_opt(jc, "agc_Ki", c.agc_Ki);
    get_number_opt(jc, "agc_max_trim", c.agc_max_trim);

    sg_kundur6_machine_derive(out.machine);
    if (sg_kundur6_plant_validate(out) != OK) {
        err_out = "Invalid sg_kundur6 machine/control parameters.";
        return false;
    }
    return true;
}

void parse_excitation_def(const JsonValue* jexc, const std::string& dev_id, int bus_ext,
                          bool global_enabled, SgExcitationDef& out) {
    out.device_id = dev_id;
    out.bus_ext = bus_ext;
    out.enabled = global_enabled;
    if (!jexc || jexc->type != JsonValue::Object) return;
    get_bool_opt(jexc, "enabled", out.enabled);
    get_number_opt(jexc, "Kp_goc", out.Kp_goc);
    get_number_opt(jexc, "Ki_goc_per_s", out.Ki_goc_per_s);
    get_number_opt(jexc, "Ta_s", out.Ta_s);
    get_number_opt(jexc, "Tt_s", out.Tt_s);
    get_number_opt(jexc, "Emin_pu", out.Emin_pu);
    get_number_opt(jexc, "Emax_factor", out.Emax_factor);
    get_number_opt(jexc, "rate_factor_per_s", out.rate_factor_per_s);
}

void parse_pss_def(const JsonValue* jpss, bool global_enabled, SgPssDef& out) {
    out = SgPssDef{};
    out.enabled = global_enabled;
    if (!jpss || jpss->type != JsonValue::Object) return;
    get_bool_opt(jpss, "enabled", out.enabled);
    get_number_opt(jpss, "K_pss", out.K_pss);
    get_number_opt(jpss, "Tw_s", out.Tw_s);
    get_number_opt(jpss, "T1_s", out.T1_s);
    get_number_opt(jpss, "T2_s", out.T2_s);
    get_number_opt(jpss, "T3_s", out.T3_s);
    get_number_opt(jpss, "T4_s", out.T4_s);
    get_number_opt(jpss, "Vs_min", out.Vs_min);
    get_number_opt(jpss, "Vs_max", out.Vs_max);
}

void parse_ibr_overrides(const JsonValue* jp, IbrParamOverrides& ov) {
    if (!jp || jp->type != JsonValue::Object) return;
    auto& v = ov.values;
    ov.has_Lf = get_number_opt(jp, "Lf", v.Lf);
    ov.has_Rf = get_number_opt(jp, "Rf", v.Rf);
    ov.has_Cdc = get_number_opt(jp, "Cdc", v.Cdc);
    ov.has_Vdc_ref = get_number_opt(jp, "Vdc_ref", v.Vdc_ref);
    ov.has_Imax = get_number_opt(jp, "Imax", v.Imax);
    ov.has_kpPLL = get_number_opt(jp, "kpPLL", v.kpPLL);
    ov.has_kiPLL = get_number_opt(jp, "kiPLL", v.kiPLL);
    ov.has_kpP = get_number_opt(jp, "kpP", v.kpP);
    ov.has_kiP = get_number_opt(jp, "kiP", v.kiP);
    ov.has_kpQ = get_number_opt(jp, "kpQ", v.kpQ);
    ov.has_kiQ = get_number_opt(jp, "kiQ", v.kiQ);
    ov.has_kpI = get_number_opt(jp, "kpI", v.kpI);
    ov.has_kiI = get_number_opt(jp, "kiI", v.kiI);
    ov.has_M = get_number_opt(jp, "M", v.M);
    ov.has_Dv = get_number_opt(jp, "Dv", v.Dv);
    ov.has_tauE = get_number_opt(jp, "tauE", v.tauE) || get_number_opt(jp, "tauE_s", v.tauE);
    ov.has_kQ = get_number_opt(jp, "kQ", v.kQ);
    ov.has_kE = get_number_opt(jp, "kE", v.kE);
    ov.has_kpV = get_number_opt(jp, "kpV", v.kpV);
    ov.has_kiV = get_number_opt(jp, "kiV", v.kiV);
    if (const JsonValue* jdc = jp->find("dc")) {
        ov.has_dc_Rdc = get_number_opt(jdc, "Rdc", v.dc.Rdc);
        ov.has_dc_Edc = get_number_opt(jdc, "Edc", v.dc.Edc);
        ov.has_dc_Cdc = get_number_opt(jdc, "Cdc", v.dc.Cdc);
        ov.has_dc_Vdc_max = get_number_opt(jdc, "Vdc_max", v.dc.Vdc_max);
        ov.has_dc_Rch = get_number_opt(jdc, "Rch", v.dc.Rch);
        ov.has_dc_tau_s = get_number_opt(jdc, "tau_s", v.dc.tau_s);
        ov.has_dc_Pmax = get_number_opt(jdc, "Pmax", v.dc.Pmax);
    }
    if (const JsonValue* jlv = jp->find("lvrt")) {
        if (jlv->type == JsonValue::Object) {
            ov.has_lvrt = true;
            get_bool_opt(jlv, "enabled", v.lvrt.enabled);
            get_number_opt(jlv, "v_on_pu", v.lvrt.v_on_pu);
            get_number_opt(jlv, "v_deadband_pu", v.lvrt.v_deadband_pu);
            get_number_opt(jlv, "k_qv", v.lvrt.k_qv);
            get_bool_opt(jlv, "q_priority", v.lvrt.q_priority);
        }
    }
}

void apply_ibr_overrides(const IbrParamOverrides& ov, IbrDualParams& p) {
    if (ov.has_Lf) p.Lf = ov.values.Lf;
    if (ov.has_Rf) p.Rf = ov.values.Rf;
    if (ov.has_Cdc) p.Cdc = ov.values.Cdc;
    if (ov.has_Vdc_ref) p.Vdc_ref = ov.values.Vdc_ref;
    if (ov.has_Imax) p.Imax = ov.values.Imax;
    if (ov.has_kpPLL) p.kpPLL = ov.values.kpPLL;
    if (ov.has_kiPLL) p.kiPLL = ov.values.kiPLL;
    if (ov.has_kpP) p.kpP = ov.values.kpP;
    if (ov.has_kiP) p.kiP = ov.values.kiP;
    if (ov.has_kpQ) p.kpQ = ov.values.kpQ;
    if (ov.has_kiQ) p.kiQ = ov.values.kiQ;
    if (ov.has_kpI) p.kpI = ov.values.kpI;
    if (ov.has_kiI) p.kiI = ov.values.kiI;
    if (ov.has_M) p.M = ov.values.M;
    if (ov.has_Dv) p.Dv = ov.values.Dv;
    if (ov.has_tauE) p.tauE = ov.values.tauE;
    if (ov.has_kQ) p.kQ = ov.values.kQ;
    if (ov.has_kE) p.kE = ov.values.kE;
    if (ov.has_kpV) p.kpV = ov.values.kpV;
    if (ov.has_kiV) p.kiV = ov.values.kiV;
    if (ov.has_dc_Rdc) p.dc.Rdc = ov.values.dc.Rdc;
    if (ov.has_dc_Edc) p.dc.Edc = ov.values.dc.Edc;
    if (ov.has_dc_Cdc) p.dc.Cdc = ov.values.dc.Cdc;
    if (ov.has_dc_Vdc_max) p.dc.Vdc_max = ov.values.dc.Vdc_max;
    if (ov.has_dc_Rch) p.dc.Rch = ov.values.dc.Rch;
    if (ov.has_dc_tau_s) p.dc.tau_s = ov.values.dc.tau_s;
    if (ov.has_dc_Pmax) p.dc.Pmax = ov.values.dc.Pmax;
    if (ov.has_lvrt) p.lvrt = ov.values.lvrt;
}

bool parse_sg_item(const JsonValue& item, double sys_base_mva, double f_base_hz,
                   bool default_exc_enabled, bool default_pss_enabled, SgDeviceSpec& sg, std::string& err_out) {
    sg = SgDeviceSpec{};
    if (!get_int_opt(&item, "bus", sg.bus_ext) && !get_int_opt(&item, "bus_id", sg.bus_ext)) {
        err_out = "SG entry missing 'bus' or 'bus_id'.";
        return false;
    }
    if (!get_string_opt(&item, "id", sg.id) && !get_string_opt(&item, "device_id", sg.id)) {
        sg.id = "SG" + std::to_string(sg.bus_ext);
    }
    get_int_opt(&item, "online", sg.initial_online);

    std::string kind_str = "sg_kundur6";
    get_string_opt(&item, "kind", kind_str);
    std::string model_str;
    if (get_string_opt(&item, "model", model_str)) {
        if (model_str == "classical") kind_str = "sg_classical";
        else if (model_str == "kundur6") kind_str = "sg_kundur6";
    }
    if (kind_str == "sg_classical" || kind_str == "classical") {
        sg.model = SgModelType::Classical;
        const JsonValue* jp = item.find("params");
        if (!jp) jp = item.find("machine");
        if (!jp) jp = &item;
        double mbase = sys_base_mva;
        bool has_mbase = get_number_opt(jp, "Mbase_MVA", mbase);
        double h_val = 5.0;
        if (get_number_opt(jp, "H_sys_s", h_val)) {
            sg.classical.H = h_val;
        } else if (get_number_opt(jp, "H_s", h_val) || get_number_opt(jp, "H", h_val)) {
            sg.classical.H = has_mbase ? (h_val * mbase / sys_base_mva) : h_val;
        }
        double xdp_val = 0.25;
        if (get_number_opt(jp, "Xdp_sys_pu", xdp_val)) {
            sg.classical.Xdp = xdp_val;
        } else if (get_number_opt(jp, "Xdp_pu", xdp_val) || get_number_opt(jp, "Xdp", xdp_val)) {
            sg.classical.Xdp = has_mbase ? (xdp_val * sys_base_mva / mbase) : xdp_val;
        }
        get_number_opt(jp, "D", sg.classical.D);
        sg.classical.ws = 2.0 * kPi * f_base_hz;
        get_number_opt(jp, "ws", sg.classical.ws);
    } else if (kind_str == "sg_kundur6" || kind_str == "kundur6") {
        sg.model = SgModelType::Kundur6;
        if (!parse_kundur6_entry(item, sys_base_mva, f_base_hz, sg.kundur6, err_out)) {
            return false;
        }
        parse_excitation_def(item.find("excitation"), sg.id, sg.bus_ext, default_exc_enabled, sg.excitation);
        parse_pss_def(item.find("pss"), default_pss_enabled, sg.pss);
    } else {
        err_out = "Unsupported SG kind/model: " + kind_str;
        return false;
    }

    double p_tmp = 0.0, q_tmp = 0.0;
    const bool has_p = get_number_opt(&item, "p_dispatch_pu", p_tmp) ||
                       get_number_opt(&item, "P_sys_pu", p_tmp);
    const bool has_q = get_number_opt(&item, "q_dispatch_pu", q_tmp) ||
                       get_number_opt(&item, "Q_sys_pu", q_tmp);
    if (has_p) {
        sg.has_explicit_pq = true;
        sg.dispatch_p_sys_pu = p_tmp;
        sg.dispatch_q_sys_pu = has_q ? q_tmp : 0.0;
    }
    return true;
}

bool parse_ibr_item(const JsonValue& item, IbrDeviceSpec& ibr, std::string& err_out) {
    ibr = IbrDeviceSpec{};
    if (!get_int_opt(&item, "bus", ibr.bus_ext) && !get_int_opt(&item, "bus_id", ibr.bus_ext)) {
        err_out = "IBR entry missing 'bus' or 'bus_id'.";
        return false;
    }
    if (!get_string_opt(&item, "id", ibr.id) && !get_string_opt(&item, "device_id", ibr.id)) {
        ibr.id = "IBR" + std::to_string(ibr.bus_ext);
    }
    get_int_opt(&item, "online", ibr.initial_online);

    std::string mode_str = "GFL";
    if (get_string_opt(&item, "initial_mode", mode_str) || get_string_opt(&item, "mode", mode_str)) {
        if (!parse_ibr_mode(mode_str, ibr.initial_mode)) {
            err_out = "Invalid IBR mode string: " + mode_str;
            return false;
        }
    }

    if (get_number_opt(&item, "rating_MVA", ibr.rating_mva)) {
        ibr.rating_rule = IbrRatingRule::Explicit;
    }
    std::string rr_str;
    if (get_string_opt(&item, "rating_rule", rr_str)) {
        if (!parse_rating_rule(rr_str, ibr.rating_rule)) {
            err_out = "Invalid IBR rating_rule: " + rr_str;
            return false;
        }
    }
    get_number_opt(&item, "design_peak_factor", ibr.design_peak_factor);
    get_number_opt(&item, "design_loss_margin", ibr.design_loss_margin);
    get_number_opt(&item, "design_seed_target", ibr.design_seed_target);
    get_bool_opt(&item, "design_uniform_spread", ibr.design_uniform_spread);

    if (const JsonValue* jvi = item.find("virtual_impedance")) {
        get_number_opt(jvi, "Rv", ibr.vi.Rv);
        get_number_opt(jvi, "Xv", ibr.vi.Xv);
    }
    parse_ibr_overrides(item.find("params"), ibr.param_overrides);
    if (const JsonValue* jlv = item.find("lvrt")) {
        if (jlv->type == JsonValue::Object) {
            ibr.param_overrides.has_lvrt = true;
            get_bool_opt(jlv, "enabled", ibr.param_overrides.values.lvrt.enabled);
            get_number_opt(jlv, "v_on_pu", ibr.param_overrides.values.lvrt.v_on_pu);
            get_number_opt(jlv, "v_deadband_pu", ibr.param_overrides.values.lvrt.v_deadband_pu);
            get_number_opt(jlv, "k_qv", ibr.param_overrides.values.lvrt.k_qv);
            get_bool_opt(jlv, "q_priority", ibr.param_overrides.values.lvrt.q_priority);
        }
    }

    double p_tmp = 0.0, q_tmp = 0.0;
    const bool has_p = get_number_opt(&item, "P_sys_pu", p_tmp);
    const bool has_q = get_number_opt(&item, "Q_sys_pu", q_tmp);
    if (has_p || has_q) {
        ibr.has_explicit_pq = true;
        ibr.p_sched_sys_pu = p_tmp;
        ibr.q_sched_sys_pu = q_tmp;
    }

    if (const JsonValue* jpt = item.find("post_trip")) {
        std::string pt_rule = "none";
        if (get_string_opt(jpt, "rule", pt_rule)) {
            if (!parse_post_trip_rule(pt_rule, ibr.post_trip_rule)) {
                err_out = "Invalid post_trip.rule: " + pt_rule;
                return false;
            }
        }
        get_bool_opt(jpt, "incremental", ibr.post_trip_inc);
        get_bool_opt(jpt, "reallocate_q", ibr.post_trip_reallocate_q);
        get_number_opt(jpt, "weight", ibr.post_trip_weight);
        get_number_opt(jpt, "pmax_MW", ibr.post_trip_pmax_mw);
        if (const JsonValue* ju = jpt->find("u_post_trip")) {
            if (ju->type == JsonValue::Array && ju->arr_val.size() >= 2) {
                ju->arr_val[0].as_number(ibr.u_post_trip[0]);
                ju->arr_val[1].as_number(ibr.u_post_trip[1]);
                if (ju->arr_val.size() >= 3) ju->arr_val[2].as_number(ibr.u_post_trip[2]);
            }
        }
    }
    return true;
}

} // namespace

bool load_devices_from_json_string(const std::string& json_text,
                                   const std::string& base_dir,
                                   CaseDevices& out,
                                   std::string& err_out) {
    JsonValue root;
    if (!net::parse_json(json_text, root, err_out)) return false;
    if (root.type != JsonValue::Object) {
        err_out = "Devices JSON root must be an object.";
        return false;
    }

    out = CaseDevices{};
    get_int_opt(&root, "schema_version", out.schema_version);
    get_number_opt(&root, "system_base_MVA", out.system_base_mva);
    get_number_opt(&root, "f_base_Hz", out.f_base_hz);
    get_number_opt(&root, "uniform_total_ibr_MVA", out.uniform_total_ibr_mva);
    get_string_opt(&root, "excitation_mode", out.excitation_mode);
    if (out.excitation_mode == "governed" || out.excitation_mode == "avr" ||
        out.excitation_mode == "enabled" || out.excitation_mode == "pi") {
        out.excitation_enabled = true;
    }
    get_bool_opt(&root, "excitation_enabled", out.excitation_enabled);
    get_bool_opt(&root, "pss_enabled", out.pss_enabled);

    // Optional external Kundur6 profile JSON path for clean reuse
    std::string k6_profile_path;
    if (get_string_opt(&root, "kundur6_profile_path", k6_profile_path) && !k6_profile_path.empty()) {
        std::filesystem::path p(k6_profile_path);
        if (p.is_relative() && !base_dir.empty()) {
            p = std::filesystem::path(base_dir) / p;
        }
        CaseDevices k6_part;
        if (!load_devices_from_json_file(p.string(), k6_part, err_out)) {
            return false;
        }
        for (auto& sg : k6_part.sgs) out.sgs.push_back(std::move(sg));
        if (k6_part.excitation_enabled) {
            out.excitation_enabled = true;
            out.excitation_mode = k6_part.excitation_mode;
        }
    }

    // Unified declarative array: "devices": [...]
    if (const JsonValue* jdevs = root.find("devices")) {
        if (jdevs->type != JsonValue::Array) {
            err_out = "'devices' must be an array.";
            return false;
        }
        for (const auto& item : jdevs->arr_val) {
            std::string kind;
            get_string_opt(&item, "kind", kind);
            if (kind == "ibr" || kind == "ibr_dual") {
                IbrDeviceSpec ibr;
                if (!parse_ibr_item(item, ibr, err_out)) return false;
                out.ibrs.push_back(std::move(ibr));
            } else {
                SgDeviceSpec sg;
                if (!parse_sg_item(item, out.system_base_mva, out.f_base_hz,
                                   out.excitation_enabled, out.pss_enabled, sg, err_out)) {
                    return false;
                }
                out.sgs.push_back(std::move(sg));
            }
        }
    }

    // Split arrays ("sg" and "ibr") compatible with Kundur6 profile exports
    if (const JsonValue* jsg_arr = root.find("sg")) {
        if (jsg_arr->type != JsonValue::Array) {
            err_out = "'sg' must be an array.";
            return false;
        }
        for (const auto& item : jsg_arr->arr_val) {
            SgDeviceSpec sg;
            if (!parse_sg_item(item, out.system_base_mva, out.f_base_hz,
                               out.excitation_enabled, out.pss_enabled, sg, err_out)) {
                return false;
            }
            out.sgs.push_back(std::move(sg));
        }
    }

    if (const JsonValue* jibr_arr = root.find("ibr")) {
        if (jibr_arr->type != JsonValue::Array) {
            err_out = "'ibr' must be an array.";
            return false;
        }
        for (const auto& item : jibr_arr->arr_val) {
            IbrDeviceSpec ibr;
            if (!parse_ibr_item(item, ibr, err_out)) return false;
            out.ibrs.push_back(std::move(ibr));
        }
    }

    // Optional separate "excitation" array matched by bus_id or device_id
    if (const JsonValue* jexc_arr = root.find("excitation")) {
        if (jexc_arr->type == JsonValue::Array) {
            for (const auto& ex : jexc_arr->arr_val) {
                int bus_id = 0;
                std::string dev_id;
                get_int_opt(&ex, "bus_id", bus_id);
                if (bus_id == 0) get_int_opt(&ex, "bus", bus_id);
                get_string_opt(&ex, "device_id", dev_id);
                get_string_opt(&ex, "id", dev_id);
                for (auto& sg : out.sgs) {
                    if ((bus_id > 0 && sg.bus_ext == bus_id) ||
                        (!dev_id.empty() && sg.id == dev_id)) {
                        parse_excitation_def(&ex, sg.id, sg.bus_ext, true, sg.excitation);
                    }
                }
            }
        }
    }

    return true;
}

bool load_devices_from_json_file(const std::string& path,
                                 CaseDevices& out,
                                 std::string& err_out) {
    JsonValue dummy_check;
    std::string base_dir = std::filesystem::path(path).parent_path().string();
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        err_out = "Unable to open devices file: " + path;
        return false;
    }
    std::string text;
    char buf[8192];
    while (size_t n = std::fread(buf, 1, sizeof(buf), fp)) {
        text.append(buf, n);
    }
    std::fclose(fp);
    (void)dummy_check;
    return load_devices_from_json_string(text, base_dir, out, err_out);
}

bool materialize_device_allocation(const net::NetworkModel& net,
                                   const net::PfResult& pf,
                                   const CaseDevices& case_devices,
                                   DeviceRuntimeAllocation& out,
                                   std::string& err_out) {
    if (!pf.converged) {
        err_out = "Power flow result is not converged.";
        return false;
    }
    const int nb = net.num_buses();
    if (static_cast<int>(pf.v_complex.size()) != nb) {
        err_out = "PF voltage vector size mismatch.";
        return false;
    }

    out = DeviceRuntimeAllocation{};
    out.system_base_mva = case_devices.system_base_mva > 0.0
                              ? case_devices.system_base_mva
                              : net.base_mva;
    out.n_bus = nb;
    out.n_sg = static_cast<int>(case_devices.sgs.size());
    out.n_ibr = static_cast<int>(case_devices.ibrs.size());
    out.excitation_enabled = case_devices.excitation_enabled;

    int offset = 0;
    double pm_sg_total = 0.0;
    double qm_sg_total = 0.0;
    double sg_mw_total = 0.0;
    double sg_mw_max = 0.0;

    // 1. Materialize SGs first (exact legacy offset ordering: SG -> IBR -> EXC -> V)
    out.sgs.resize(static_cast<size_t>(out.n_sg));
    for (int k = 0; k < out.n_sg; ++k) {
        auto& dst = out.sgs[static_cast<size_t>(k)];
        dst.spec = case_devices.sgs[static_cast<size_t>(k)];
        dst.bus_idx = net.find_bus_index(dst.spec.bus_ext);
        if (dst.bus_idx < 0) {
            err_out = "SG bus not found in network: " + std::to_string(dst.spec.bus_ext);
            return false;
        }
        const auto vc = pf.v_complex[static_cast<size_t>(dst.bus_idx)];
        const TerminalPhasor v0{vc.real(), vc.imag()};
        dst.p0_sys_pu = dst.spec.has_explicit_pq ? dst.spec.dispatch_p_sys_pu
                                                 : pf.p_gen_actual[static_cast<size_t>(dst.bus_idx)];
        dst.q0_sys_pu = dst.spec.has_explicit_pq ? dst.spec.dispatch_q_sys_pu
                                                 : pf.q_gen_actual[static_cast<size_t>(dst.bus_idx)];
        dst.state_offset = offset;

        if (dst.spec.model == SgModelType::Classical) {
            auto dev = std::make_unique<SgClassicalDevice>(dst.spec.id, dst.spec.bus_ext, dst.bus_idx,
                                                           dst.spec.classical);
            if (dev->init_equilibrium(v0, dst.p0_sys_pu, dst.q0_sys_pu, IbrMode::GFL, dst.x0, dst.u0) != OK) {
                err_out = "Failed SgClassical equilibrium at bus " + std::to_string(dst.spec.bus_ext);
                return false;
            }
            dst.nx = dev->num_states();
            dst.device = std::move(dev);
        } else {
            auto dev = std::make_unique<SgKundur6Device>(dst.spec.id, dst.spec.bus_ext, dst.bus_idx,
                                                         dst.spec.kundur6);
            if (dev->init_equilibrium(v0, dst.p0_sys_pu, dst.q0_sys_pu, IbrMode::GFL, dst.x0, dst.u0) != OK) {
                err_out = "Failed SgKundur6 equilibrium at bus " + std::to_string(dst.spec.bus_ext);
                return false;
            }
            dst.nx = dev->num_states();
            dst.device = std::move(dev);
        }

        pm_sg_total += dst.p0_sys_pu;
        qm_sg_total += dst.q0_sys_pu;
        const double sg_mw = dst.p0_sys_pu * out.system_base_mva;
        sg_mw_total += sg_mw;
        if (sg_mw > sg_mw_max) sg_mw_max = sg_mw;
        offset += dst.nx;
    }
    out.nx_sg = offset;

    // 2. Resolve IBR ratings before initializing IBR physics (needed for UniformTotal/DesignN1/post-trip)
    double total_load_mw = 0.0;
    for (int b = 0; b < nb; ++b) {
        const double pload_mw = net.buses[static_cast<size_t>(b)].p_load_pu * net.base_mva;
        if (pload_mw > 0.0) total_load_mw += pload_mw;
    }
    double ibr_p_sum_mw = 0.0;
    std::vector<double> ibr_p0(static_cast<size_t>(out.n_ibr), 0.0);
    std::vector<double> ibr_q0(static_cast<size_t>(out.n_ibr), 0.0);
    std::vector<int> ibr_bidx(static_cast<size_t>(out.n_ibr), -1);
    for (int q = 0; q < out.n_ibr; ++q) {
        const auto& ispec = case_devices.ibrs[static_cast<size_t>(q)];
        const int bidx = net.find_bus_index(ispec.bus_ext);
        if (bidx < 0) {
            err_out = "IBR bus not found in network: " + std::to_string(ispec.bus_ext);
            return false;
        }
        ibr_bidx[static_cast<size_t>(q)] = bidx;
        ibr_p0[static_cast<size_t>(q)] = ispec.has_explicit_pq ? ispec.p_sched_sys_pu
                                                               : pf.p_gen_actual[static_cast<size_t>(bidx)];
        ibr_q0[static_cast<size_t>(q)] = ispec.has_explicit_pq ? ispec.q_sched_sys_pu
                                                               : pf.q_gen_actual[static_cast<size_t>(bidx)];
        ibr_p_sum_mw += ibr_p0[static_cast<size_t>(q)] * out.system_base_mva;
    }

    out.ibrs.resize(static_cast<size_t>(out.n_ibr));
    double rating_sum = 0.0;
    double pmax_sum = 0.0;
    for (int q = 0; q < out.n_ibr; ++q) {
        auto& dst = out.ibrs[static_cast<size_t>(q)];
        dst.spec = case_devices.ibrs[static_cast<size_t>(q)];
        dst.bus_idx = ibr_bidx[static_cast<size_t>(q)];
        dst.p0_sys_pu = ibr_p0[static_cast<size_t>(q)];
        dst.q0_sys_pu = ibr_q0[static_cast<size_t>(q)];
        const double vm = std::abs(pf.v_complex[static_cast<size_t>(dst.bus_idx)]);
        const double pmw = dst.p0_sys_pu * out.system_base_mva;
        const double qmvar = dst.q0_sys_pu * out.system_base_mva;

        double mva = dst.spec.rating_mva;
        if (dst.spec.rating_rule == IbrRatingRule::Round10_125Pct) {
            mva = 10.0 * std::ceil(1.25 * std::hypot(pmw, qmvar) / 10.0);
        } else if (dst.spec.rating_rule == IbrRatingRule::DesignN1) {
            const double imax_pu = dst.spec.param_overrides.has_Imax
                                       ? dst.spec.param_overrides.values.Imax
                                       : 1.2;
            const double per_denom = dst.spec.design_seed_target * imax_pu;
            double need = 0.0;
            if (dst.spec.design_uniform_spread && out.n_ibr > 0) {
                const double duty = dst.spec.design_peak_factor * total_load_mw -
                                    (sg_mw_total - sg_mw_max);
                const double per = (duty / static_cast<double>(out.n_ibr)) *
                                   (1.0 + dst.spec.design_loss_margin);
                need = per * (1.0 + dst.spec.design_loss_margin) / (per_denom * vm);
            } else {
                const double share = (ibr_p_sum_mw > 0.0) ? (pmw / ibr_p_sum_mw) : 0.0;
                const double p_post = dst.p0_sys_pu + (sg_mw_max / out.system_base_mva) * share;
                const double s_duty_mva = out.system_base_mva * dst.spec.design_peak_factor *
                                          std::hypot(p_post, dst.q0_sys_pu);
                need = s_duty_mva / (per_denom * vm);
            }
            mva = 50.0 * std::ceil(need / 50.0);
        } else if (dst.spec.rating_rule == IbrRatingRule::UniformTotal && out.n_ibr > 0) {
            mva = case_devices.uniform_total_ibr_mva / static_cast<double>(out.n_ibr);
        }
        if (!(mva > 0.0)) mva = 100.0;
        dst.resolved_rating_mva = mva;
        rating_sum += mva;
        if (dst.spec.post_trip_pmax_mw > 0.0) pmax_sum += dst.spec.post_trip_pmax_mw;
    }

    // 3. Instantiate IBR devices and resolve post-trip schedules
    for (int q = 0; q < out.n_ibr; ++q) {
        auto& dst = out.ibrs[static_cast<size_t>(q)];
        const auto vc = pf.v_complex[static_cast<size_t>(dst.bus_idx)];
        const TerminalPhasor v0{vc.real(), vc.imag()};
        const double vm = std::hypot(v0.vr, v0.vi);

        ibr_dual_fill_default_params(dst.resolved_rating_mva, out.system_base_mva, vm,
                                     dst.p0_sys_pu, dst.q0_sys_pu, dst.resolved_params);
        apply_ibr_overrides(dst.spec.param_overrides, dst.resolved_params);

        auto dev = std::make_unique<IbrDualDevice>(dst.spec.id, dst.spec.bus_ext, dst.bus_idx,
                                                   dst.resolved_rating_mva, dst.resolved_params,
                                                   dst.spec.vi);
        const IbrMode init_mode = (dst.spec.initial_mode == IbrMode::Tripped)
                                      ? IbrMode::GFL
                                      : dst.spec.initial_mode;
        if (dev->init_equilibrium(v0, dst.p0_sys_pu, dst.q0_sys_pu, init_mode, dst.x0, dst.u0) != OK) {
            err_out = "Failed IbrDual equilibrium at bus " + std::to_string(dst.spec.bus_ext);
            return false;
        }
        if (dev->has_active_vi() && init_mode == IbrMode::GFM) {
            dst.resolved_params.E_ref0 = dst.x0[11];
            dev = std::make_unique<IbrDualDevice>(dst.spec.id, dst.spec.bus_ext, dst.bus_idx,
                                                  dst.resolved_rating_mva, dst.resolved_params,
                                                  dst.spec.vi);
        }

        dst.state_offset = offset;
        dst.nx = kIbrDualNx;
        dst.post_trip_inc = dst.spec.post_trip_inc;
        if (dst.spec.post_trip_rule == PostTripRule::Explicit) {
            dst.has_u_post_trip = true;
            dst.u_post_trip[0] = dst.spec.u_post_trip[0];
            dst.u_post_trip[1] = dst.spec.u_post_trip[1];
            dst.u_post_trip[2] = dst.spec.u_post_trip[2] > 0.0 ? dst.spec.u_post_trip[2] : vm;
        } else if (dst.spec.post_trip_rule != PostTripRule::None) {
            double w = 0.0;
            if (dst.spec.post_trip_rule == PostTripRule::RatingProportional && rating_sum > 0.0) {
                w = dst.resolved_rating_mva / rating_sum;
            } else if (dst.spec.post_trip_rule == PostTripRule::PmaxProportional && pmax_sum > 0.0) {
                w = dst.spec.post_trip_pmax_mw / pmax_sum;
            } else if (dst.spec.post_trip_rule == PostTripRule::ExplicitWeight) {
                w = dst.spec.post_trip_weight;
            }
            dst.has_u_post_trip = true;
            dst.u_post_trip[0] = dst.p0_sys_pu + w * pm_sg_total;
            dst.u_post_trip[1] = dst.spec.post_trip_reallocate_q
                                     ? (dst.q0_sys_pu + w * qm_sg_total)
                                     : dst.q0_sys_pu;
            dst.u_post_trip[2] = vm;
        }
        dst.device = std::move(dev);
        offset += kIbrDualNx;
    }
    out.nx_ibr = offset - out.nx_sg;

    // 4. Optional excitation states for Kundur6 SGs (exact legacy ordering: after IBRs)
    if (out.excitation_enabled) {
        for (int k = 0; k < out.n_sg; ++k) {
            auto& sg = out.sgs[static_cast<size_t>(k)];
            sg.exc_state_offset = offset;
            if (sg.spec.model == SgModelType::Kundur6 && sg.spec.excitation.enabled) {
                const auto vc = pf.v_complex[static_cast<size_t>(sg.bus_idx)];
                std::string exc_err;
                if (!excitation_init(sg.spec.excitation, sg.spec.kundur6, vc.real(), vc.imag(),
                                     sg.u0[1], sg.exc_params, sg.exc_x0, exc_err)) {
                    err_out = "Excitation init failed at " + sg.spec.id + ": " + exc_err;
                    return false;
                }
                sg.exc_active = true;
            }
            offset += 2;
        }
    }
    out.nx_exc = offset - out.nx_sg - out.nx_ibr;

    // 4b. Optional IEEE PSS1A states (only allocated if any Kundur6 SG has PSS enabled + active excitation)
    bool any_pss = case_devices.pss_enabled;
    for (int k = 0; k < out.n_sg; ++k) {
        if (out.sgs[static_cast<size_t>(k)].spec.pss.enabled) any_pss = true;
    }
    out.pss_enabled = (any_pss && out.excitation_enabled);
    if (out.pss_enabled) {
        for (int k = 0; k < out.n_sg; ++k) {
            auto& sg = out.sgs[static_cast<size_t>(k)];
            sg.pss_state_offset = offset;
            if (sg.spec.model == SgModelType::Kundur6 && sg.exc_active && sg.spec.pss.enabled) {
                std::string pss_err;
                if (!pss_init(sg.spec.pss, sg.pss_x0, pss_err)) {
                    err_out = "PSS init failed at " + sg.spec.id + ": " + pss_err;
                    return false;
                }
                sg.pss_params = sg.spec.pss;
                sg.pss_active = true;
            }
            offset += kSgPssNx;
        }
    }
    out.nx_pss = offset - out.nx_sg - out.nx_ibr - out.nx_exc;
    out.nx_dyn = offset;
    out.v_offset = offset;
    out.ny_total = out.nx_dyn + 2 * nb;

    // 5. Populate packed equilibrium vector y0 = [SG | IBR | EXC | PSS | V]
    out.y0.assign(static_cast<size_t>(out.ny_total), 0.0);
    for (const auto& sg : out.sgs) {
        for (int j = 0; j < sg.nx; ++j) {
            out.y0[static_cast<size_t>(sg.state_offset + j)] = sg.x0[j];
        }
        if (out.excitation_enabled && sg.exc_state_offset >= 0 && sg.exc_active) {
            out.y0[static_cast<size_t>(sg.exc_state_offset)] = sg.exc_x0[0];
            out.y0[static_cast<size_t>(sg.exc_state_offset + 1)] = sg.exc_x0[1];
        }
        if (out.pss_enabled && sg.pss_state_offset >= 0 && sg.pss_active) {
            for (int j = 0; j < kSgPssNx; ++j) {
                out.y0[static_cast<size_t>(sg.pss_state_offset + j)] = sg.pss_x0[j];
            }
        }
    }
    for (const auto& ibr : out.ibrs) {
        for (int j = 0; j < kIbrDualNx; ++j) {
            out.y0[static_cast<size_t>(ibr.state_offset + j)] = ibr.x0[j];
        }
    }
    for (int b = 0; b < nb; ++b) {
        out.y0[static_cast<size_t>(out.v_offset + 2 * b)] = pf.v_complex[static_cast<size_t>(b)].real();
        out.y0[static_cast<size_t>(out.v_offset + 2 * b + 1)] = pf.v_complex[static_cast<size_t>(b)].imag();
    }

    return true;
}

} // namespace gfl::dev
