#include "devices/device_registry.h"
#include "engine/simulation_session.h"
#include "engine/study_loader.h"
#include "methods/adaptive_restoration/adaptive_method.h"
#include "methods/external_callback_method.h"
#include "methods/fixed_mode_method.h"
#include "methods/instant_switch_method.h"
#include "methods/method_registry.h"
#include "network/network_model.h"

#include <cmath>
#include <cstdio>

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

void make_4bus_hybrid(gfl::net::NetworkModel& net, gfl::dev::CaseDevices& devs) {
    net = gfl::net::NetworkModel{};
    net.base_mva = 100.0;
    net.f_base_hz = 60.0;
    net.v_base_kv = 230.0;
    net.buses = {
        {1, gfl::BusType::Slack, 1.02, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {2, gfl::BusType::PV,    1.01, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {3, gfl::BusType::PV,    1.01, 0.0, 0.8, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {4, gfl::BusType::PQ,    1.00, 0.0, 0.0, 0.0, 2.2, 0.3, 0.0, 0.0, -10.0, 10.0}
    };
    net.branches = {
        {1, 4, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {2, 4, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {3, 4, 0.01, 0.12, 0.02, 1.0, 0.0, 1},
        {1, 2, 0.01, 0.15, 0.02, 1.0, 0.0, 1},
        {2, 3, 0.01, 0.15, 0.02, 1.0, 0.0, 1}
    };

    devs = gfl::dev::CaseDevices{};
    devs.system_base_mva = 100.0;
    devs.f_base_hz = 60.0;
    devs.sgs.push_back({"SG1", gfl::SgModelType::Classical, 1, 1, {5.0, 1.0, 0.20, 376.99111843077515}, {}, {}, false, 0.0, 0.0});
    for (int i = 0; i < 2; ++i) {
        gfl::dev::IbrDeviceSpec ibr;
        ibr.id = (i == 0) ? "IBR1" : "IBR2";
        ibr.bus_ext = (i == 0) ? 2 : 3;
        ibr.initial_mode = gfl::IbrMode::GFL;
        ibr.rating_mva = 200.0;
        devs.ibrs.push_back(ibr);
    }
}

} // namespace

int main() {
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    make_4bus_hybrid(net, devs);

    // 1. Registry + method creation
    const auto registered = gfl::methods::list_registered_methods();
    check(registered.size() == 4, "4 methods registered");

    gfl::StudyConfig cfg;
    cfg.solver.dt_s = 0.001;
    cfg.solver.t_end_s = 0.30;
    gfl::ScheduledEvent trip;
    trip.t_s = 0.10;
    trip.kind = gfl::EventKind::SgTrip;
    trip.device_index = 0;
    cfg.events.push_back(trip);

    // 2. Instant switch method
    {
        cfg.method.name = "instant";
        cfg.method.trigger_t_s = 0.0; // switch on first SgTrip
        gfl::engine::SimulationSession sess;
        auto m = gfl::methods::create_method(cfg.method, &sess);
        check(m && m->name() == "instant", "registry creates InstantSwitchMethod");
        check(sess.init(net, devs, cfg, m.get(), "") && sess.run_to(0.30) == gfl::OK,
              "instant switch run_to ok");
        check(sess.state().ibr_mode[0] == gfl::IbrMode::GFM &&
              sess.state().ibr_mode[1] == gfl::IbrMode::GFM,
              "instant switched both IBRs to GFM on trip");
    }

    // 3. External callback method
    {
        bool saw_init = false, saw_event = false, saw_finish = false;
        gfl::methods::ExternalCallbackMethod ext(
            [&](const gfl::SystemSnapshotView&) { saw_init = true; },
            [&](const gfl::ScheduledEvent& ev, const gfl::SystemSnapshotView&) {
                if (ev.kind == gfl::EventKind::SgTrip) saw_event = true;
            },
            [&](const gfl::SystemSnapshotView& view, gfl::ControlActionQueue& q) {
                if (view.t_s >= 0.10 - 1e-12 && view.ibrs[0].mode == gfl::IbrMode::GFL) {
                    q.mode_transfers.push_back({0, gfl::IbrMode::GFM, 1e-10, "ext_cb"});
                }
            },
            [&](const gfl::SystemSnapshotView&) { saw_finish = true; },
            "py_ext_test");

        gfl::engine::SimulationSession sess;
        check(sess.init(net, devs, cfg, &ext, "") && sess.run_to(0.30) == gfl::OK,
              "external callback run_to ok");
        check(saw_init && saw_event && saw_finish, "external callbacks invoked");
        check(sess.state().ibr_mode[0] == gfl::IbrMode::GFM &&
              sess.state().ibr_mode[1] == gfl::IbrMode::GFL,
              "external callback switched IBR0 only");
    }

    // 4. Adaptive restoration method + study JSON parser smoke
    {
        const std::string json = R"({
            "study_id": "smoke_adaptive",
            "pf": {"method": "newton_raphson", "tol": 1e-12},
            "solver": {"integrator": "trapezoidal", "dt_s": 0.001, "t_end_s": 0.25},
            "method": {"name": "adaptive_restoration", "gfm_family": "coordinated",
                       "qstop": {"mode": "band", "df_hz": 0.5, "t_meas_s": 0.1},
                       "release": {"enabled": true, "gamma_on": 0.3, "dwell_on_s": 0.05}},
            "events": [{"t_s": 0.05, "kind": "sg_trip", "device_index": 0}]
        })";
        gfl::StudyConfig parsed;
        std::string perr;
        check(gfl::engine::load_study_config_from_json_string(json, parsed, perr), "study_loader parses JSON");
        gfl::engine::SimulationSession sess;
        auto m = gfl::methods::create_method(parsed.method, &sess);
        check(m && m->name() == "adaptive_restoration", "registry creates AdaptiveRestorationMethod");
        check(sess.init(net, devs, parsed, m.get(), "") && sess.run_to(0.25) == gfl::OK,
              "adaptive restoration smoke ok");
        check(sess.state().ibr_ref_owner >= 0, "adaptive elected ref owner on SgTrip");
    }

    std::printf("test_methods_smoke: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
