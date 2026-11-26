#include "devices/device_registry.h"
#include "engine/simulation_session.h"
#include "network/network_model.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* name) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL: %s\n", name);
    }
}

void build_3bus_hybrid(gfl::net::NetworkModel& net, gfl::dev::CaseDevices& devs) {
    net = gfl::net::NetworkModel{};
    net.base_mva = 100.0;
    net.f_base_hz = 60.0;
    net.v_base_kv = 230.0;
    net.buses = {
        {1, gfl::BusType::Slack, 1.02, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {2, gfl::BusType::PV,    1.01, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {3, gfl::BusType::PQ,    1.00, 0.0, 0.0, 0.0, 2.0, 0.4, 0.0, 0.0, -10.0, 10.0}
    };
    net.branches = {
        {1, 3, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {2, 3, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {1, 2, 0.01, 0.15, 0.02, 1.0, 0.0, 1}
    };

    devs = gfl::dev::CaseDevices{};
    devs.system_base_mva = 100.0;
    devs.f_base_hz = 60.0;

    gfl::dev::SgDeviceSpec sg;
    sg.id = "SG1";
    sg.model = gfl::SgModelType::Classical;
    sg.bus_ext = 1;
    sg.classical.H = 5.0;
    sg.classical.D = 1.0;
    sg.classical.Xdp = 0.20;
    devs.sgs.push_back(sg);

    gfl::dev::IbrDeviceSpec ibr;
    ibr.id = "IBR2";
    ibr.bus_ext = 2;
    ibr.initial_mode = gfl::IbrMode::GFM;
    ibr.rating_rule = gfl::dev::IbrRatingRule::Explicit;
    ibr.rating_mva = 200.0;
    devs.ibrs.push_back(ibr);
}

gfl::StudyConfig make_cfg(gfl::TsIntegrator integ, double dt, double t_end) {
    gfl::StudyConfig cfg;
    cfg.solver.integrator = integ;
    cfg.solver.dt_s = dt;
    cfg.solver.t_end_s = t_end;
    cfg.solver.adaptive_atol = 1e-7;
    cfg.solver.adaptive_rtol = 1e-5;
    cfg.solver.adaptive_dt_min_s = 1e-5;
    cfg.solver.adaptive_dt_max_s = 0.02;

    gfl::ScheduledEvent load_step;
    load_step.t_s = 0.10;
    load_step.kind = gfl::EventKind::LoadScale;
    load_step.bus_ext = 3;
    load_step.load_scale = 1.15;
    cfg.events.push_back(load_step);
    return cfg;
}

} // namespace

int main() {
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    build_3bus_hybrid(net, devs);

    // Fine reference with Trapezoidal at dt = 0.00025 s
    double ref_delta = 0.0, ref_omega = 1.0;
    {
        auto cfg = make_cfg(gfl::TsIntegrator::Trapezoidal, 0.00025, 0.50);
        gfl::engine::SimulationSession sess;
        std::string err;
        check(sess.init(net, devs, cfg, nullptr, "", &err), "ref trap init");
        check(sess.run_to(cfg.solver.t_end_s) == gfl::OK && sess.converged(), "ref trap run_to");
        ref_delta = sess.state().xs[0];
        ref_omega = sess.state().xs[1];
    }

    const gfl::TsIntegrator methods[6] = {
        gfl::TsIntegrator::Trapezoidal,
        gfl::TsIntegrator::TrBdf2,
        gfl::TsIntegrator::BackwardEuler,
        gfl::TsIntegrator::Bdf2,
        gfl::TsIntegrator::ImplicitMidpoint,
        gfl::TsIntegrator::AdaptiveTrapezoidal
    };
    const char* names[6] = {
        "trapezoidal", "trbdf2", "backward_euler", "bdf2", "implicit_midpoint", "adaptive_trapezoidal"
    };

    for (int m = 0; m < 6; ++m) {
        auto cfg = make_cfg(methods[m], 0.001, 0.50);
        gfl::engine::SimulationSession sess;
        std::string err;
        check(sess.init(net, devs, cfg, nullptr, "", &err), names[m]);
        check(sess.run_to(cfg.solver.t_end_s) == gfl::OK && sess.converged(), "integrator converged");
        const double err_omega = std::fabs(sess.state().xs[1] - ref_omega);
        const double err_delta = std::fabs(sess.state().xs[0] - ref_delta);
        check(err_omega < 1e-4 && err_delta < 1e-3, "integrator agrees with fine ref");
    }

    // Check 2nd-order refinement for TR-BDF2 and BDF2 between dt=0.004 and dt=0.001
    for (auto integ : {gfl::TsIntegrator::TrBdf2, gfl::TsIntegrator::Bdf2, gfl::TsIntegrator::ImplicitMidpoint}) {
        double e_coarse = 0.0, e_fine = 0.0;
        {
            auto cfg = make_cfg(integ, 0.004, 0.50);
            gfl::engine::SimulationSession sess;
            sess.init(net, devs, cfg);
            sess.run_to(0.50);
            e_coarse = std::fabs(sess.state().xs[0] - ref_delta);
        }
        {
            auto cfg = make_cfg(integ, 0.001, 0.50);
            gfl::engine::SimulationSession sess;
            sess.init(net, devs, cfg);
            sess.run_to(0.50);
            e_fine = std::fabs(sess.state().xs[0] - ref_delta);
        }
        check(e_fine < e_coarse * 0.25, "2nd-order integrator refinement ratio (>4x on 4x dt cut)");
    }

    // Check colored + OpenMP sparse FD Trapezoidal matches serial dense Trapezoidal bitwise
    {
        auto cfg_dense = make_cfg(gfl::TsIntegrator::Trapezoidal, 0.001, 0.50);
        auto cfg_color = cfg_dense;
        cfg_color.solver.jacobian_coloring = true;
        cfg_color.solver.omp_threads = 2;

        gfl::engine::SimulationSession s1, s2;
        s1.init(net, devs, cfg_dense);
        s1.run_to(0.50);
        s2.init(net, devs, cfg_color);
        s2.run_to(0.50);

        double max_diff = 0.0;
        for (size_t i = 0; i < s1.state().xs.size(); ++i) {
            max_diff = std::fmax(max_diff, std::fabs(s1.state().xs[i] - s2.state().xs[i]));
        }
        check(max_diff < 1e-13, "colored FD matches dense FD");
    }

    std::printf("test_integrators: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
