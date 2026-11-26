#ifndef GFL_HYBRID_NETWORK_POWER_FLOW_H
#define GFL_HYBRID_NETWORK_POWER_FLOW_H

#include "gfl_hybrid/config.h"
#include "network/network_model.h"

#include <complex>
#include <string>
#include <vector>

namespace gfl::net {

struct PfPreparedSystem {
    int num_buses = 0;
    int num_lines = 0;
    int n_slack = 0;
    int n_pv = 0;
    int n_pq = 0;
    int n_delta = 0;
    int n_v = 0;
    int n_total = 0;

    std::vector<int> slack_buses;   // 1-based
    std::vector<int> pv_buses;      // 1-based
    std::vector<int> pq_buses;      // 1-based
    std::vector<int> delta_idx;     // 1-based [pv; pq]
    std::vector<int> v_idx;         // 1-based [pq]
    std::vector<int> line_from_idx; // 1-based
    std::vector<int> line_to_idx;   // 1-based

    std::vector<double> bus_data_12;
    std::vector<double> line_data_7;
    std::vector<double> ext_ids;
    std::vector<int> bus_type;

    std::vector<double> p_net, q_net, p_gen, q_gen, p_load, q_load;
    std::vector<double> g_shunt, b_shunt, v_spec, angle_spec_deg, q_min, q_max;
    std::vector<double> ybus_re, ybus_im; // nb x nb col-major
};

struct PfResult {
    bool converged = false;
    bool is_linear_approx = false;
    PfMethod method = PfMethod::NewtonRaphson;
    int iterations = 0;
    double final_mismatch_l2 = 0.0;
    double final_mismatch_inf = 0.0;
    std::vector<double> mismatch_history;

    std::vector<double> v_mag;
    std::vector<double> v_ang_rad;
    std::vector<std::complex<double>> v_complex;
    std::vector<double> p_inj, q_inj;
    std::vector<double> p_gen_actual, q_gen_actual;
    std::vector<double> line_flow_p, line_flow_q;
    std::vector<double> line_loss_p, line_loss_q;
    std::string error_message;
};

int prepare_pf_system(const NetworkModel& net, const PfConfig& cfg,
                      PfPreparedSystem& sys_out, std::string& err_out);

int calculate_power_injections(const PfPreparedSystem& sys,
                               const std::vector<double>& v_mag,
                               const std::vector<double>& v_ang,
                               std::vector<double>& p_calc,
                               std::vector<double>& q_calc);

int solve_power_flow(const NetworkModel& net, const PfConfig& cfg, PfResult& res_out);

} // namespace gfl::net

#endif // GFL_HYBRID_NETWORK_POWER_FLOW_H
