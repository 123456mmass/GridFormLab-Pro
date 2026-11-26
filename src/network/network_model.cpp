#include "network/network_model.h"

#include <cmath>
#include <complex>
#include <cstddef>

namespace gfl::net {

namespace {

inline double deg2rad(double d) { return d * 0.017453292519943295; }

inline double col_at(const double* m, int rows, int r1, int c1) {
    return m[static_cast<size_t>(c1 - 1) * static_cast<size_t>(rows) +
             static_cast<size_t>(r1 - 1)];
}

inline double& col_ref(double* m, int rows, int r1, int c1) {
    return m[static_cast<size_t>(c1 - 1) * static_cast<size_t>(rows) +
             static_cast<size_t>(r1 - 1)];
}

inline std::complex<double>& yat(std::vector<std::complex<double>>& Y, int nb, int r1, int c1) {
    return Y[static_cast<size_t>(c1 - 1) * static_cast<size_t>(nb) +
             static_cast<size_t>(r1 - 1)];
}

} // namespace

int NetworkModel::find_bus_index(int ext_id) const {
    for (int b = 0; b < static_cast<int>(buses.size()); ++b) {
        if (buses[static_cast<size_t>(b)].ext_id == ext_id) return b;
    }
    return -1;
}

void NetworkModel::scale_series_impedance(double k_z) {
    for (auto& br : branches) {
        br.r_pu *= k_z;
        br.x_pu *= k_z;
    }
    const int nl = num_branches();
    if (has_raw_pf_tables && static_cast<int>(raw_pf_line_7.size()) == 7 * nl) {
        for (int k = 1; k <= nl; ++k) {
            col_ref(raw_pf_line_7.data(), nl, k, 3) *= k_z;
            col_ref(raw_pf_line_7.data(), nl, k, 4) *= k_z;
        }
    }
    if (has_mpc_tables && static_cast<int>(mpc_branch_13.size()) == 13 * nl) {
        for (int k = 1; k <= nl; ++k) {
            col_ref(mpc_branch_13.data(), nl, k, 3) *= k_z;
            col_ref(mpc_branch_13.data(), nl, k, 4) *= k_z;
        }
    }
}

void NetworkModel::sync_tables_from_specs() {
    const int nb = num_buses();
    const int nl = num_branches();
    raw_pf_bus_12.assign(static_cast<size_t>(12) * static_cast<size_t>(nb), 0.0);
    for (int r = 1; r <= nb; ++r) {
        const BusSpec& b = buses[static_cast<size_t>(r - 1)];
        col_ref(raw_pf_bus_12.data(), nb, r, 1) = static_cast<double>(b.ext_id);
        col_ref(raw_pf_bus_12.data(), nb, r, 2) = static_cast<double>(static_cast<int>(b.type));
        col_ref(raw_pf_bus_12.data(), nb, r, 3) = b.v_spec_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 4) = b.angle_spec_deg;
        col_ref(raw_pf_bus_12.data(), nb, r, 5) = b.p_gen_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 6) = b.q_gen_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 7) = b.p_load_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 8) = b.q_load_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 9) = b.g_shunt_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 10) = b.b_shunt_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 11) = b.q_min_pu;
        col_ref(raw_pf_bus_12.data(), nb, r, 12) = b.q_max_pu;
    }
    raw_pf_line_7.assign(static_cast<size_t>(7) * static_cast<size_t>(nl), 0.0);
    for (int k = 1; k <= nl; ++k) {
        const BranchSpec& br = branches[static_cast<size_t>(k - 1)];
        const double tap = (br.tap_ratio == 0.0) ? 1.0 : br.tap_ratio;
        col_ref(raw_pf_line_7.data(), nl, k, 1) = static_cast<double>(br.from_ext);
        col_ref(raw_pf_line_7.data(), nl, k, 2) = static_cast<double>(br.to_ext);
        col_ref(raw_pf_line_7.data(), nl, k, 3) = br.r_pu;
        col_ref(raw_pf_line_7.data(), nl, k, 4) = br.x_pu;
        col_ref(raw_pf_line_7.data(), nl, k, 5) = br.b_total_pu * 0.5;
        col_ref(raw_pf_line_7.data(), nl, k, 6) = tap;
        col_ref(raw_pf_line_7.data(), nl, k, 7) = br.shift_deg;
    }
    has_raw_pf_tables = true;

    if (!has_mpc_tables) {
        mpc_bus_13.assign(static_cast<size_t>(13) * static_cast<size_t>(nb), 0.0);
        for (int r = 1; r <= nb; ++r) {
            const BusSpec& b = buses[static_cast<size_t>(r - 1)];
            col_ref(mpc_bus_13.data(), nb, r, 1) = static_cast<double>(b.ext_id);
            const double mtype = (b.type == BusType::Slack) ? 3.0
                               : (b.type == BusType::PV) ? 2.0 : 1.0;
            col_ref(mpc_bus_13.data(), nb, r, 2) = mtype;
            col_ref(mpc_bus_13.data(), nb, r, 3) = b.p_load_pu * base_mva;
            col_ref(mpc_bus_13.data(), nb, r, 4) = b.q_load_pu * base_mva;
            col_ref(mpc_bus_13.data(), nb, r, 5) = b.g_shunt_pu * base_mva;
            col_ref(mpc_bus_13.data(), nb, r, 6) = b.b_shunt_pu * base_mva;
            col_ref(mpc_bus_13.data(), nb, r, 8) = b.v_spec_pu;
            col_ref(mpc_bus_13.data(), nb, r, 9) = b.angle_spec_deg;
            col_ref(mpc_bus_13.data(), nb, r, 10) = v_base_kv;
        }
        mpc_branch_13.assign(static_cast<size_t>(13) * static_cast<size_t>(nl), 0.0);
        for (int k = 1; k <= nl; ++k) {
            const BranchSpec& br = branches[static_cast<size_t>(k - 1)];
            col_ref(mpc_branch_13.data(), nl, k, 1) = static_cast<double>(br.from_ext);
            col_ref(mpc_branch_13.data(), nl, k, 2) = static_cast<double>(br.to_ext);
            col_ref(mpc_branch_13.data(), nl, k, 3) = br.r_pu;
            col_ref(mpc_branch_13.data(), nl, k, 4) = br.x_pu;
            col_ref(mpc_branch_13.data(), nl, k, 5) = br.b_total_pu;
            col_ref(mpc_branch_13.data(), nl, k, 9) = br.tap_ratio;
            col_ref(mpc_branch_13.data(), nl, k, 10) = br.shift_deg;
            col_ref(mpc_branch_13.data(), nl, k, 11) = static_cast<double>(br.status);
        }
        has_mpc_tables = true;
    }
}

