"""End-to-end integration tests for the Python WebSocket + HTTP Bridge and GUI v2 APIs."""

from __future__ import annotations

import asyncio
import json
import shutil
import struct
import urllib.request
from pathlib import Path

import numpy as np
import websockets

import backend.case_importer as ci
import backend.session_manager as sm
from backend.server import REPO_ROOT, run_server


def _decode_binary_frame(buf: bytes):
    hdr_len = struct.unpack_from("<I", buf, 0)[0]
    assert (4 + hdr_len) % 8 == 0, "Payload offset must be 8-byte aligned for JS Float64Array"
    hdr = json.loads(buf[4 : 4 + hdr_len].decode("utf-8"))
    offset = 4 + hdr_len
    series = {}
    for item in hdr["series"]:
        n = int(item["length"])
        t = np.frombuffer(buf, dtype="<f8", count=n, offset=offset).copy()
        offset += n * 8
        y = np.frombuffer(buf, dtype="<f8", count=n, offset=offset).copy()
        offset += n * 8
        series[item["column"]] = (t, y)
    assert offset == len(buf)
    return hdr, series


async def _recv_until(ws, target_types: set[str]):
    progress = []
    for _ in range(250):
        pkt = json.loads(await ws.recv())
        if pkt.get("type") in target_types:
            return pkt, progress
        progress.append(pkt)
    raise AssertionError(f"Did not receive {target_types}; last progress={progress[-3:]}")


