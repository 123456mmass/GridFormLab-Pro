"""Unit & WebSocket integration tests for GridFormLab-Pro backend engines (SSSA, Optimizer, Contingency, LaTeX, 118-Bus)."""

from __future__ import annotations

import asyncio
import json
import math
import pytest
import websockets

from backend.case_parser import get_case_topology, list_cases
from backend.contingency_scanner import run_contingency_scan_sync
from backend.latex_exporter import generate_latex_table
from backend.optimizer_engine import build_autotune_request, get_param_specs, run_optimizer_sync
from backend.optimizer_presets import (
    delete_custom_preset,
    list_optimizer_presets,
    save_custom_config_preset,
    save_tuned_profile,
)
from backend.server import run_server
from backend.sssa_lab import run_root_locus_sweep_sync, run_sssa_modal_sync


def test_ieee118_topology_and_catalog() -> None:
    cases = list_cases()
    cids = [c["case_id"] for c in cases]
    assert "ieee118_hybrid" in cids

    topo = get_case_topology("ieee118_hybrid")
    assert len(topo["buses"]) == 118
    assert len(topo["branches"]) == 186
    assert len(topo["sgs"]) == 15
    assert len(topo["ibrs"]) == 15
    assert topo["view_box"]["width"] == 1200.0
    for b in topo["buses"]:
        assert 0.0 < b["x"] < 1200.0
        assert 0.0 < b["y"] < 760.0


def test_sssa_modal_participation_and_root_locus() -> None:
    rep = run_sssa_modal_sync("ieee9_hybrid", gfm_indices=[0], k_z=1.0, solve_equil=True)
    assert rep["valid"] is True
    assert rep["nx_active"] >= 10
    assert len(rep["modes"]) > 0
    assert rep["critical_mode"] is not None

    # Participation factors across devices for oscillatory mode must be valid probabilities <= 1.01
    crit = rep["critical_mode"]
    assert len(crit["top_states"]) > 0
    assert len(crit["top_devices"]) > 0
    pf_sum = sum(d["pf"] for d in crit["top_devices"])
    assert 0.5 <= pf_sum <= 1.02
    assert len(crit["mode_shape"]) > 0

    # Parallel Root-Locus sweep over 3 k_z points
    sweep = run_root_locus_sweep_sync(
        {"case_id": "ieee9_hybrid", "sweep_param": "k_z", "gfm_indices": [0], "k_z_values": [0.8, 1.0, 1.2]}
    )
    assert len(sweep["steps"]) == 3
    assert all(s["valid"] for s in sweep["steps"])


@pytest.mark.parametrize("algo", ["nsga2", "cmaes", "bo"])
def test_real_dae_optimizer_all_three_algorithms(algo: str) -> None:
    specs = get_param_specs()
    assert len(specs) >= 10

    rep = run_optimizer_sync(
        {
            "case_id": "ieee9_hybrid",
            "algorithm": algo,
            "param_keys": ["gamma_on", "gamma_off", "M", "Dv"],
            "t_end_s": 1.2,
            "dt_s": 0.002,
            "pop_size": 4,
            "n_generations": 2,
            "seed": 7,
            "check_sssa": False,
            "constraints": {"i_max_pu": 1.50, "v_min_pu": 0.80, "zeta_min_pct": 5.0},
        }
    )
    assert rep["algorithm"] == algo
    assert rep["baseline"]["converged"] is True
    assert rep["best"] is not None
    assert rep["n_evals"] >= 5
    assert len(rep["pareto_front"]) >= 1
    assert len(rep["convergence"]) >= 2
    assert "sim_override" in rep["best"]
    assert math.isfinite(rep["best"]["gfm_duty_mvas"])
    assert math.isfinite(rep["best"]["severity_score"])
    # Verify zero-cost Before/After real-DAE waveform traces on baseline, best, and Pareto front
    for key in ("baseline", "best"):
        tr = rep[key].get("trace")
        assert tr is not None and len(tr["t"]) >= 3
        assert len(tr["t"]) == len(tr["f_sys_hz"]) == len(tr["v_min_pu"]) == len(tr["gfm_mva"])
    assert all(len((p.get("trace") or {}).get("t", [])) >= 3 for p in rep["pareto_front"])