void NetworkModel::build_dynamic_ybus(const std::vector<std::complex<double>>& V0,
                                      std::vector<std::complex<double>>& Y_out,
                                      const std::vector<char>* branch_open,
                                      const std::vector<double>* load_scale) const {
    using cdouble = std::complex<double>;
    const int nb = num_buses();
    const int nl = num_branches();
    Y_out.assign(static_cast<size_t>(nb) * static_cast<size_t>(nb), cdouble(0.0, 0.0));

    const bool use_mpc = has_mpc_tables &&
                         static_cast<int>(mpc_bus_13.size()) == 13 * nb &&
                         static_cast<int>(mpc_branch_13.size()) == 13 * nl;

    for (int k = 1; k <= nl; ++k) {
        const int br_status = use_mpc ? static_cast<int>(col_at(mpc_branch_13.data(), nl, k, 11))
                                      : branches[static_cast<size_t>(k - 1)].status;
        if (br_status == 0) continue;
        if (branch_open && static_cast<size_t>(k) <= branch_open->size() &&
            (*branch_open)[static_cast<size_t>(k - 1)] != 0) {
            continue;
        }
        const double fid = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 1)
                                   : static_cast<double>(branches[static_cast<size_t>(k - 1)].from_ext);
        const double tid = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 2)
                                   : static_cast<double>(branches[static_cast<size_t>(k - 1)].to_ext);
        int i = 0, j = 0;
        for (int b = 1; b <= nb; ++b) {
            const double id = use_mpc ? col_at(mpc_bus_13.data(), nb, b, 1)
                                      : static_cast<double>(buses[static_cast<size_t>(b - 1)].ext_id);
            if (i == 0 && id == fid) i = b;
            if (j == 0 && id == tid) j = b;
        }
        if (i == 0 || j == 0) continue;

        const double r = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 3)
                                 : branches[static_cast<size_t>(k - 1)].r_pu;
        const double x = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 4)
                                 : branches[static_cast<size_t>(k - 1)].x_pu;
        const double bcap = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 5)
                                    : branches[static_cast<size_t>(k - 1)].b_total_pu;
        double tap = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 9)
                             : branches[static_cast<size_t>(k - 1)].tap_ratio;
        const double shift = use_mpc ? col_at(mpc_branch_13.data(), nl, k, 10)
                                     : branches[static_cast<size_t>(k - 1)].shift_deg;
        if (tap == 0.0) tap = 1.0;

        const cdouble a(tap * std::cos(deg2rad(shift)),
                        tap * std::sin(deg2rad(shift)));
        const cdouble yser = 1.0 / cdouble(r, x);
        yat(Y_out, nb, i, i) += yser / (a * std::conj(a)) + cdouble(0.0, bcap / 2.0);
        yat(Y_out, nb, j, j) += yser + cdouble(0.0, bcap / 2.0);
        yat(Y_out, nb, i, j) -= yser / std::conj(a);
        yat(Y_out, nb, j, i) -= yser / a;
    }

    for (int b = 1; b <= nb; ++b) {
        const double gs = use_mpc ? col_at(mpc_bus_13.data(), nb, b, 5)
                                  : buses[static_cast<size_t>(b - 1)].g_shunt_pu * base_mva;
        const double bs = use_mpc ? col_at(mpc_bus_13.data(), nb, b, 6)
                                  : buses[static_cast<size_t>(b - 1)].b_shunt_pu * base_mva;
        yat(Y_out, nb, b, b) += cdouble(gs, bs) / base_mva;
    }

    // Constant-power load converted at initial V0: conj(S/baseMVA) / (|V0|^2 + eps)
    for (int b = 1; b <= nb; ++b) {
        double pd = use_mpc ? col_at(mpc_bus_13.data(), nb, b, 3)
                            : buses[static_cast<size_t>(b - 1)].p_load_pu * base_mva;
        double qd = use_mpc ? col_at(mpc_bus_13.data(), nb, b, 4)
                            : buses[static_cast<size_t>(b - 1)].q_load_pu * base_mva;
        if (load_scale && static_cast<size_t>(b) <= load_scale->size()) {
            const double scale = (*load_scale)[static_cast<size_t>(b - 1)];
            pd *= scale;
            qd *= scale;
        }
        const cdouble Sload(pd, qd);
        const double vm2 = std::norm(V0[static_cast<size_t>(b - 1)]);
        const cdouble Yload = std::conj(Sload / base_mva) /
                              cdouble(vm2 + 2.220446049250313e-16, 0.0);
        yat(Y_out, nb, b, b) += Yload;
    }
}

} // namespace gfl::net
