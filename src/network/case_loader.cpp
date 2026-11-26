#include "network/case_loader.h"
#include "network/json_reader.h"

#include <cctype>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace gfl::net {

namespace {

inline double mcol(const std::vector<double>& m, int rows, int r1, int c1) {
    return m[static_cast<size_t>(c1 - 1) * static_cast<size_t>(rows) +
             static_cast<size_t>(r1 - 1)];
}

bool decode_flat_hex_or_num(const JsonValue* blk, int expected_rows, int cols,
                            int& out_rows, std::vector<double>& out) {
    if (!blk || blk->type != JsonValue::Array) return false;
    const JsonValue* flat = nullptr;
    if (blk->arr_val.size() == 1 && blk->arr_val[0].type == JsonValue::Array) {
        flat = &blk->arr_val[0];
    } else {
        flat = blk;
    }
    if (!flat) return false;
    const size_t sz = flat->arr_val.size();
    if (sz == 0 || (sz % static_cast<size_t>(cols)) != 0) return false;
    out_rows = static_cast<int>(sz / static_cast<size_t>(cols));
    if (expected_rows > 0 && out_rows != expected_rows) return false;
    out.resize(sz);
    for (size_t i = 0; i < sz; ++i) {
        if (!flat->arr_val[i].as_number(out[i])) return false;
    }
    return true;
}

bool parse_legacy_case(const JsonValue& root, NetworkModel& out, std::string& err_out) {
    out = NetworkModel{};
    if (const auto* bm = root.find("baseMVA")) bm->as_number(out.base_mva);
    int nb = 0, nl = 0;
    if (const auto* nbv = root.find("nb")) nbv->as_int(nb);
    if (const auto* nlv = root.find("nl")) nlv->as_int(nl);

    if (const auto* meta = root.find("meta")) {
        if (const auto* sn = meta->find("system_name")) sn->as_string(out.name);
    }

    if (const auto* pfc = root.find("pf_case")) {
        int rows_b = 0, rows_l = 0;
        if (decode_flat_hex_or_num(pfc->find("bus_data"), nb, 12, rows_b, out.raw_pf_bus_12) &&
            decode_flat_hex_or_num(pfc->find("line_data"), nl, 7, rows_l, out.raw_pf_line_7)) {
            out.has_raw_pf_tables = true;
            nb = rows_b;
            nl = rows_l;
        }
        if (const auto* bv = pfc->find("base_values")) {
            if (const auto* vb = bv->find("V_base_kV")) vb->as_number(out.v_base_kv);
            if (const auto* fb = bv->find("frequency_Hz")) fb->as_number(out.f_base_hz);
        }
    }

    if (const auto* mpc = root.find("mpc")) {
        int rows_b = 0, rows_l = 0, rows_g = 0;
        if (decode_flat_hex_or_num(mpc->find("bus"), nb, 13, rows_b, out.mpc_bus_13) &&
            decode_flat_hex_or_num(mpc->find("branch"), nl, 13, rows_l, out.mpc_branch_13)) {
            out.has_mpc_tables = true;
            nb = rows_b;
            nl = rows_l;
        }
        if (decode_flat_hex_or_num(mpc->find("gen"), 0, 21, rows_g, out.mpc_gen_21)) {
            out.num_mpc_gen = rows_g;
        }
    }

    if (nb <= 0 || nl <= 0) {
        err_out = "legacy case.json missing valid nb/nl or pf_case/mpc blocks";
        return false;
    }

    out.buses.resize(static_cast<size_t>(nb));
    for (int r = 1; r <= nb; ++r) {
        BusSpec& b = out.buses[static_cast<size_t>(r - 1)];
        if (out.has_raw_pf_tables) {
            b.ext_id = static_cast<int>(std::llround(mcol(out.raw_pf_bus_12, nb, r, 1)));
            b.type = static_cast<BusType>(static_cast<int>(std::llround(mcol(out.raw_pf_bus_12, nb, r, 2))));
            b.v_spec_pu = mcol(out.raw_pf_bus_12, nb, r, 3);
            b.angle_spec_deg = mcol(out.raw_pf_bus_12, nb, r, 4);
            b.p_gen_pu = mcol(out.raw_pf_bus_12, nb, r, 5);
            b.q_gen_pu = mcol(out.raw_pf_bus_12, nb, r, 6);
            b.p_load_pu = mcol(out.raw_pf_bus_12, nb, r, 7);
            b.q_load_pu = mcol(out.raw_pf_bus_12, nb, r, 8);
            b.g_shunt_pu = mcol(out.raw_pf_bus_12, nb, r, 9);
            b.b_shunt_pu = mcol(out.raw_pf_bus_12, nb, r, 10);
            b.q_min_pu = mcol(out.raw_pf_bus_12, nb, r, 11);
            b.q_max_pu = mcol(out.raw_pf_bus_12, nb, r, 12);
        } else if (out.has_mpc_tables) {
            b.ext_id = static_cast<int>(std::llround(mcol(out.mpc_bus_13, nb, r, 1)));
            const int mt = static_cast<int>(std::llround(mcol(out.mpc_bus_13, nb, r, 2)));
            b.type = (mt == 3) ? BusType::Slack : (mt == 2 ? BusType::PV : BusType::PQ);
            b.v_spec_pu = mcol(out.mpc_bus_13, nb, r, 8);
            b.angle_spec_deg = mcol(out.mpc_bus_13, nb, r, 9);
            b.p_load_pu = mcol(out.mpc_bus_13, nb, r, 3) / out.base_mva;
            b.q_load_pu = mcol(out.mpc_bus_13, nb, r, 4) / out.base_mva;
            b.g_shunt_pu = mcol(out.mpc_bus_13, nb, r, 5) / out.base_mva;
            b.b_shunt_pu = mcol(out.mpc_bus_13, nb, r, 6) / out.base_mva;
        }
    }

    out.branches.resize(static_cast<size_t>(nl));
    for (int k = 1; k <= nl; ++k) {
        BranchSpec& br = out.branches[static_cast<size_t>(k - 1)];
        if (out.has_raw_pf_tables) {
            br.from_ext = static_cast<int>(std::llround(mcol(out.raw_pf_line_7, nl, k, 1)));
            br.to_ext = static_cast<int>(std::llround(mcol(out.raw_pf_line_7, nl, k, 2)));
            br.r_pu = mcol(out.raw_pf_line_7, nl, k, 3);
            br.x_pu = mcol(out.raw_pf_line_7, nl, k, 4);
            br.b_total_pu = 2.0 * mcol(out.raw_pf_line_7, nl, k, 5);
            br.tap_ratio = mcol(out.raw_pf_line_7, nl, k, 6);
            br.shift_deg = mcol(out.raw_pf_line_7, nl, k, 7);
            br.status = out.has_mpc_tables
                ? static_cast<int>(std::llround(mcol(out.mpc_branch_13, nl, k, 11)))
                : 1;
        } else if (out.has_mpc_tables) {
            br.from_ext = static_cast<int>(std::llround(mcol(out.mpc_branch_13, nl, k, 1)));
            br.to_ext = static_cast<int>(std::llround(mcol(out.mpc_branch_13, nl, k, 2)));
            br.r_pu = mcol(out.mpc_branch_13, nl, k, 3);
            br.x_pu = mcol(out.mpc_branch_13, nl, k, 4);
            br.b_total_pu = mcol(out.mpc_branch_13, nl, k, 5);
            double tp = mcol(out.mpc_branch_13, nl, k, 9);
            br.tap_ratio = (tp == 0.0) ? 1.0 : tp;
            br.shift_deg = mcol(out.mpc_branch_13, nl, k, 10);
            br.status = static_cast<int>(std::llround(mcol(out.mpc_branch_13, nl, k, 11)));
        }
    }
    return true;
}

bool parse_clean_network(const JsonValue& root, NetworkModel& out, std::string& err_out) {
    out = NetworkModel{};
    if (const auto* s = root.find("system_name")) s->as_string(out.name);
    else if (const auto* s2 = root.find("name")) s2->as_string(out.name);

    if (const auto* v = root.find("base_mva")) v->as_number(out.base_mva);
    if (const auto* v = root.find("f_base_hz")) v->as_number(out.f_base_hz);
    if (const auto* v = root.find("v_base_kv")) v->as_number(out.v_base_kv);

    const auto* buses = root.find("buses");
    const auto* branches = root.find("branches");
    if (!buses || buses->type != JsonValue::Array || buses->arr_val.empty()) {
        err_out = "network.json missing non-empty 'buses' array";
        return false;
    }
    if (!branches || branches->type != JsonValue::Array || branches->arr_val.empty()) {
        err_out = "network.json missing non-empty 'branches' array";
        return false;
    }

    for (const auto& jb : buses->arr_val) {
        if (jb.type != JsonValue::Object) {
            err_out = "bus entry must be a JSON object";
            return false;
        }
        BusSpec b;
        if (!jb.find("id") || !jb.find("id")->as_int(b.ext_id)) {
            err_out = "bus entry missing integer 'id'";
            return false;
        }
        if (const auto* tv = jb.find("type")) {
            std::string ts;
            int ti = 3;
            if (tv->as_string(ts)) {
                for (char& ch : ts) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ts == "slack") b.type = BusType::Slack;
                else if (ts == "pv") b.type = BusType::PV;
                else b.type = BusType::PQ;
            } else if (tv->as_int(ti)) {
                b.type = static_cast<BusType>(ti);
            }
        }
        if (const auto* v = jb.find("v_spec_pu")) v->as_number(b.v_spec_pu);
        if (const auto* v = jb.find("angle_spec_deg")) v->as_number(b.angle_spec_deg);
        if (const auto* v = jb.find("p_gen_pu")) v->as_number(b.p_gen_pu);
        if (const auto* v = jb.find("q_gen_pu")) v->as_number(b.q_gen_pu);
        if (const auto* v = jb.find("p_load_pu")) v->as_number(b.p_load_pu);
        if (const auto* v = jb.find("q_load_pu")) v->as_number(b.q_load_pu);
        if (const auto* v = jb.find("g_shunt_pu")) v->as_number(b.g_shunt_pu);
        if (const auto* v = jb.find("b_shunt_pu")) v->as_number(b.b_shunt_pu);
        if (const auto* v = jb.find("q_min_pu")) v->as_number(b.q_min_pu);
        if (const auto* v = jb.find("q_max_pu")) v->as_number(b.q_max_pu);
        out.buses.push_back(b);
    }