def test_ne39_post_sg31_trip_sssa_and_root_locus() -> None:
    """Regression test matching exact user screenshot: NE39 + Trip SG31 + IBR30 GFM."""
    rep = run_sssa_modal_sync("ne39_5sg5ibr", gfm_indices=[0], k_z=1.0, trip_sg_index=0, solve_equil=True)
    assert rep["valid"] is True, rep.get("error")
    assert rep["nx_active"] > 40
    assert rep["critical_mode"] is not None
    assert math.isfinite(rep["df_equil_hz"])
    assert abs(rep["df_equil_hz"]) > 0.01  # Droop-shifted post-trip frequency slip!
    assert len(rep["critical_mode"]["top_devices"]) > 0
    assert len(rep["critical_mode"]["mode_shape"]) > 0

    sweep = run_root_locus_sweep_sync(
        {
            "case_id": "ne39_5sg5ibr",
            "sweep_param": "k_z",
            "gfm_indices": [0],
            "trip_sg_index": 0,
            "k_z_values": [0.9, 1.0, 1.1],
        }
    )
    assert len(sweep["steps"]) == 3
    assert all(s["valid"] for s in sweep["steps"])


def test_autotune_presets_and_persistence_crud(tmp_path) -> None:
    for cid in ("ieee9_hybrid", "ne39_5sg5ibr", "ieee118_hybrid"):
        for pid in ("auto_fast", "auto_eco_gfm", "auto_pareto"):
            req = build_autotune_request(cid, pid)
            assert req["case_id"] == cid
            assert req["algorithm"] in ("nsga2", "cmaes", "bo")
            assert len(req["param_keys"]) >= 4

    store = tmp_path / "opt_presets.json"
    init_p = list_optimizer_presets(store_path=store)
    assert len(init_p["builtin"]) == 3
    assert init_p["custom_configs"] == []

    saved_cfg = save_custom_config_preset(
        "My Fast CMA-ES",
        "Team baseline",
        {"algorithm": "cmaes", "param_keys": ["gamma_on", "M"], "pop_size": 6, "n_generations": 3},
        store_path=store,
    )
    saved_prof = save_tuned_profile(
        "Best IEEE9 Run",
        "ieee9_hybrid",
        "cmaes",
        {"params": {"gamma_on": 0.25, "M": 3.5}, "gfm_duty_mvas": 120.0, "peak_df_hz": 0.21, "v_min_pu": 0.96, "i_peak_pu": 0.88, "severity_score": 0.35, "feasible": True},
        store_path=store,
    )
    after = list_optimizer_presets(store_path=store)
    assert len(after["custom_configs"]) == 1
    assert len(after["saved_profiles"]) == 1

    d1 = delete_custom_preset(saved_cfg["id"], "custom_configs", store_path=store)
    d2 = delete_custom_preset(saved_prof["id"], "saved_profiles", store_path=store)
    assert d1["deleted"] is True and d2["deleted"] is True
    assert list_optimizer_presets(store_path=store)["custom_configs"] == []


def test_contingency_scanner_sg_lines_and_cct() -> None:
    rep = run_contingency_scan_sync(
        {
            "case_id": "ieee9_hybrid",
            "scan_sg_trips": True,
            "scan_line_outages": True,
            "scan_bus_cct": True,
            "compare_fixed": True,
            "t_fault_s": 0.2,
            "t_end_s": 1.5,
            "dt_s": 0.002,
            "cct_min_s": 0.02,
            "cct_max_s": 0.20,
            "cct_iters": 2,
            "max_lines": 2,
            "max_buses": 2,
        }
    )
    assert rep["summary"]["total_contingencies"] >= 4
    kinds = {it["kind"] for it in rep["items"]}
    assert "sg_trip" in kinds
    assert "bus_cct" in kinds
    assert len(rep["bus_risk_map"]) > 0
    for it in rep["items"]:
        assert it["adaptive_status"] in ("PASS", "MARGINAL", "FAIL")
        assert len(it["sim_events"]) >= 1


