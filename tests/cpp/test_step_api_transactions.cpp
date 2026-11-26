#include "devices/device_registry.h"
#include "engine/simulation_session.h"
#include "network/network_model.h"

#include <cmath>
#include <cstdio>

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

void make_hybrid_case(gfl::net::NetworkModel& net, gfl::dev::CaseDevices& devs) {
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
    devs.sgs.push_back({"SG1", gfl::SgModelType::Classical, 1, 1, {5.0, 1.0, 0.20, 376.99111843077515}, {}, {}, false, 0.0, 0.0});
    gfl::dev::IbrDeviceSpec ibr;
    ibr.id = "IBR2";
    ibr.bus_ext = 2;
    ibr.initial_mode = gfl::IbrMode::GFL;
    ibr.rating_mva = 200.0;
    devs.ibrs.push_back(ibr);
}

} // namespace

int main() {
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    make_hybrid_case(net, devs);

    gfl::StudyConfig cfg;
    cfg.solver.dt_s = 0.001;
    cfg.solver.t_end_s = 0.50;

    gfl::engine::SimulationSession sess;
    std::string err;
    check(sess.init(net, devs, cfg, nullptr, "", &err), "session init ok");

    // Step manually 50 ms
    for (int s = 0; s < 50; ++s) {
        check(sess.step() == gfl::OK, "manual step ok");
    }
    check(std::fabs(sess.state().t_s - 0.05) < 1e-12, "manual stepping time exact");

    // Test failed transaction rollback (impossible tol or out-of-range device)
    const auto xs_before = sess.state().xs;
    const auto ys_before = sess.state().ys;
    const auto mode_before = sess.state().ibr_mode;
    const int owner_before = sess.state().ibr_ref_owner;
    gfl::engine::ModeEventRecord rec;
    check(sess.try_switch_ibr_mode(0, gfl::IbrMode::GFM, -1.0, "bad_tol", true, &rec) == gfl::ERR_INPUT,
          "invalid tol fails closed");
    check(sess.state().xs == xs_before && sess.state().ys == ys_before &&
          sess.state().ibr_mode == mode_before && sess.state().ibr_ref_owner == owner_before,
          "failed transaction leaves state untouched");

    // Valid bumpless switch GFL -> GFM
    check(sess.try_switch_ibr_mode(0, gfl::IbrMode::GFM, 1e-10, "step_api_switch", true, &rec) == gfl::OK,
          "step-api GFL->GFM switch ok");
    check(rec.committed == 1 && rec.jump <= 1e-10 && sess.state().ibr_ref_owner == 0 &&
          sess.state().ibr_mode[0] == gfl::IbrMode::GFM,
          "switch commits with ref owner & current continuity");

    // SSSA check before trip (connected hybrid SG + GFM)
    const auto sssa_conn = sess.evaluate_candidate_sssa({0}, true, true, 0.05);
    check(sssa_conn.valid && sssa_conn.zeta_min > 0.0, "connected hybrid SSSA evaluation valid");

    // Step another 100 ms & trip SG1 atomically
    for (int s = 0; s < 100; ++s) {
        check(sess.step() == gfl::OK, "post-switch step ok");
    }
    gfl::ScheduledEvent trip;
    trip.t_s = sess.state().t_s;
    trip.kind = gfl::EventKind::SgTrip;
    trip.device_index = 0;
    check(sess.apply_event(trip) == gfl::OK && sess.state().sg_online[0] == 0,
          "SgTrip event applied atomically");

    // Fail-closed equilibrium check on overloaded single-GFM island right after SG trip
    const auto sssa_fail = sess.evaluate_candidate_sssa({0}, true, false, 0.05);
    check(!sssa_fail.valid, "overloaded island SSSA fails closed");

    // Shed islanded excess load, step once, evaluate linearized island SSSA
    gfl::ScheduledEvent shed;
    shed.t_s = sess.state().t_s;
    shed.kind = gfl::EventKind::LoadScale;
    shed.bus_ext = 3;
    shed.load_scale = 0.5;
    check(sess.apply_event(shed) == gfl::OK, "island load shed applied");
    check(sess.step() == gfl::OK, "post-shed step ok");
    const auto sssa_lin = sess.evaluate_candidate_sssa({0}, false, false, 0.05);
    check(sssa_lin.valid, "linearized island SSSA evaluation valid");

    // Run until 0.30 s (SG offline -> gra == 0)
    check(sess.run_to(0.30) == gfl::OK && sess.converged(), "remaining run_to ok");
    check(sess.snapshot_view().gra == 0, "GRA == 0 with SG offline");

    // Restore load, reclose SG1, and verify post-reclose equilibrium SSSA
    gfl::ScheduledEvent restore;
    restore.t_s = sess.state().t_s;
    restore.kind = gfl::EventKind::BusLoadRestore;
    check(sess.apply_event(restore) == gfl::OK, "island load restored");
    check(sess.try_close_sg_breaker(0, 1.0, "test_reclose") == gfl::OK, "SG1 reclosed ok");
    check(sess.snapshot_view().gra == 1, "GRA == 1 after SG1 reclose");
    const auto sssa_reclose = sess.evaluate_candidate_sssa({0}, true, true, 0.05);
    if (!sssa_reclose.valid) std::printf("sssa reclose fail: %s\n", sssa_reclose.fail_reason.c_str());
    check(sssa_reclose.valid && sssa_reclose.zeta_min > 0.0, "post-reclose SSSA evaluation valid");

    std::printf("test_step_api_transactions: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
