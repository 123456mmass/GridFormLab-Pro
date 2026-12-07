#include "devices/device_registry.h"
#include "devices/ibr_dual.h"
#include "devices/sg_kundur6_pss.h"
#include "engine/simulation_session.h"
#include "engine/study_loader.h"
#include "methods/method_registry.h"
#include "network/case_loader.h"
#include "network/power_flow.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;
#define CHECK_MSG(cond, fmt, ...)                                              \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::printf("FAIL [%s:%d]: " fmt "\n", __FILE__, __LINE__,         \
                        ##__VA_ARGS__);                                        \
        }                                                                      \
    } while (0)

static void test_pss_unit() {
    gfl::dev::SgPssDef def;
    def.enabled = true;
    def.K_pss = 10.0;
    double x0[gfl::dev::kSgPssNx] = {1.0, 1.0, 1.0};
    std::string err;
    CHECK_MSG(gfl::dev::pss_init(def, x0, err), "pss_init failed: %s", err.c_str());
    CHECK_MSG(x0[0] == 0.0 && x0[1] == 0.0 && x0[2] == 0.0, "pss_init zero equilibrium");

    gfl::dev::SgPssObs obs_eq{};
    CHECK_MSG(gfl::dev::pss_eval(def, x0, 1.0, 1, obs_eq), "pss_eval eq");
    CHECK_MSG(std::fabs(obs_eq.v_pss) < 1e-15 && std::fabs(obs_eq.dx[0]) < 1e-15, "pss eq zero output");

    // Positive speed deviation produces positive clamped stabilizing output
    gfl::dev::SgPssObs obs_pos{};
    CHECK_MSG(gfl::dev::pss_eval(def, x0, 1.01, 1, obs_pos), "pss_eval pos");
    CHECK_MSG(obs_pos.v_pss > 0.0 && obs_pos.v_pss <= def.Vs_max, "pss pos output=%g", obs_pos.v_pss);
}

static void test_lvrt_unit() {
    gfl::dev::IbrDualParams p;
    gfl::dev::ibr_dual_fill_default_params(100.0, 100.0, 1.0, 0.8, 0.0, p);
    double x0[gfl::dev::kIbrDualNx], u[3] = {0.8, 0.0, 1.0};
    CHECK_MSG(gfl::dev::ibr_dual_equilibrium_gfl(1.0, 0.0, 0.8, 0.0, p, x0) == gfl::OK, "ibr eq");

    // Disabled LVRT at 0.5 pu dip
    double dx_off[gfl::dev::kIbrDualNx];
    CHECK_MSG(gfl::dev::ibr_dual_f(x0, 0.5, 0.0, u, gfl::IbrMode::GFL, 1, p, dx_off) == gfl::OK, "lvrt off rhs");

    // Enabled LVRT at 0.5 pu dip must command stronger negative iq (capacitive Q injection)
    p.lvrt.enabled = true;
    p.lvrt.v_on_pu = 0.85;
    p.lvrt.k_qv = 2.0;
    p.lvrt.q_priority = true;
    double dx_on[gfl::dev::kIbrDualNx];
    CHECK_MSG(gfl::dev::ibr_dual_f(x0, 0.5, 0.0, u, gfl::IbrMode::GFL, 1, p, dx_on) == gfl::OK, "lvrt on rhs");
    // dx[8] = eq = iqref - iq -> must be strictly more negative when LVRT injects reactive current
    CHECK_MSG(dx_on[8] < dx_off[8] - 0.1, "LVRT reactive boost eq: on=%g vs off=%g", dx_on[8], dx_off[8]);
}

