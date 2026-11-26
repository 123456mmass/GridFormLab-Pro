#include "analysis/boundary_equilibrium.h"
#include "analysis/gfm_gfl_ratio.h"
#include "analysis/port_splitter.h"
#include "devices/device_registry.h"
#include "network/case_loader.h"
#include "network/network_model.h"
#include "network/power_flow.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* name) {
    if (cond) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL: %s\n", name);
    }
}

void make_2sg2ibr_grid(gfl::net::NetworkModel& net, gfl::dev::CaseDevices& devs) {
    net = gfl::net::NetworkModel{};
    net.base_mva = 100.0;
    net.f_base_hz = 60.0;
    net.v_base_kv = 230.0;
    net.buses = {
        {1, gfl::BusType::Slack, 1.03, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {2, gfl::BusType::PV,    1.02, 0.0, 1.2, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {3, gfl::BusType::PV,    1.01, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {4, gfl::BusType::PV,    1.01, 0.0, 0.9, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {5, gfl::BusType::PQ,    1.00, 0.0, 0.0, 0.0, 3.8, 0.5, 0.0, 0.0, -10.0, 10.0}
    };
    net.branches = {
        {1, 5, 0.01, 0.12, 0.02, 1.0, 0.0, 1},
        {2, 5, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {3, 5, 0.01, 0.12, 0.02, 1.0, 0.0, 1},
        {4, 5, 0.01, 0.12, 0.02, 1.0, 0.0, 1},
        {2, 3, 0.01, 0.15, 0.02, 1.0, 0.0, 1},
        {3, 4, 0.01, 0.15, 0.02, 1.0, 0.0, 1}
    };

    devs = gfl::dev::CaseDevices{};
    devs.system_base_mva = 100.0;
    devs.f_base_hz = 60.0;
    // Two Kundur6 SGs (tripping SG0 leaves SG1 online to participate in M1/M2 droop sharing)
    gfl::dev::SgDeviceSpec sg0;
    sg0.id = "SG1";
    sg0.model = gfl::SgModelType::Kundur6;
    sg0.bus_ext = 1;
    sg0.kundur6.system_base_MVA = 100.0;
    sg0.kundur6.system_voltage_base_kV = 230.0;
    sg0.kundur6.machine.Mbase_MVA = 250.0;
    sg0.kundur6.machine.H = 4.0;
    gfl::dev::sg_kundur6_machine_derive(sg0.kundur6.machine);
    sg0.kundur6.control.Pmax_pu = 1.2;

    gfl::dev::SgDeviceSpec sg1 = sg0;
    sg1.id = "SG2";
    sg1.bus_ext = 2;
    sg1.kundur6.machine.Mbase_MVA = 350.0;
    gfl::dev::sg_kundur6_machine_derive(sg1.kundur6.machine);

    devs.sgs = {sg0, sg1};

    for (int i = 0; i < 2; ++i) {
        gfl::dev::IbrDeviceSpec ibr;
        ibr.id = (i == 0) ? "IBR1" : "IBR2";
        ibr.bus_ext = (i == 0) ? 3 : 4;
        ibr.initial_mode = gfl::IbrMode::GFL;
        ibr.rating_mva = 250.0;
        devs.ibrs.push_back(ibr);
    }
}

bool try_load_ne39(gfl::net::NetworkModel& net, gfl::dev::CaseDevices& devs) {
    const char* prefixes[] = {"cases/ne39_5sg5ibr", "../cases/ne39_5sg5ibr", "../../cases/ne39_5sg5ibr"};
    for (const char* p : prefixes) {
        std::string err1, err2;
        if (gfl::net::load_network_from_json_file(std::string(p) + "/network.json", net, err1) &&
            gfl::dev::load_devices_from_json_file(std::string(p) + "/devices.json", devs, err2)) {
            return true;
        }
    }
    return false;
}

} // namespace

int main() {
    // 1. Port splitter conservation checks
    {
        gfl::net::NetworkModel net;
        gfl::dev::CaseDevices devs;
        make_2sg2ibr_grid(net, devs);
        gfl::PfConfig pf_cfg;
        gfl::net::PfResult pf;
        check(gfl::net::solve_power_flow(net, pf_cfg, pf) == gfl::OK && pf.converged, "5-bus PF ok");

        gfl::dev::CaseDevices split0, split25, split100;
        gfl::analysis::PortSplitSummary s0, s25, s100;
        std::string err;
        check(gfl::analysis::split_ibr_ports_uniform(net, pf, devs, 0.0, split0, s0, err) &&
              s0.n_devices_out == 2 && s0.gfm_indices.empty() && s0.gfl_indices.size() == 2,
              "rho=0 omits GFM siblings");
        check(gfl::analysis::split_ibr_ports_uniform(net, pf, devs, 1.0, split100, s100, err) &&
              s100.n_devices_out == 2 && s100.gfl_indices.empty() && s100.gfm_indices.size() == 2,
              "rho=1 omits GFL siblings");
        check(gfl::analysis::split_ibr_ports_uniform(net, pf, devs, 0.25, split25, s25, err) &&
              s25.n_devices_out == 4 && s25.gfm_indices.size() == 2 && s25.gfl_indices.size() == 2,
              "rho=0.25 splits both IBR ports into 4 siblings");

        double gfm_mva = 0.0, gfl_mva = 0.0, p_sum = 0.0;
        for (const auto& d : split25.ibrs) {
            if (d.initial_mode == gfl::IbrMode::GFM) gfm_mva += d.rating_mva;
            else gfl_mva += d.rating_mva;
            p_sum += d.p_sched_sys_pu;
        }
        check(std::fabs(gfm_mva - 125.0) < 1e-9 && std::fabs(gfl_mva - 375.0) < 1e-9,
              "split rating_mva sums exact (25% / 75% of 500 MVA)");
        check(std::fabs(p_sum - 1.9) < 1e-9, "split active dispatch conserved");

        // M1 + M2 evaluation on 5-bus hybrid grid
        gfl::StudyConfig scfg;
        scfg.ratio_study.shares_pct = {0.0, 25.0, 100.0};
        scfg.ratio_study.k_z_grid = {1.0};
        scfg.ratio_study.event_t_s = 0.2;
        scfg.ratio_study.first_swing_s = 0.8;
        scfg.ratio_study.observe_s = 1.5;
        scfg.ratio_study.dt_s = 0.001;
        scfg.ratio_study.find_critical_scr = false;
        gfl::ScheduledEvent trip;
        trip.t_s = 0.2;
        trip.kind = gfl::EventKind::SgTrip;
        trip.device_index = 0;
        scfg.events.push_back(trip);

        gfl::analysis::RatioStudyReport rep;
        check(gfl::analysis::run_gfm_gfl_ratio_study(net, devs, scfg, "", rep, err), "5-bus ratio sweep ok");
        check(rep.points.size() == 3, "5-bus sweep returned 3 points");
        if (rep.points.size() == 3) {
            check(rep.points[1].m1_valid && rep.points[2].m1_valid, "M1 post-trip quotient SSSA valid");
            check(rep.points[1].m2_converged && rep.points[2].m2_converged, "M2 transient converged");
        }
    }

    // 2. NE39 5sg5ibr M1 damping benchmark (when cases/ne39_5sg5ibr is present)
    {
        gfl::net::NetworkModel ne39_net;
        gfl::dev::CaseDevices ne39_devs;
        if (try_load_ne39(ne39_net, ne39_devs)) {
            gfl::StudyConfig scfg;
            const double shares[5] = {0.0, 10.0, 20.0, 50.0, 100.0};
            const double expected_zeta[5] = {-0.1565, 7.3010, 12.7660, 12.9239, 13.3394};
            for (int i = 0; i < 5; ++i) {
                const auto pt = gfl::analysis::evaluate_fixed_share_point(
                    ne39_net, ne39_devs, scfg, shares[i], 1.0, false, 0);
                std::printf("NE39 M1 rho=%.0f%% valid=%d zeta=%.4f%% (expected %.4f%%) %s\n",
                            shares[i], pt.m1_valid ? 1 : 0, pt.zeta_min_pct, expected_zeta[i],
                            pt.m1_valid ? "" : pt.m1_fail_reason.c_str());
                check(pt.m1_valid && std::fabs(pt.zeta_min_pct - expected_zeta[i]) <= 0.05,
                      "NE39 M1 damping matches reference CSV within 0.05%");
            }
        } else {
            std::printf("Note: cases/ne39_5sg5ibr not generated yet; skipping NE39 CSV comparison inside CTest.\n");
        }
    }

    std::printf("test_gfm_gfl_boundary: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