    for (const auto& jbr : branches->arr_val) {
        if (jbr.type != JsonValue::Object) {
            err_out = "branch entry must be a JSON object";
            return false;
        }
        BranchSpec br;
        if (!jbr.find("from") || !jbr.find("from")->as_int(br.from_ext) ||
            !jbr.find("to") || !jbr.find("to")->as_int(br.to_ext)) {
            err_out = "branch entry missing 'from'/'to' bus ids";
            return false;
        }
        if (const auto* v = jbr.find("r_pu")) v->as_number(br.r_pu);
        if (const auto* v = jbr.find("x_pu")) v->as_number(br.x_pu);
        if (const auto* v = jbr.find("b_total_pu")) v->as_number(br.b_total_pu);
        if (const auto* v = jbr.find("b_pu")) v->as_number(br.b_total_pu);
        if (const auto* v = jbr.find("tap_ratio")) v->as_number(br.tap_ratio);
        if (br.tap_ratio == 0.0) br.tap_ratio = 1.0;
        if (const auto* v = jbr.find("shift_deg")) v->as_number(br.shift_deg);
        if (const auto* v = jbr.find("status")) v->as_int(br.status);
        out.branches.push_back(br);
    }

    // Optional bit-exact raw PF / MPC override tables stored alongside clean declarative lists
    const int nb = out.num_buses();
    const int nl = out.num_branches();
    if (const auto* pfc = root.find("raw_pf_tables")) {
        int rb = 0, rl = 0;
        if (decode_flat_hex_or_num(pfc->find("bus_data_12"), nb, 12, rb, out.raw_pf_bus_12) &&
            decode_flat_hex_or_num(pfc->find("line_data_7"), nl, 7, rl, out.raw_pf_line_7)) {
            out.has_raw_pf_tables = true;
        }
    }
    if (const auto* mpc = root.find("raw_mpc_tables")) {
        int rb = 0, rl = 0, rg = 0;
        if (decode_flat_hex_or_num(mpc->find("bus_13"), nb, 13, rb, out.mpc_bus_13) &&
            decode_flat_hex_or_num(mpc->find("branch_13"), nl, 13, rl, out.mpc_branch_13)) {
            out.has_mpc_tables = true;
        }
        if (decode_flat_hex_or_num(mpc->find("gen_21"), 0, 21, rg, out.mpc_gen_21)) {
            out.num_mpc_gen = rg;
        }
    }

