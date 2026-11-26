#include "devices/dc_link.h"
#include "devices/device_registry.h"
#include "devices/ibr_dual.h"
#include "devices/sg_classical.h"
#include "devices/sg_kundur6_exc.h"
#include "devices/sg_kundur6_gov.h"
#include "network/network_model.h"
#include "network/power_flow.h"

#include <cmath>
#include <complex>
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

using cdouble = std::complex<double>;

gfl::dev::SgKundur6PlantParams make_sample_kundur6() {
    gfl::dev::SgKundur6PlantParams p;
    p.system_base_MVA = 100.0;
    p.system_voltage_base_kV = 1.0;
    auto& m = p.machine;
    m.Mbase_MVA = 200.0;
    m.Vbase_kV = 1.0;
    m.fbase_Hz = 60.0;
    m.H = 17.9;
    m.D = 0.0;
    m.Ra = 0.0025;
    m.Xl = 0.01593;
    m.Lad = 1.062;
    m.Lfd = 0.09865573770491803;
    m.L1d = 0.04923818181818182;
    m.Rfd = 0.0005396647281562864;
    m.R1d = 0.008796412522647668;
    m.Laq = 0.9558000000000001;
    m.L1q = 2.4143077375122433;
    m.L2q = 0.04528975609756098;
    m.R1q = 0.015441151814818591;
    m.R2q = 0.03736904000005936;
    m.Ladu = 1.062;
    gfl::dev::sg_kundur6_machine_derive(p.machine);

    auto& c = p.control;
    c.no_load_loss_pu = 0.0325;
    c.Pmax_pu = 3.575;
    c.Tsv_s = 0.2;
    c.Tch_s = 0.5;
    c.Komega = 71.535;
    c.Ktheta = 0.09496244937816423;
    c.K_online_droop = 5.0;
    c.pll_Kp_rad_s = 4.0;
    c.pll_Ki_rad_s2 = 4.0;
    c.pll_phase_limit_rad = 1.5707963267948966;
    c.pll_frequency_limit_pu = 0.05;
    c.omega_min_pu = 0.2;
    c.trim_owner = gfl::dev::SG_TRIM_EXTERNAL;
    return p;
}

void test_sg_classical() {
    gfl::dev::SgClassicalParams params;
    params.H = 3.03;
    params.D = 0.0;
    params.Xdp = 0.0697;
    gfl::dev::SgClassicalDevice dev("SG31", 31, 0, params);

    const gfl::TerminalPhasor v0{1.02 * std::cos(0.15), 1.02 * std::sin(0.15)};
    const double P = 2.5, Q = 0.6;
    double x[2] = {}, u[2] = {}, dx[2] = {};
    check(dev.init_equilibrium(v0, P, Q, gfl::IbrMode::GFL, x, u) == gfl::OK,
          "sg_classical init_equilibrium");
    gfl::DeviceRuntimeView rt{1, gfl::IbrMode::GFL, u, 2, {}, 0.0};
    check(dev.eval_rhs(x, v0, rt, false, dx) == gfl::OK, "sg_classical eval_rhs");
    check(std::fabs(dx[0]) < 1e-12 && std::fabs(dx[1]) < 1e-12,
          "sg_classical eq residual < 1e-12");

    gfl::CurrentPhasor ic{};
    check(dev.eval_network_current(x, v0, rt, ic) == gfl::OK, "sg_classical current");
    const cdouble S = cdouble(v0.vr, v0.vi) * std::conj(cdouble(ic.ir, ic.ii));
    check(std::fabs(S.real() - P) < 1e-11 && std::fabs(S.imag() - Q) < 1e-11,
          "sg_classical complex power match");

    rt.online = 0;
    check(dev.eval_network_current(x, v0, rt, ic) == gfl::OK, "sg_classical offline current");
    check(ic.ir == 0.0 && ic.ii == 0.0, "sg_classical offline zero current");
}