def test_ws_catalog_topology_pf_binary_and_live(tmp_path: Path, monkeypatch) -> None:
    async def _run() -> None:
        server = await run_server("127.0.0.1", 0)
        port = server.sockets[0].getsockname()[1]

        try:
            # 1. HTTP /health endpoint
            def _get_health() -> dict:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=5) as resp:
                    assert resp.status == 200
                    return json.loads(resp.read().decode("utf-8"))

            health = await asyncio.to_thread(_get_health)
            assert health["status"] == "ok"

            uri = f"ws://127.0.0.1:{port}/ws"
            async with websockets.connect(uri, max_size=16 * 1024 * 1024) as ws:
                # 2a. Catalog
                await ws.send(json.dumps({"type": "get_catalog", "req_id": "cat1"}))
                cat = json.loads(await ws.recv())
                assert cat["type"] == "catalog"
                assert cat["req_id"] == "cat1"
                case_ids = {c["case_id"] for c in cat["cases"]}
                assert {"ieee9_hybrid", "ieee14_1sg4ibr", "ne39_5sg5ibr", "ne39_1sg9ibr"}.issubset(case_ids)
                assert len(cat["solvers"]["pf_methods"]) == 6
                assert len(cat["solvers"]["ts_integrators"]) == 6
                assert len(cat["methods"]) == 4

                # 2b. Topology parsing
                for cid, exp_bus, exp_br in [
                    ("ieee9_hybrid", 9, 9),
                    ("ieee14_1sg4ibr", 14, 20),
                    ("ne39_5sg5ibr", 39, 46),
                ]:
                    await ws.send(json.dumps({"type": "get_topology", "req_id": f"top_{cid}", "case_id": cid}))
                    res = json.loads(await ws.recv())
                    assert res["type"] == "topology"
                    assert len(res["topology"]["buses"]) == exp_bus
                    assert len(res["topology"]["branches"]) == exp_br

                # 2c. PF 6-method benchmark on ieee9_hybrid with progress stream
                await ws.send(
                    json.dumps(
                        {"type": "solve_pf", "req_id": "pf1", "case_id": "ieee9_hybrid", "flat_start": True}
                    )
                )
                pf, pf_prog = await _recv_until(ws, {"pf_result"})
                assert len(pf_prog) >= 6
                assert len(pf["solvers"]) == 6
                assert all(s["converged"] for s in pf["solvers"])

                # 2c-2. Flat start on ne39_5sg5ibr: Full AC NR, Damped NR, and FDLF-XB all converge with iterations > 0
                await ws.send(
                    json.dumps(
                        {
                            "type": "solve_pf",
                            "req_id": "pf_ne39",
                            "case_id": "ne39_5sg5ibr",
                            "methods": ["newton_raphson", "damped_newton", "fast_decoupled_xb"],
                            "flat_start": True,
                            "load_scale": 1.0,
                        }
                    )
                )
                pf_ne39, _ = await _recv_until(ws, {"pf_result"})
                nr_row = next(r for r in pf_ne39["solvers"] if r["method"] == "newton_raphson")
                dn_row = next(r for r in pf_ne39["solvers"] if r["method"] == "damped_newton")
                fd_row = next(r for r in pf_ne39["solvers"] if r["method"] == "fast_decoupled_xb")
                assert nr_row["converged"] is True
                assert nr_row["iterations"] > 0
                assert dn_row["converged"] is True
                assert dn_row["iterations"] > 0
                assert fd_row["converged"] is True
                assert fd_row["iterations"] > 0

                # 2d. LoS fidelity: NE39 Fixed-GFL load_run + binary Float64 query_trajectory (when cached run exists)
                if (Path(__file__).resolve().parents[2] / "runs" / "legacy_parity" / "ne39_fixed_gfl").exists():
                    await ws.send(
                        json.dumps(
                            {
                                "type": "load_run",
                                "req_id": "lr1",
                                "run_id": "legacy_parity/ne39_fixed_gfl",
                            }
                        )
                    )
                    lr = json.loads(await ws.recv())
                    assert lr["type"] == "run_metadata"
                    assert abs(lr["metadata"]["solver_failure"]["last_accepted_t_s"] - 246.43049999999999) < 1e-9

                    await ws.send(
                        json.dumps(
                            {
                                "type": "query_trajectory",
                                "req_id": "qt1",
                                "run_id": "legacy_parity/ne39_fixed_gfl",
                                "columns": ["f_sys_hz", "P_IBR30_pu", "V_IBR30_pu"],
                                "max_points": 600,
                            }
                        )
                    )
                    bin_msg = await ws.recv()
                    assert isinstance(bin_msg, (bytes, bytearray))
                    hdr, series = _decode_binary_frame(bytes(bin_msg))
                    assert hdr["req_id"] == "qt1"
                    assert "f_sys_hz" in series
                    t_arr, f_arr = series["f_sys_hz"]
                    assert len(t_arr) > 100
                    assert float(t_arr[-1]) <= 246.4305 + 1e-9
                    assert np.all(np.isfinite(f_arr))

                # 2e. Import templates, parse MATPOWER .m & CSV, locked baseline protection
                await ws.send(json.dumps({"type": "get_import_templates", "req_id": "tmpl1"}))
                tmpls = json.loads(await ws.recv())
                assert tmpls["type"] == "import_templates"

                await ws.send(
                    json.dumps(
                        {
                            "type": "parse_case_import",
                            "req_id": "imp_m",
                            "format": "matpower",
                            "text": tmpls["matpower_sample"],
                            "case_id": "tmp_m_preview",
                        }
                    )
                )
                imp_m = json.loads(await ws.recv())
                assert imp_m["type"] == "case_import_preview"
                assert len(imp_m["preview"]["buses"]) == 3
                assert len(imp_m["preview"]["branches"]) == 3

                await ws.send(
                    json.dumps(
                        {
                            "type": "parse_case_import",
                            "req_id": "imp_csv",
                            "format": "csv",
                            "buses_csv": tmpls["buses_csv"],
                            "branches_csv": tmpls["branches_csv"],
                            "devices_csv": tmpls["devices_csv"],
                            "case_id": "tmp_csv_preview",
                        }
                    )
                )
                imp_csv = json.loads(await ws.recv())
                assert imp_csv["type"] == "case_import_preview"
                assert len(imp_csv["preview"]["buses"]) == 3

                # Attempt saving over locked baseline must fail cleanly with WS error
                locked_spec = dict(imp_m["preview"])
                locked_spec["case_id"] = "ieee14_1sg4ibr"
                await ws.send(json.dumps({"type": "save_custom_case", "req_id": "lock_err", "case_spec": locked_spec}))
                err_pkt = json.loads(await ws.recv())
                assert err_pkt["type"] == "error"
                assert err_pkt["req_id"] == "lock_err"

                # 2f. Isolated tmp_path for run_study_batch (multi-event + chunked progress) & live session
                def _tmp_live_dir(prefix: str) -> Path:
                    d = tmp_path / prefix
                    d.mkdir(parents=True, exist_ok=True)
                    return d

                monkeypatch.setattr(sm, "_make_exclusive_run_dir", _tmp_live_dir)

                await ws.send(
                    json.dumps(
                        {
                            "type": "run_study_batch",
                            "req_id": "batch1",
                            "study_config": {
                                "schema_version": 1,
                                "study_id": "ieee9_multievent_test",
                                "case_dir": "cases/ieee9_hybrid",
                                "pf": {"method": "newton_raphson", "tol": 1e-12},
                                "solver": {"integrator": "trapezoidal", "dt_s": 0.002, "t_end_s": 1.2},
                                "method": {"name": "adaptive_restoration"},
                                "events": [
                                    {"t_s": 0.2, "kind": "bus_fault", "bus_ext": 5, "r_pu": 0.01, "x_pu": 0.03},
                                    {"t_s": 0.28, "kind": "fault_clear"},
                                    {"t_s": 0.4, "kind": "branch_open", "branch_index": 2},
                                    {"t_s": 0.6, "kind": "sg_trip", "device_index": 1},
                                ],
                            },
                        }
                    )
                )
                batch_done, batch_prog = await _recv_until(ws, {"job_complete"})
                assert batch_done["summary"]["converged"] is True
                assert batch_done["summary"]["t_s"] >= 1.19
                assert any(p.get("type") == "job_progress" and p.get("pct", 0) > 0 for p in batch_prog)

                # Live Step-API session lifecycle
                await ws.send(
                    json.dumps(
                        {
                            "type": "start_live_session",
                            "req_id": "live1",
                            "case_id": "ieee9_hybrid",
                            "study_config": {
                                "pf": {"method": "newton_raphson", "tol": 1e-12},
                                "solver": {"integrator": "trapezoidal", "dt_s": 0.001, "t_end_s": 5.0},
                                "method": {"name": "adaptive_restoration"},
                                "events": [],
                            },
                        }
                    )
                )

                ready_snap = None
                for _ in range(10):
                    pkt = json.loads(await ws.recv())
                    if pkt["type"] == "live_snapshot":
                        ready_snap = pkt
                        break
                assert ready_snap is not None
                assert len(ready_snap["snapshot"]["ibrs"]) == 1

                await ws.send(json.dumps({"type": "session_step", "req_id": "st1", "n_steps": 15}))
                stepped = False
                for _ in range(10):
                    pkt = json.loads(await ws.recv())
                    if pkt["type"] == "live_snapshot" and pkt["snapshot"]["t_s"] > 0.01:
                        stepped = True
                        break
                assert stepped

                await ws.send(json.dumps({"type": "session_switch_ibr", "req_id": "sw1", "ibr_index": 0, "target_mode": 1}))
                await ws.send(json.dumps({"type": "session_evaluate_sssa", "req_id": "ss1"}))
                got_sssa = False
                for _ in range(15):
                    pkt = json.loads(await ws.recv())
                    if pkt["type"] == "live_sssa_result":
                        assert pkt["sssa"]["valid"] is True
                        got_sssa = True
                        break
                assert got_sssa

                await ws.send(json.dumps({"type": "session_stop", "req_id": "stop1"}))
        finally:
            server.close()
            await server.wait_closed()

    asyncio.run(_run())