def test_latex_exporter_all_kinds() -> None:
    t_sim = generate_latex_table(
        "simulation",
        {"case_name": "NE-39", "rows": [{"label": "Adaptive", "t_end_s": 250.0, "v_min_pu": 0.94, "max_df_hz": 0.42, "gfm_duty_mvas": 1200.0, "status": "PASS"}]},
    )
    assert "\\toprule" in t_sim and "\\bottomrule" in t_sim and "Adaptive" in t_sim

    t_sssa = generate_latex_table(
        "sssa",
        {"case_id": "ne39_5sg5ibr", "modes": [{"sigma": -0.45, "f_hz": 0.82, "zeta_pct": 8.7, "dominant_device": "SG1", "top_states": [{"state": "SG1.delta", "pf": 0.42}]}]},
    )
    assert "\\begin{table}" in t_sssa and "SG1" in t_sssa

    t_opt = generate_latex_table(
        "optimizer",
        {
            "algorithm": "NSGA-II",
            "case_id": "ne39_5sg5ibr",
            "baseline": {"gfm_duty_mvas": 500.0, "peak_df_hz": 0.45, "v_min_pu": 0.91, "i_peak_pu": 1.05, "zeta_min_pct": 8.0, "severity_score": 0.62},
            "best": {"gfm_duty_mvas": 340.0, "peak_df_hz": 0.39, "v_min_pu": 0.93, "i_peak_pu": 1.01, "zeta_min_pct": 11.2, "severity_score": 0.51},
        },
    )
    assert "NSGA-II" in t_opt and "340.0" in t_opt

    t_cont = generate_latex_table(
        "contingency",
        {"case_id": "ieee9_hybrid", "items": [{"label": "Trip SG1", "kind": "sg_trip", "adaptive_status": "PASS", "fixed_status": "FAIL", "adaptive_v_min_pu": 0.93}]},
    )
    assert "Trip SG1" in t_cont and "PASS" in t_cont


def test_pro_ws_endpoints_roundtrip() -> None:
    async def _run() -> None:
        server = await run_server("127.0.0.1", 0)
        port = server.sockets[0].getsockname()[1]
        try:
            async with websockets.connect(f"ws://127.0.0.1:{port}/ws") as ws:
                # 1) Param specs
                await ws.send(json.dumps({"type": "get_optimizer_param_specs", "req_id": "r1"}))
                msg = json.loads(await ws.recv())
                assert msg["type"] == "optimizer_param_specs"
                assert len(msg["specs"]) >= 10

                # 2) SSSA Modal
                await ws.send(json.dumps({"type": "run_sssa_modal", "req_id": "r2", "case_id": "ieee9_hybrid", "gfm_indices": [0]}))
                msg = json.loads(await ws.recv())
                assert msg["type"] == "sssa_modal_result"
                assert msg["report"]["valid"] is True

                # 3) LaTeX export
                await ws.send(
                    json.dumps(
                        {
                            "type": "export_latex_table",
                            "req_id": "r3",
                            "kind": "sssa",
                            "payload": {"case_id": "ieee9_hybrid", "modes": msg["report"]["modes"][:3]},
                        }
                    )
                )
                msg = json.loads(await ws.recv())
                assert msg["type"] == "latex_export"
                assert "\\begin{table}" in msg["tex"]
        finally:
            server.close()
            await server.wait_closed()

    asyncio.run(_run())