void test_sg_kundur6_and_excitation() {
    const auto plant = make_sample_kundur6();
    gfl::dev::SgKundur6Device dev("SG32", 32, 0, plant);
    const gfl::TerminalPhasor v0{1.01 * std::cos(-0.08), 1.01 * std::sin(-0.08)};
    const double P = 6.5, Q = 1.4;
    double x[11] = {}, u[3] = {}, dx[11] = {};
    check(dev.init_equilibrium(v0, P, Q, gfl::IbrMode::GFL, x, u) == gfl::OK,
          "sg_kundur6 init_equilibrium");
    gfl::DeviceRuntimeView rt{1, gfl::IbrMode::GFL, u, 3, {}, 0.0};
    check(dev.eval_rhs(x, v0, rt, false, dx) == gfl::OK, "sg_kundur6 eval_rhs");
    double max_dx = 0.0;
    for (double v : dx) max_dx = std::fmax(max_dx, std::fabs(v));
    check(max_dx < 1e-11, "sg_kundur6 eq residual < 1e-11");

    gfl::CurrentPhasor ic{};
    check(dev.eval_network_current(x, v0, rt, ic) == gfl::OK, "sg_kundur6 current");
    const cdouble S = cdouble(v0.vr, v0.vi) * std::conj(cdouble(ic.ir, ic.ii));
    check(std::fabs(S.real() - P) < 1e-10 && std::fabs(S.imag() - Q) < 1e-10,
          "sg_kundur6 complex power match");

    // Excitation equilibrium test
    gfl::dev::SgExcitationDef edef;
    edef.device_id = "SG32";
    edef.bus_ext = 32;
    edef.enabled = true;
    gfl::dev::SgExcitationParams ep;
    double ex_x[2] = {};
    std::string err;
    check(gfl::dev::excitation_init(edef, plant, v0.vr, v0.vi, u[1], ep, ex_x, err),
          "sg_kundur6 excitation_init");
    gfl::dev::SgExcitationObs eobs;
    check(gfl::dev::excitation_eval(ep, ex_x, x, v0.vr, v0.vi, 1, eobs),
          "sg_kundur6 excitation_eval");
    check(std::fabs(eobs.d_eta) < 1e-12 && std::fabs(eobs.d_efd) < 1e-12,
          "sg_kundur6 excitation equilibrium residual < 1e-12");
    check(gfl::dev::excitation_accepted(ep, ex_x), "sg_kundur6 excitation accepted");
}