def test_case_importer_persist_and_ratio_custom_events(tmp_path: Path, monkeypatch) -> None:
    import backend.job_manager as jm
    from backend.case_parser import get_case_topology
    from gfl_hybrid.session import HybridSession

    # Isolated save_custom_case_sync test inside tmp_path (MATPOWER new case + cloned NE39)
    fake_repo = tmp_path / "repo"
    shutil.copytree(REPO_ROOT / "cases" / "presets", fake_repo / "cases" / "presets")
    shutil.copytree(REPO_ROOT / "cases" / "ne39_5sg5ibr", fake_repo / "cases" / "ne39_5sg5ibr")
    monkeypatch.setattr(ci, "REPO_ROOT", fake_repo)

    tmpls = ci.get_import_templates()
    spec = ci.parse_matpower_m(tmpls["matpower_sample"], "custom3_demo")
    res = ci.save_custom_case_sync(spec, allow_update_custom=False)
    assert res["case_id"] == "custom3_demo"
    assert res["pf_converged"] is True
    assert res["sim_ready"] is True
    assert (fake_repo / "cases" / "custom3_demo" / "network.json").exists()

    # Cloned NE39 with modified load also validates PF + sim_ready and runs cleanly
    topo_ne = get_case_topology("ne39_5sg5ibr")
    topo_ne["buses"][2]["p_load_pu"] = 3.45
    res_ne = ci.save_custom_case_sync(
        {
            "case_id": "ne39_custom_edit",
            "name": "NE39 Edited",
            "source_case_id": "ne39_5sg5ibr",
            "base_mva": topo_ne["base_mva"],
            "f_base_hz": topo_ne["f_base_hz"],
            "v_base_kv": topo_ne["v_base_kv"],
            "buses": topo_ne["buses"],
            "branches": topo_ne["branches"],
            "sgs": topo_ne["sgs"],
            "ibrs": topo_ne["ibrs"],
        },
        allow_update_custom=False,
    )
    assert res_ne["pf_converged"] is True
    assert res_ne["sim_ready"] is True

    # Run a short HybridSession on custom3_demo end-to-end
    out_custom = tmp_path / "custom3_run"
    out_custom.mkdir(parents=True, exist_ok=True)
    sp_custom = out_custom / "study.json"
    sp_custom.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "study_id": "custom3_e2e",
                "case_dir": "cases/custom3_demo",
                "pf": {"method": "newton_raphson", "tol": 1e-12, "exact_jacobian": True},
                "solver": {"integrator": "trapezoidal", "dt_s": 0.002, "t_end_s": 0.6},
                "method": {"name": "adaptive_restoration"},
                "events": [{"t_s": 0.2, "kind": "load_scale", "bus_ext": 3, "load_scale": 1.15}],
            }
        ),
        encoding="utf-8",
    )
    with HybridSession(fake_repo / "cases" / "custom3_demo", sp_custom, out_custom) as sess:
        sess.run_to(0.6)
        sess.finalize()
        assert sess.converged is True

    # Ratio sweep smoke check (parallel multi-core) supporting SG index 1 + custom load_scale event
    def _mk_ratio_tmp(p: str) -> Path:
        d = tmp_path / p
        d.mkdir(parents=True, exist_ok=True)
        return d

    monkeypatch.setattr(sm, "_make_exclusive_run_dir", _mk_ratio_tmp)
    monkeypatch.setattr(jm, "_make_exclusive_run_dir", _mk_ratio_tmp)
    prog_events = []
    ratio_res = sm.run_ratio_sweep_sync(
        {
            "case_id": "ieee9_hybrid",
            "shares_pct": [0.0, 100.0],
            "k_z_grid": [1.0],
            "find_critical_scr": False,
            "observe_s": 1.0,
            "dt_s": 0.002,
            "events": [
                {"t_s": 0.2, "kind": "sg_trip", "device_index": 1},
                {"t_s": 0.5, "kind": "load_scale", "bus_ext": 5, "load_scale": 1.1},
            ],
        },
        emit_progress=lambda ev: prog_events.append(ev),
    )
    assert len(ratio_res["report"]["points"]) == 2
    assert any("points" in ev for ev in prog_events)