    out.sync_tables_from_specs();
    return true;
}

} // namespace

bool load_network_from_json_string(const std::string& text, NetworkModel& out, std::string& err_out) {
    JsonValue root;
    if (!parse_json(text, root, err_out)) return false;
    if (root.type != JsonValue::Object) {
        err_out = "network JSON root must be an object";
        return false;
    }
    if (root.find("buses") != nullptr) {
        return parse_clean_network(root, out, err_out);
    }
    if (root.find("pf_case") != nullptr || root.find("mpc") != nullptr) {
        return parse_legacy_case(root, out, err_out);
    }
    err_out = "unrecognized network JSON schema";
    return false;
}

bool load_network_from_json_file(const std::string& path, NetworkModel& out, std::string& err_out) {
    JsonValue root;
    if (!parse_json_file(path, root, err_out)) return false;
    if (root.type != JsonValue::Object) {
        err_out = "network JSON root must be an object";
        return false;
    }
    if (root.find("buses") != nullptr) {
        return parse_clean_network(root, out, err_out);
    }
    if (root.find("pf_case") != nullptr || root.find("mpc") != nullptr) {
        return parse_legacy_case(root, out, err_out);
    }
    err_out = "unrecognized network JSON schema in " + path;
    return false;
}

} // namespace gfl::net