void test_ibr_dual_modes_vi_limiter_and_transfer() {
    const gfl::TerminalPhasor v0{1.03 * std::cos(0.12), 1.03 * std::sin(0.12)};
    const double P = 2.5, Q = 0.4, rating = 400.0;
    gfl::dev::IbrDualParams p;
    gfl::dev::ibr_dual_fill_default_params(rating, 100.0, 1.03, P, Q, p);

    // 1. GFL equilibrium & RHS
    {
        gfl::dev::IbrDualDevice dev("IBR30", 30, 0, rating, p);
        double x[17] = {}, u[3] = {}, dx[17] = {};
        check(dev.init_equilibrium(v0, P, Q, gfl::IbrMode::GFL, x, u) == gfl::OK,
              "ibr gfl init_equilibrium");
        gfl::DeviceRuntimeView rt{1, gfl::IbrMode::GFL, u, 3, {}, 0.0};
        check(dev.eval_rhs(x, v0, rt, false, dx) == gfl::OK, "ibr gfl eval_rhs");
        double max_dx = 0.0;
        for (double v : dx) max_dx = std::fmax(max_dx, std::fabs(v));
        check(max_dx < 1e-12, "ibr gfl eq residual < 1e-12");

        gfl::CurrentPhasor ic{};
        check(dev.eval_network_current(x, v0, rt, ic) == gfl::OK, "ibr gfl current");
        const cdouble S = cdouble(v0.vr, v0.vi) * std::conj(cdouble(ic.ir, ic.ii));
        check(std::fabs(S.real() - P) < 1e-11 && std::fabs(S.imag() - Q) < 1e-11,
              "ibr gfl power match");

        // Negative P equilibrium test (must succeed cleanly on DC plant high branch)
        double xneg[17] = {}, uneg[3] = {}, dxneg[17] = {};
        check(dev.init_equilibrium(v0, -0.2, 0.3, gfl::IbrMode::GFL, xneg, uneg) == gfl::OK,
              "ibr negative P equilibrium allowed");
        rt.u_ref = uneg;
        check(dev.eval_rhs(xneg, v0, rt, false, dxneg) == gfl::OK, "ibr negative P rhs ok");
        double max_neg = 0.0;
        for (double v : dxneg) max_neg = std::fmax(max_neg, std::fabs(v));
        check(max_neg < 1e-12, "ibr negative P residual < 1e-12");

        // Bumpless transfer GFL -> GFM (non-VI)
        double xgfm[17] = {};
        gfl::dev::IbrTransferInfo tinfo;
        rt.u_ref = u;
        x[4] = 0.025; // inject small frequency deviation in xi_PLL to test carry
        check(dev.transfer_mode(x, v0, u, gfl::IbrMode::GFL, 1, gfl::IbrMode::GFM,
                                1e-10, xgfm, &tinfo) == gfl::OK,
              "ibr transfer GFL->GFM ok");
        check(tinfo.jump <= 1e-10, "ibr transfer GFL->GFM current jump <= 1e-10");
        check(xgfm[2] == x[2] && xgfm[16] == x[16], "ibr transfer preserves DC states");
        check(xgfm[4] == x[4] && xgfm[10] != 1.0, "ibr transfer preserves dormant & carries freq");

        // Fail closed when continuity tol impossible or offline
        double untouched[17];
        for (int i = 0; i < 17; ++i) untouched[i] = -99.0;
        check(dev.transfer_mode(x, v0, u, gfl::IbrMode::GFL, 0, gfl::IbrMode::GFM,
                                1e-10, untouched, nullptr) == gfl::ERR_INPUT,
              "ibr transfer offline rejected");
        check(untouched[0] == -99.0, "ibr failed transfer leaves xr untouched");

        // Bumpless transfer back GFM -> GFL
        double xback[17] = {};
        check(dev.transfer_mode(xgfm, v0, u, gfl::IbrMode::GFM, 1, gfl::IbrMode::GFL,
                                1e-10, xback, &tinfo) == gfl::OK,
              "ibr transfer GFM->GFL ok");
        check(tinfo.jump <= 1e-10, "ibr transfer GFM->GFL current jump <= 1e-10");
        const double expected_xi_pll = p.wb * (xgfm[10] - 1.0) / p.kiPLL;
        check(std::fabs(xback[4] - expected_xi_pll) < 1e-12,
              "ibr transfer GFM->GFL frequency carried");
    }

    // 2. GFM + Virtual Impedance + Limiter / Hold / AW test
    {
        gfl::dev::IbrDualVirtualImpedance vi{0.05, 0.15};
        gfl::dev::IbrDualDevice dev("IBR30_VI", 30, 0, rating, p, vi);
        double x[17] = {}, u[3] = {}, dx[17] = {};
        check(dev.init_equilibrium(v0, P, Q, gfl::IbrMode::GFM, x, u) == gfl::OK,
              "ibr gfm+vi init_equilibrium");
        check(std::fabs(u[2] - x[11]) < 1e-12, "ibr gfm+vi sets E_ref seed = x[11]");
        gfl::DeviceRuntimeView rt{1, gfl::IbrMode::GFM, u, 3, {}, 0.0};
        check(dev.eval_rhs(x, v0, rt, false, dx) == gfl::OK, "ibr gfm+vi eval_rhs");
        double max_dx = 0.0;
        for (double v : dx) max_dx = std::fmax(max_dx, std::fabs(v));
        check(max_dx < 1e-12, "ibr gfm+vi eq residual < 1e-12");

        // Transfer GFL -> GFM with VI active
        double xgfl[17] = {}, ugfl[3] = {};
        check(dev.init_equilibrium(v0, P, Q, gfl::IbrMode::GFL, xgfl, ugfl) == gfl::OK,
              "ibr vi gfl init");
        double xgfm_vi[17] = {};
        gfl::dev::IbrTransferInfo tinfo;
        check(dev.transfer_mode(xgfl, v0, ugfl, gfl::IbrMode::GFL, 1, gfl::IbrMode::GFM,
                                1e-10, xgfm_vi, &tinfo) == gfl::OK,
              "ibr vi transfer GFL->GFM ok");
        check(tinfo.jump <= 1e-10 && xgfm_vi[11] > 0.0,
              "ibr vi transfer GFL->GFM current jump <= 1e-10");

        // Test current limiter regime + conditional hold + AW back-calculation
        double xsat[17];
        for (int i = 0; i < 17; ++i) xsat[i] = x[i];
        xsat[12] += 2.0; // force huge idref_raw beyond Imax=1.2
        gfl::IbrDualRegime reg{};
        check(dev.update_limiter_regime(xsat, v0, u, gfl::IbrMode::GFM, 1, reg) == gfl::OK,
              "ibr regime check");
        check(reg.sat == 1 && reg.hold_d == 1, "ibr radial limiter & conditional hold triggers");

        // Compare freeze vs live vs AW
        double dx_hold[17] = {}, dx_aw[17] = {};
        rt.regime = reg;
        rt.gfm_aw_gain = 0.0;
        check(dev.eval_rhs(xsat, v0, rt, true, dx_hold) == gfl::OK, "ibr frozen hold rhs");
        check(dx_hold[12] == 0.0, "ibr frozen hold zeros xi_Vd derivative");

        rt.gfm_aw_gain = 10.0;
        check(dev.eval_rhs(xsat, v0, rt, true, dx_aw) == gfl::OK, "ibr aw rhs");
        check(dx_aw[12] < 0.0, "ibr aw pulls saturated xi_Vd back");
    }
}