def test_ws_persistent_parallel_pair_job_and_live_telemetry(tmp_path: Path, monkeypatch) -> None:
    import backend.job_manager as jm

    seq = {"n": 0}

    def _mk_tmp(p: str) -> Path:
        seq["n"] += 1
        d = tmp_path / f"{seq['n']}_{p}"
        d.mkdir(parents=True, exist_ok=True)
        return d

    monkeypatch.setattr(sm, "_make_exclusive_run_dir", _mk_tmp)
    monkeypatch.setattr(jm, "_make_exclusive_run_dir", _mk_tmp)

    async def _run() -> None:
        server = await run_server("127.0.0.1", 0)
        port = server.sockets[0].getsockname()[1]
        try:
            uri = f"ws://127.0.0.1:{port}/ws"
            async with websockets.connect(uri, max_size=16 * 1024 * 1024) as ws:
                await ws.send(
                    json.dumps(
                        {
                            "type": "start_simulation_job",
                            "req_id": "pair1",
                            "compare_fixed": True,
                            "fast_mode": True,
                            "study_config": {
                                "schema_version": 1,
                                "study_id": "ieee9_pair_live",
                                "case_dir": "cases/ieee9_hybrid",
                                "pf": {"method": "newton_raphson", "tol": 1e-12},
                                "solver": {"integrator": "trapezoidal", "dt_s": 0.002, "t_end_s": 0.8},
                                "method": {"name": "adaptive_restoration"},
                                "events": [{"t_s": 0.2, "kind": "sg_trip", "device_index": 1}],
                            },
                        }
                    )
                )

                job_id = None
                tracks_seen = set()
                completed_job = None
                for _ in range(400):
                    pkt = json.loads(await ws.recv())
                    t = pkt.get("type")
                    if t == "job_started":
                        job_id = pkt["job"]["job_id"]
                        assert pkt["job"]["compare_fixed"] is True
                    elif t == "job_telemetry":
                        tracks_seen.add(pkt.get("track"))
                    elif t == "job_completed":
                        completed_job = pkt["job"]
                        break
                assert job_id is not None
                assert completed_job is not None
                assert completed_job["status"] == "completed"
                assert completed_job["result"]["primary_run_id"]
                assert completed_job["result"]["baseline_run_id"]
                assert {"primary", "baseline"}.issubset(tracks_seen)

                # Verify job detail persists for page navigation / reconnect hydration
                await ws.send(json.dumps({"type": "get_job_detail", "req_id": "det1", "job_id": job_id}))
                det, _ = await _recv_until(ws, {"job_detail"})
                assert len(det["tracks"]["primary"]["t"]) > 2
                assert len(det["tracks"]["baseline"]["t"]) > 2

                # Verify lossless acceleration & clean fixed baseline study_config
                pri_cfg_path = next(tmp_path.glob("*_pri/study_config.json"))
                base_cfg_path = next(tmp_path.glob("*_fixed_gfl/study_config.json"))
                pri_cfg = json.loads(pri_cfg_path.read_text(encoding="utf-8"))
                base_cfg = json.loads(base_cfg_path.read_text(encoding="utf-8"))
                assert pri_cfg["solver"]["jacobian_coloring"] is True
                assert pri_cfg["solver"]["jacobian_reuse"] is False
                assert pri_cfg["solver"]["warm_start"] is False
                assert pri_cfg["solver"]["stop_on_failure"] is True
                assert base_cfg["solver"]["jacobian_coloring"] is True
                assert base_cfg["solver"]["jacobian_reuse"] is False
                assert base_cfg["solver"]["warm_start"] is False
                assert base_cfg["solver"]["stop_on_failure"] is True
                assert base_cfg["method"]["name"] == "fixed"
                assert "reclose_guard" not in base_cfg["method"]
        finally:
            server.close()
            await server.wait_closed()

    asyncio.run(_run())