static void test_state_matrix_export_and_118bus() {
    const std::filesystem::path root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
    const auto case118 = root / "cases" / "ieee118_hybrid";
    if (!std::filesystem::exists(case118 / "network.json")) {
        std::printf("INFO: ieee118_hybrid not generated yet, skipping 118-bus check\n");
        return;
    }
    gfl::net::NetworkModel net;
    gfl::dev::CaseDevices devs;
    gfl::StudyConfig cfg;
    std::string err;
    CHECK_MSG(gfl::net::load_network_from_json_file((case118 / "network.json").string(), net, err),
              "load 118 net: %s", err.c_str());
    CHECK_MSG(net.num_buses() == 118 && net.num_branches() == 186,
              "118 dimensions: buses=%d branches=%d", net.num_buses(), net.num_branches());
    CHECK_MSG(gfl::dev::load_devices_from_json_file((case118 / "devices.json").string(), devs, err),
              "load 118 devs: %s", err.c_str());
    CHECK_MSG(gfl::engine::load_study_config_from_json_file((root / "studies" / "ieee118_hybrid_15s.json").string(), cfg, err),
              "load 118 study: %s", err.c_str());

    gfl::engine::SimulationSession sess;
    auto meth = gfl::methods::create_method(cfg.method, &sess);
    CHECK_MSG(sess.init(net, devs, cfg, meth.get(), "", &err), "118 session init: %s", err.c_str());
    CHECK_MSG(sess.allocation().pss_enabled, "118 PSS enabled");
    CHECK_MSG(sess.allocation().nx_pss == 15 * gfl::dev::kSgPssNx, "118 PSS states=%d", sess.allocation().nx_pss);

    // Run 10 steps exercising n >= 256 OpenMP LU + Coloring + PSS + LVRT
    for (int i = 0; i < 10; ++i) {
        CHECK_MSG(sess.step(0.0) == gfl::OK, "118 step %d failed: %s", i, sess.last_error().c_str());
    }

    // Verify state matrix export on IEEE 9-bus
    const auto case9 = root / "cases" / "ieee9_hybrid";
    gfl::net::NetworkModel net9;
    gfl::dev::CaseDevices devs9;
    gfl::StudyConfig cfg9;
    CHECK_MSG(gfl::net::load_network_from_json_file((case9 / "network.json").string(), net9, err), "load 9 net");
    CHECK_MSG(gfl::dev::load_devices_from_json_file((case9 / "devices.json").string(), devs9, err), "load 9 devs");
    CHECK_MSG(gfl::engine::load_study_config_from_json_file((root / "studies" / "ieee9_hybrid_demo.json").string(), cfg9, err), "load 9 study");
    gfl::engine::SimulationSession sess9;
    auto meth9 = gfl::methods::create_method(cfg9.method, &sess9);
    CHECK_MSG(sess9.init(net9, devs9, cfg9, meth9.get(), "", &err), "9 init");
    const auto mat = sess9.export_candidate_state_matrix({0}, true, true);
    CHECK_MSG(mat.valid && mat.nx > 0 && mat.nx <= sess9.allocation().nx_dyn, "state matrix valid nx=%d", mat.nx);
    CHECK_MSG(static_cast<int>(mat.ass_col_major.size()) == mat.nx * mat.nx, "A_ss size");
    CHECK_MSG(static_cast<int>(mat.state_labels.size()) == mat.nx, "labels size");

    // Regression test: NE39 post-SG31-trip rotational equilibrium with 1/5 GFM (IBR30), 0/5 GFM, and 5/5 GFM
    const auto case39 = root / "cases" / "ne39_5sg5ibr";
    gfl::net::NetworkModel net39;
    gfl::dev::CaseDevices devs39;
    gfl::StudyConfig cfg39;
    CHECK_MSG(gfl::net::load_network_from_json_file((case39 / "network.json").string(), net39, err), "load 39 net");
    CHECK_MSG(gfl::dev::load_devices_from_json_file((case39 / "devices.json").string(), devs39, err), "load 39 devs");
    CHECK_MSG(gfl::engine::load_study_config_from_json_file((root / "studies" / "ne39_5sg5ibr_fixed_gfl_250s.json").string(), cfg39, err), "load 39 study");
    cfg39.events.clear();
    gfl::engine::SimulationSession sess39;
    auto meth39 = gfl::methods::create_method(cfg39.method, &sess39);
    CHECK_MSG(sess39.init(net39, devs39, cfg39, meth39.get(), "", &err), "39 init");
    gfl::ScheduledEvent trip_ev;
    trip_ev.t_s = 0.0;
    trip_ev.kind = gfl::EventKind::SgTrip;
    trip_ev.device_index = 0;
    std::string ev_reason;
    CHECK_MSG(sess39.apply_event(trip_ev, &ev_reason) == gfl::OK, "trip SG31: %s", ev_reason.c_str());

    const auto mat_1gfm = sess39.export_candidate_state_matrix({0}, true, true);
    CHECK_MSG(mat_1gfm.valid && mat_1gfm.nx > 40 && mat_1gfm.equil_max_residual < 1e-7,
              "NE39 Trip SG31 1/5 GFM valid=%d nx=%d res=%.2e df=%.4f reason=%s",
              mat_1gfm.valid ? 1 : 0, mat_1gfm.nx, mat_1gfm.equil_max_residual,
              mat_1gfm.df_equil_hz, mat_1gfm.fail_reason.c_str());

    const auto mat_0gfm = sess39.export_candidate_state_matrix({}, true, true);
    CHECK_MSG(mat_0gfm.valid && mat_0gfm.nx > 40,
              "NE39 Trip SG31 0/5 GFM valid=%d reason=%s", mat_0gfm.valid ? 1 : 0, mat_0gfm.fail_reason.c_str());

    const auto mat_5gfm = sess39.export_candidate_state_matrix({0, 1, 2, 3, 4}, true, true);
    CHECK_MSG(mat_5gfm.valid && mat_5gfm.nx > 40,
              "NE39 Trip SG31 5/5 GFM valid=%d reason=%s", mat_5gfm.valid ? 1 : 0, mat_5gfm.fail_reason.c_str());
}

int main() {
    test_pss_unit();
    test_lvrt_unit();
    test_state_matrix_export_and_118bus();
    std::printf("test_pro_features: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
