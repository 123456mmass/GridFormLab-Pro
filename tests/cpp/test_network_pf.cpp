#include "network/case_loader.h"
#include "network/power_flow.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;

#define CHECK_MSG(cond, ...)                                                \
    do {                                                                    \
        if (cond) { ++g_pass; }                                             \
        else { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
               std::printf(__VA_ARGS__); std::printf("\n"); }               \
    } while (0)

static gfl::net::NetworkModel make_ieee9_network() {
    gfl::net::NetworkModel net;
    net.name = "WSCC 9-Bus Hybrid Test";
    net.base_mva = 100.0;
    net.f_base_hz = 60.0;
    net.v_base_kv = 230.0;
    net.buses = {
        {1, gfl::BusType::Slack, 1.040, 0.0, 0.7164, 0.2705, 0.0, 0.0, 0.0, 0.0, -3.0, 3.0},
        {2, gfl::BusType::PV,    1.025, 0.0, 1.6300, 0.0665, 0.0, 0.0, 0.0, 0.0, -3.0, 3.0},
        {3, gfl::BusType::PV,    1.025, 0.0, 0.8500,-0.1086, 0.0, 0.0, 0.0, 0.0, -3.0, 3.0},
        {4, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    0.0, 0.0, 0.0, 0.0, -1e30, 1e30},
        {5, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    1.25, 0.50, 0.0, 0.0, -1e30, 1e30},
        {6, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    0.90, 0.30, 0.0, 0.0, -1e30, 1e30},
        {7, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    0.0, 0.0, 0.0, 0.0, -1e30, 1e30},
        {8, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    1.00, 0.35, 0.0, 0.0, -1e30, 1e30},
        {9, gfl::BusType::PQ,    1.000, 0.0, 0.0,    0.0,    0.0, 0.0, 0.0, 0.0, -1e30, 1e30}
    };
    net.branches = {
        {1, 4, 0.0000, 0.0576, 0.000, 1.0, 0.0, 1},
        {4, 5, 0.0100, 0.0850, 0.176, 1.0, 0.0, 1},
        {5, 7, 0.0320, 0.1610, 0.306, 1.0, 0.0, 1},
        {7, 2, 0.0000, 0.0625, 0.000, 1.0, 0.0, 1},
        {7, 8, 0.0085, 0.0720, 0.149, 1.0, 0.0, 1},
        {8, 9, 0.0119, 0.1008, 0.209, 1.0, 0.0, 1},
        {9, 3, 0.0000, 0.0586, 0.000, 1.0, 0.0, 1},
        {9, 6, 0.0390, 0.1700, 0.358, 1.0, 0.0, 1},
        {6, 4, 0.0170, 0.0920, 0.158, 1.0, 0.0, 1}
    };
    net.sync_tables_from_specs();
    return net;
}

static void verify_all_pf_methods(const gfl::net::NetworkModel& net, const char* label) {
    gfl::PfConfig nr_cfg;
    nr_cfg.method = gfl::PfMethod::NewtonRaphson;
    nr_cfg.tol = 1e-12;
    gfl::net::PfResult nr;
    CHECK_MSG(gfl::net::solve_power_flow(net, nr_cfg, nr) == gfl::OK && nr.converged,
              "%s NR failed: %s", label, nr.error_message.c_str());

    const gfl::PfMethod ac_methods[] = {
        gfl::PfMethod::DampedNewton,
        gfl::PfMethod::GaussSeidel,
        gfl::PfMethod::FastDecoupledXB,
        gfl::PfMethod::FastDecoupledBX
    };
    for (gfl::PfMethod m : ac_methods) {
        gfl::PfConfig cfg;
        cfg.method = m;
        cfg.tol = 1e-10;
        gfl::net::PfResult res;
        const int rc = gfl::net::solve_power_flow(net, cfg, res);
        CHECK_MSG(rc == gfl::OK && res.converged, "%s %s failed (it=%d l2=%.3e msg=%s)",
                  label, gfl::pf_method_name(m), res.iterations, res.final_mismatch_l2,
                  res.error_message.c_str());
        double max_dv = 0.0, max_da = 0.0;
        for (size_t i = 0; i < nr.v_mag.size(); ++i) {
            max_dv = std::max(max_dv, std::fabs(res.v_mag[i] - nr.v_mag[i]));
            max_da = std::max(max_da, std::fabs(res.v_ang_rad[i] - nr.v_ang_rad[i]));
        }
        CHECK_MSG(max_dv < 1e-8 && max_da < 1e-8, "%s %s diff dv=%.3e da=%.3e",
                  label, gfl::pf_method_name(m), max_dv, max_da);
        std::printf("  [%s | %-18s] it=%4d l2=%.2e dv=%.2e da=%.2e\n",
                    label, gfl::pf_method_name(m), res.iterations,
                    res.final_mismatch_l2, max_dv, max_da);
    }

    gfl::PfConfig dc_cfg;
    dc_cfg.method = gfl::PfMethod::DcPowerFlow;
    gfl::net::PfResult dc;
    CHECK_MSG(gfl::net::solve_power_flow(net, dc_cfg, dc) == gfl::OK && dc.converged && dc.is_linear_approx,
              "%s DCPF failed: %s", label, dc.error_message.c_str());
    std::printf("  [%s | %-18s] it=%4d l2=%.2e (linear approx)\n",
                label, gfl::pf_method_name(dc.method), dc.iterations, dc.final_mismatch_l2);
}

int main() {
    const auto ieee9 = make_ieee9_network();
    verify_all_pf_methods(ieee9, "IEEE9");

    // Test stressed weak grid on IEEE9 (k_Z = 2.0): DampedNewton must handle cleanly
    auto weak9 = ieee9;
    weak9.scale_series_impedance(2.0);
    gfl::PfConfig dcfg;
    dcfg.method = gfl::PfMethod::DampedNewton;
    dcfg.tol = 1e-12;
    gfl::net::PfResult dw;
    CHECK_MSG(gfl::net::solve_power_flow(weak9, dcfg, dw) == gfl::OK && dw.converged,
              "IEEE9 weak k_Z=2.0 DampedNewton failed: %s", dw.error_message.c_str());

    const std::string legacy14 = "C:/Users/LAB407/Desktop/Project/GridFormLab-GFM/sample/case_ieee14_1sg4ibr.json";
    if (std::ifstream(legacy14).good()) {
        gfl::net::NetworkModel net14;
        std::string err;
        CHECK_MSG(gfl::net::load_network_from_json_file(legacy14, net14, err),
                  "load ieee14: %s", err.c_str());
        verify_all_pf_methods(net14, "IEEE14");
    }

    const std::string legacy39 = "C:/Users/LAB407/Desktop/Project/GridFormLab-GFM/sample/case_5sg5ibr.json";
    if (std::ifstream(legacy39).good()) {
        gfl::net::NetworkModel net39;
        std::string err;
        CHECK_MSG(gfl::net::load_network_from_json_file(legacy39, net39, err),
                  "load ne39: %s", err.c_str());
        verify_all_pf_methods(net39, "NE39");
    }

    std::printf("test_network_pf: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
