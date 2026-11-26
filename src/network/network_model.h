#ifndef GFL_HYBRID_NETWORK_MODEL_H
#define GFL_HYBRID_NETWORK_MODEL_H

#include "gfl_hybrid/types.h"

#include <complex>
#include <string>
#include <vector>

namespace gfl::net {

struct BusSpec {
    int ext_id = 0;
    BusType type = BusType::PQ;
    double v_spec_pu = 1.0;
    double angle_spec_deg = 0.0;
    double p_gen_pu = 0.0;
    double q_gen_pu = 0.0;
    double p_load_pu = 0.0;
    double q_load_pu = 0.0;
    double g_shunt_pu = 0.0;
    double b_shunt_pu = 0.0;
    double q_min_pu = -1e30;
    double q_max_pu = 1e30;
};

struct BranchSpec {
    int from_ext = 0;
    int to_ext = 0;
    double r_pu = 0.0;
    double x_pu = 0.0;
    double b_total_pu = 0.0;
    double tap_ratio = 1.0;
    double shift_deg = 0.0;
    int status = 1;
};

struct NetworkModel {
    std::string name = "N-Bus Power Flow System";
    double base_mva = 100.0;
    double f_base_hz = 60.0;
    double v_base_kv = 230.0;

    std::vector<BusSpec> buses;
    std::vector<BranchSpec> branches;

    // Optional raw PF table & MATPOWER matrices (column-major) when loaded from legacy bridges,
    // enabling bit-exact parity where PF and dynamic load tables differ subtly.
    bool has_raw_pf_tables = false;
    std::vector<double> raw_pf_bus_12;   // nb * 12 col-major
    std::vector<double> raw_pf_line_7;   // nl * 7 col-major

    bool has_mpc_tables = false;
    std::vector<double> mpc_bus_13;      // nb * 13 col-major
    std::vector<double> mpc_branch_13;   // nl * 13 col-major
    std::vector<double> mpc_gen_21;      // ng * 21 col-major
    int num_mpc_gen = 0;

    int num_buses() const { return static_cast<int>(buses.size()); }
    int num_branches() const { return static_cast<int>(branches.size()); }
    int find_bus_index(int ext_id) const;

    // Scale series branch impedances by k_Z (r *= k_Z, x *= k_Z), keeping b_total, tap, shift, shunts intact.
    void scale_series_impedance(double k_z);

    // Synchronize buses/branches -> raw PF / MPC arrays if not using explicit legacy tables.
    void sync_tables_from_specs();

    // Build dynamic Ybus (complex nb x nb column-major) matching build_ybus_local expression-for-expression:
    // constant-power load converted at V0: conj(Sload/baseMVA) / (|V0|^2 + eps).
    void build_dynamic_ybus(const std::vector<std::complex<double>>& V0,
                            std::vector<std::complex<double>>& Y_out,
                            const std::vector<char>* branch_open = nullptr,
                            const std::vector<double>* load_scale = nullptr) const;
};

} // namespace gfl::net

#endif // GFL_HYBRID_NETWORK_MODEL_H