void test_device_registry_and_full_grid_allocation() {
    // Clean 3-bus hybrid network: Bus 1 Slack (SGClassical), Bus 2 PV (IbrDual), Bus 3 PQ Load
    gfl::net::NetworkModel net;
    net.base_mva = 100.0;
    net.f_base_hz = 60.0;
    net.v_base_kv = 230.0;
    net.buses = {
        {1, gfl::BusType::Slack, 1.02, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {2, gfl::BusType::PV,    1.01, 0.0, 1.2, 0.0, 0.0, 0.0, 0.0, 0.0, -10.0, 10.0},
        {3, gfl::BusType::PQ,    1.00, 0.0, 0.0, 0.0, 2.0, 0.5, 0.0, 0.0, -10.0, 10.0}
    };
    net.branches = {
        {1, 3, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {2, 3, 0.01, 0.10, 0.02, 1.0, 0.0, 1},
        {1, 2, 0.01, 0.15, 0.02, 1.0, 0.0, 1}
    };

    gfl::PfConfig pcfg;
    gfl::net::PfResult pf;
    check(gfl::net::solve_power_flow(net, pcfg, pf) == gfl::OK && pf.converged,
          "3-bus hybrid PF converges");

    const std::string dev_json = R"json({
        "schema_version": 1,
        "system_base_MVA": 100.0,
        "devices": [
            {
                "id": "SG1",
                "kind": "sg_classical",
                "bus": 1,
                "params": { "H": 5.0, "D": 0.0, "Xdp": 0.2 }
            },
            {
                "id": "IBR2",
                "kind": "ibr_dual",
                "bus": 2,
                "rating_rule": "round10_125pct",
                "initial_mode": "GFL",
                "post_trip": { "rule": "rating_proportional", "incremental": true }
            }
        ]
    })json";

    gfl::dev::CaseDevices cdevs;
    std::string err;
    check(gfl::dev::load_devices_from_json_string(dev_json, "", cdevs, err),
          "load_devices_from_json_string succeeds");
    gfl::dev::DeviceRuntimeAllocation alloc;
    check(gfl::dev::materialize_device_allocation(net, pf, cdevs, alloc, err),
          "materialize_device_allocation succeeds");
    check(alloc.n_sg == 1 && alloc.n_ibr == 1 && alloc.nx_sg == 2 && alloc.nx_ibr == 17,
          "registry layout offsets match [SG(2) | IBR(17) | V(6)]");
    check(alloc.ny_total == 2 + 17 + 6, "registry ny_total == 25");

    // Verify full-network complex KCL mismatch I_inj - Y * V == 0 at y0
    std::vector<cdouble> Y;
    net.build_dynamic_ybus(pf.v_complex, Y);
    std::vector<cdouble> i_gen(3, cdouble(0.0, 0.0));
    {
        const auto& sg = alloc.sgs[0];
        gfl::TerminalPhasor v{alloc.y0[alloc.v_offset + 2 * sg.bus_idx],
                              alloc.y0[alloc.v_offset + 2 * sg.bus_idx + 1]};
        gfl::DeviceRuntimeView rt{1, gfl::IbrMode::GFL, sg.u0, 2, {}, 0.0};
        gfl::CurrentPhasor ic{};
        check(sg.device->eval_network_current(&alloc.y0[sg.state_offset], v, rt, ic) == gfl::OK,
              "alloc sg current");
        i_gen[sg.bus_idx] += cdouble(ic.ir, ic.ii);
    }
    {
        const auto& ibr = alloc.ibrs[0];
        gfl::TerminalPhasor v{alloc.y0[alloc.v_offset + 2 * ibr.bus_idx],
                              alloc.y0[alloc.v_offset + 2 * ibr.bus_idx + 1]};
        gfl::DeviceRuntimeView rt{1, ibr.spec.initial_mode, ibr.u0, 3, {}, 0.0};
        gfl::CurrentPhasor ic{};
        check(ibr.device->eval_network_current(&alloc.y0[ibr.state_offset], v, rt, ic) == gfl::OK,
              "alloc ibr current");
        i_gen[ibr.bus_idx] += cdouble(ic.ir, ic.ii);
    }

    double kcl_max = 0.0;
    for (int i = 0; i < 3; ++i) {
        cdouble yv(0.0, 0.0);
        for (int j = 0; j < 3; ++j) {
            yv += Y[static_cast<size_t>(j) * 3 + static_cast<size_t>(i)] * pf.v_complex[static_cast<size_t>(j)];
        }
        kcl_max = std::fmax(kcl_max, std::abs(i_gen[i] - yv));
    }
    check(kcl_max < 1e-11, "full-network equilibrium KCL residual < 1e-11");
}

} // namespace

int main() {
    test_sg_classical();
    test_sg_kundur6_and_excitation();
    test_ibr_dual_modes_vi_limiter_and_transfer();
    test_device_registry_and_full_grid_allocation();
    std::printf("test_devices_unit: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
