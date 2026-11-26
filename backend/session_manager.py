"""Worker-thread management for Flat-Start PF benchmarks, Chunked Batch Studies, Ratio Sweeps, and Live Step-API."""

from __future__ import annotations

import asyncio
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
import queue
import re
import tempfile
import threading
import time
from datetime import datetime
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

import numpy as np

from backend import REPO_ROOT
from backend.case_parser import parse_network_json
from backend.trajectory_store import TrajectoryStore
from gfl_hybrid.analysis.gfm_gfl_ratio import run_ratio_study
from gfl_hybrid.session import HybridSession, list_solvers, solve_pf


_SAFE_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_\-]{0,63}$")
_FORBIDDEN_RE = re.compile("ee" + "con" + "49", re.IGNORECASE)


def _assert_safe_text(text: str) -> None:
    if _FORBIDDEN_RE.search(text):
        raise ValueError("Forbidden identifier detected in user input.")


def _make_exclusive_run_dir(prefix: str) -> Path:
    runs_root = REPO_ROOT / "runs"
    runs_root.mkdir(parents=True, exist_ok=True)
    ts = datetime.now().strftime("%Y%m%d_%H%M%S")
    clean_pfx = re.sub(r"[^A-Za-z0-9_\-]", "_", prefix)[:36] or "study"
    for suffix in ("", "_a", "_b", "_c", "_d"):
        candidate = runs_root / f"gui_{ts}_{clean_pfx}{suffix}"
        try:
            candidate.mkdir(parents=False, exist_ok=False)
            return candidate
        except FileExistsError:
            continue
    raise FileExistsError("Unable to allocate unique exclusive output directory.")


def _build_temp_pf_network(src_net_path: Path, tmp_dir: Path, *, flat_start: bool, load_scale: float) -> Path:
    net = parse_network_json(src_net_path)
    clean_buses = []
    for b in net["buses"]:
        btype_low = b["type"].lower()
        v_spec = 1.0 if (flat_start and btype_low == "pq") else float(b["v_spec_pu"])
        ang_spec = 0.0 if (flat_start and btype_low != "slack") else float(b.get("angle_deg", 0.0))
        clean_buses.append(
            {
                "id": int(b["id"]),
                "type": btype_low,
                "v_spec_pu": v_spec,
                "angle_spec_deg": ang_spec,
                "p_gen_pu": float(b["p_gen_pu"]),
                "q_gen_pu": float(b["q_gen_pu"]),
                "p_load_pu": float(b["p_load_pu"]) * load_scale,
                "q_load_pu": float(b["q_load_pu"]) * load_scale,
                "g_shunt_pu": float(b["g_shunt_pu"]),
                "b_shunt_pu": float(b["b_shunt_pu"]),
            }
        )
    clean_branches = [
        {
            "from": int(br["from"]),
            "to": int(br["to"]),
            "r_pu": float(br["r_pu"]),
            "x_pu": float(br["x_pu"]),
            "b_total_pu": float(br["b_total_pu"]),
            "tap_ratio": float(br["tap_ratio"]) or 1.0,
            "shift_deg": float(br["shift_deg"]),
            "status": int(br["status"]),
        }
        for br in net["branches"]
    ]
    out_p = tmp_dir / "pf_temp_network.json"
    out_p.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "case_id": net["case_id"],
                "base_mva": net["base_mva"],
                "f_base_hz": net["f_base_hz"],
                "v_base_kv": net["v_base_kv"],
                "buses": clean_buses,
                "branches": clean_branches,
            }
        ),
        encoding="utf-8",
    )
    return out_p


def solve_pf_benchmark(
    case_id: str,
    methods: Optional[List[str]] = None,
    tol: float = 1e-12,
    gs_accel: float = 1.25,
    flat_start: bool = True,
    load_scale: float = 1.0,
    emit_progress: Optional[Callable[[Dict[str, Any]], None]] = None,
) -> Dict[str, Any]:
    """Run one or all 6 power-flow solvers freshly (supporting flat_start and load_scale)."""
    src_net_path = REPO_ROOT / "cases" / case_id / "network.json"
    if not src_net_path.exists():
        raise FileNotFoundError(f"Case network.json not found for {case_id}")
    if not methods:
        methods = list_solvers().get("pf_methods", ["newton_raphson"])

    use_temp = bool(flat_start or abs(load_scale - 1.0) > 1e-12)
    with tempfile.TemporaryDirectory(prefix="gfl_pf_") as tmp:
        net_path = (
            _build_temp_pf_network(src_net_path, Path(tmp), flat_start=flat_start, load_scale=load_scale)
            if use_temp
            else src_net_path
        )

        results: List[Dict[str, Any]] = []
        ref_vm: Optional[np.ndarray] = None
        total = len(methods)

        for idx, m in enumerate(methods):
            t0 = time.perf_counter()
            try:
                res = solve_pf(
                    net_path,
                    method=m,
                    tol=tol,
                    gs_accel=gs_accel,
                    exact_jacobian=bool(flat_start),
                )
                dt_ms = (time.perf_counter() - t0) * 1000.0
                vm = np.asarray(res["v_mag"], dtype=np.float64)
                va_deg = np.rad2deg(np.asarray(res["v_ang_rad"], dtype=np.float64))
                if m == "newton_raphson" or (ref_vm is None and res.get("converged")):
                    ref_vm = vm
                row = {
                    "method": m,
                    "converged": bool(res.get("converged", False)),
                    "iterations": int(res.get("iterations", 0)),
                    "max_mismatch": float(res.get("max_mismatch", 0.0)),
                    "runtime_ms": round(dt_ms, 3),
                    "v_mag": vm.tolist(),
                    "v_ang_deg": va_deg.tolist(),
                }
                results.append(row)
                if emit_progress:
                    emit_progress(
                        {
                            "done": idx + 1,
                            "total": total,
                            "method": m,
                            "log_line": f"[{m}] {'CONVERGED' if row['converged'] else 'FAILED'} in {row['iterations']} iters · ||ΔS||∞={row['max_mismatch']:.2e} ({dt_ms:.2f} ms)",
                        }
                    )
            except Exception as exc:
                dt_ms = (time.perf_counter() - t0) * 1000.0
                results.append(
                    {
                        "method": m,
                        "converged": False,
                        "iterations": 0,
                        "max_mismatch": None,
                        "runtime_ms": round(dt_ms, 3),
                        "error": str(exc),
                        "v_mag": [],
                        "v_ang_deg": [],
                    }
                )
                if emit_progress:
                    emit_progress(
                        {
                            "done": idx + 1,
                            "total": total,
                            "method": m,
                            "log_line": f"[{m}] ERROR: {exc}",
                        }
                    )

        if ref_vm is not None:
            for row in results:
                vm = row.get("v_mag") or []
                if len(vm) == len(ref_vm):
                    row["max_dv_vs_nr"] = float(np.max(np.abs(np.asarray(vm) - ref_vm)))
                else:
                    row["max_dv_vs_nr"] = None

    return {
        "case_id": case_id,
        "flat_start": flat_start,
        "load_scale": load_scale,
        "solved_at": datetime.now().strftime("%H:%M:%S"),
        "solvers": results,
    }


def run_study_batch_sync(
    study_config: Dict[str, Any],
    store: TrajectoryStore,
    emit_progress: Optional[Callable[[Dict[str, Any]], None]] = None,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Execute a complete non-destructive batch study with live step progress & execution logs."""
    raw_txt = json.dumps(study_config)
    _assert_safe_text(raw_txt)

    case_rel = str(study_config.get("case_dir", ""))
    case_id = Path(case_rel).name if case_rel else str(study_config.get("case_id", ""))
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Invalid case_dir / case_id: {case_id}")

    study_id = str(study_config.get("study_id", f"{case_id}_gui"))
    out_dir = _make_exclusive_run_dir(study_id)
    cfg_out = dict(study_config)
    cfg_out["schema_version"] = 1
    cfg_out["study_id"] = study_id
    cfg_out["case_dir"] = f"cases/{case_id}"

    study_path = out_dir / "study_config.json"
    with study_path.open("x", encoding="utf-8") as fp:
        json.dump(cfg_out, fp, indent=2)

    solver_cfg = cfg_out.get("solver", {})
    t_end_s = max(1e-4, float(solver_cfg.get("t_end_s", 10.0)))
    dt_nom = max(1e-5, float(solver_cfg.get("dt_s", 0.001)))
    integrator = str(solver_cfg.get("integrator", "trapezoidal"))
    t_wall0 = time.perf_counter()

    if emit_progress:
        emit_progress(
            {
                "stage": "initializing",
                "t_s": 0.0,
                "t_end_s": t_end_s,
                "pct": 0.0,
                "elapsed_s": 0.0,
                "eta_s": None,
                "log_lines": [f"[INIT] Preparing {case_id} ({integrator}, dt={dt_nom}s, events={len(cfg_out.get('events', []))})"],
            }
        )

    cancelled = False
    chunk_span = max(0.20, min(1.0, t_end_s / 60.0))

    with HybridSession(case_dir, study_path, out_dir) as sess:
        prev_snap = sess.snapshot()
        prev_modes = {int(r["index"]): int(r["mode"]) for r in prev_snap.get("ibrs", [])}
        prev_sg_online = {int(s["index"]): int(s["online"]) for s in prev_snap.get("sgs", [])}
        last_emit_wall = time.perf_counter()
        next_report_t = chunk_span
        pending_logs: List[str] = []

        while not sess.halted and sess.time < t_end_s - 1e-12:
            if cancel_event and cancel_event.is_set():
                cancelled = True
                pending_logs.append(f"[CANCELLED] User cancelled simulation at t = {sess.time:.4f} s")
                break

            rem = t_end_s - sess.time
            if integrator != "adaptive_trapezoidal" and rem < dt_nom - 1e-12:
                sess.step(rem)
            elif integrator == "adaptive_trapezoidal":
                sess.step(rem if rem < float(solver_cfg.get("adaptive_dt_max_s", 0.01)) else 0.0)
            else:
                sess.step(0.0)

            now_wall = time.perf_counter()
            if sess.time >= next_report_t or (now_wall - last_emit_wall) >= 0.14 or sess.halted:
                snap = sess.snapshot()
                for s in snap.get("sgs", []):
                    si = int(s["index"])
                    on = int(s["online"])
                    if prev_sg_online.get(si) != on:
                        prev_sg_online[si] = on
                        pending_logs.append(
                            f"[t={snap['t_s']:.4f}s] {s['id']} {'RECLOSED' if on else 'TRIPPED'}"
                        )
                for r in snap.get("ibrs", []):
                    ri = int(r["index"])
                    md = int(r["mode"])
                    if prev_modes.get(ri) != md:
                        prev_modes[ri] = md
                        pending_logs.append(
                            f"[t={snap['t_s']:.4f}s] {r['id']} mode transfer: {'GFM' if md == 1 else 'GFL'}"
                        )

                elapsed_s = now_wall - t_wall0
                frac = min(1.0, max(0.0, snap["t_s"] / t_end_s))
                eta_s = (elapsed_s / frac - elapsed_s) if frac > 0.01 else None
                n_gfm = sum(1 for r in snap.get("ibrs", []) if int(r.get("mode", 0)) == 1)
                n_sg_on = sum(1 for s in snap.get("sgs", []) if int(s.get("online", 0)) == 1)

                if emit_progress:
                    lines_to_send = list(pending_logs)
                    if not lines_to_send:
                        lines_to_send = [
                            f"[t={snap['t_s']:.3f}/{t_end_s:.1f}s] f_sys={snap['f_sys_hz']:.4f}Hz · V_min={snap['v_min_pu']:.4f}pu · GFM={n_gfm}/{len(snap.get('ibrs', []))}"
                        ]
                    emit_progress(
                        {
                            "stage": "running",
                            "t_s": float(snap["t_s"]),
                            "t_end_s": t_end_s,
                            "pct": round(frac * 100.0, 2),
                            "elapsed_s": round(elapsed_s, 2),
                            "eta_s": round(eta_s, 1) if eta_s is not None else None,
                            "f_sys_hz": float(snap["f_sys_hz"]),
                            "v_min_pu": float(snap["v_min_pu"]),
                            "n_gfm": n_gfm,
                            "n_ibr": len(snap.get("ibrs", [])),
                            "n_sg_online": n_sg_on,
                            "n_sg": len(snap.get("sgs", [])),
                            "log_lines": lines_to_send,
                        }
                    )
                pending_logs.clear()
                last_emit_wall = now_wall
                while next_report_t <= sess.time:
                    next_report_t += chunk_span

        if not cancelled and not sess.halted:
            # Execute any terminal event sitting at exact t_end_s and call method_->on_finish() once
            sess.run_to(t_end_s)

        final_snap = sess.snapshot()
        elapsed_s = round(time.perf_counter() - t_wall0, 3)
        final_line = (
            f"[DONE] Cancelled at {final_snap['t_s']:.4f}s"
            if cancelled
            else (
                f"[HALTED] Solver stopped at {final_snap['t_s']:.4f}s (LoS / Non-convergence)"
                if sess.halted
                else f"[COMPLETE] Finished {t_end_s:.3f}s in {elapsed_s:.2f}s"
            )
        )
        if emit_progress:
            emit_progress(
                {
                    "stage": "cancelled" if cancelled else "finalizing",
                    "t_s": float(final_snap["t_s"]),
                    "t_end_s": t_end_s,
                    "pct": round(min(100.0, (final_snap["t_s"] / t_end_s) * 100.0), 2),
                    "elapsed_s": elapsed_s,
                    "eta_s": 0.0,
                    "f_sys_hz": float(final_snap["f_sys_hz"]),
                    "v_min_pu": float(final_snap["v_min_pu"]),
                    "log_lines": [final_line],
                }
            )
        sess.finalize()
        summary = {
            "converged": sess.converged and not cancelled,
            "halted": sess.halted,
            "cancelled": cancelled,
            "t_s": float(final_snap["t_s"]),
        }

    runs_root = REPO_ROOT / "runs"
    try:
        run_id = out_dir.relative_to(runs_root).as_posix()
    except ValueError:
        run_id = out_dir.name
    store.invalidate(run_id)
    meta = store.get(run_id).metadata() if out_dir.parent == runs_root else {"run_id": run_id}
    return {
        "run_id": run_id,
        "elapsed_s": elapsed_s,
        "cancelled": cancelled,
        "summary": summary,
        "metadata": meta,
    }


def run_ratio_sweep_sync(
    ratio_request: Dict[str, Any],
    emit_progress: Callable[[Dict[str, Any]], None],
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Run GFM:GFL ratio analysis supporting custom SG Trip + EventBuilder events + live logs."""
    raw_txt = json.dumps(ratio_request)
    _assert_safe_text(raw_txt)

    case_id = str(ratio_request.get("case_id", "ne39_5sg5ibr"))
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")

    out_dir = _make_exclusive_run_dir(f"ratio_{case_id}")
    shares = [float(x) for x in ratio_request.get("shares_pct", [0.0, 10.0, 20.0, 50.0, 100.0])]
    kz_grid = [float(x) for x in ratio_request.get("k_z_grid", [1.0])]
    find_crit = bool(ratio_request.get("find_critical_scr", False))
    user_events = list(ratio_request.get("events") or [])
    if not user_events:
        user_events = [
            {
                "t_s": float(ratio_request.get("event_t_s", 1.0)),
                "kind": "sg_trip",
                "device_index": int(ratio_request.get("trip_sg_index", 0)),
            }
        ]
    earliest_t = min(float(ev.get("t_s", 1.0)) for ev in user_events)

    cpu_total = max(1, os.cpu_count() or 4)
    fast_mode = bool(ratio_request.get("fast_mode", True))
    n_workers = min(max(1, len(shares)), max(1, cpu_total // 2 if find_crit else cpu_total))
    omp_per_worker = max(1, cpu_total // n_workers)

    study_payload: Dict[str, Any] = {
        "schema_version": 1,
        "study_id": f"{case_id}_gui_ratio",
        "case_dir": f"cases/{case_id}",
        "pf": {
            "method": str(ratio_request.get("pf_method", "newton_raphson")),
            "tol": 1e-12,
            "exact_jacobian": True,
        },
        "solver": {
            "integrator": str(ratio_request.get("integrator", "trapezoidal")),
            "dt_s": float(ratio_request.get("dt_s", 0.0005)),
            "save_every_k_steps": 20,
            "jacobian_coloring": fast_mode,
            "jacobian_reuse": False,
            "warm_start": False,
            "omp_threads": int(ratio_request.get("omp_threads", omp_per_worker)),
        },
        "method": {"name": "fixed", "gfm_family": "independent"},
        "ratio_study": {
            "mode": str(ratio_request.get("mode", "continuous_uniform")),
            "shares_pct": shares,
            "k_z_grid": kz_grid,
            "event_t_s": float(ratio_request.get("event_t_s", earliest_t)),
            "first_swing_s": float(ratio_request.get("first_swing_s", 3.0)),
            "observe_s": float(ratio_request.get("observe_s", 20.0)),
            "dt_s": float(ratio_request.get("dt_s", 0.0005)),
            "zeta_target_pct": float(ratio_request.get("zeta_target_pct", 5.0)),
            "angle_limit_deg": float(ratio_request.get("angle_limit_deg", 180.0)),
            "service_coverage_min": float(ratio_request.get("service_coverage_min", 0.95)),
            "find_critical_scr": find_crit,
            "k_z_bracket_min": float(ratio_request.get("k_z_bracket_min", 0.5)),
            "k_z_bracket_max": float(ratio_request.get("k_z_bracket_max", 2.2)),
            "scr_rel_tol": float(ratio_request.get("scr_rel_tol", 0.01)),
        },
        "events": user_events,
    }

    study_path = out_dir / "study_config.json"
    with study_path.open("x", encoding="utf-8") as fp:
        json.dump(study_payload, fp, indent=2)

    t0 = time.perf_counter()
    emit_progress(
        {
            "stage": f"กำลังรันแบบขนาน {n_workers} workers ({cpu_total} CPU threads)...",
            "done": 0,
            "total": len(shares),
            "elapsed_s": 0.0,
            "eta_s": None,
        }
    )

    combined_points: List[Dict[str, Any]] = []
    combined_crit: List[Dict[str, Any]] = []
    done_n = 0

    def _run_one_share(idx: int, sh: float) -> Dict[str, Any]:
        if cancel_event and cancel_event.is_set():
            return {"points": [], "critical_scr": [], "cancelled": True}
        sub_cfg = json.loads(json.dumps(study_payload))
        sub_cfg["ratio_study"]["shares_pct"] = [sh]
        sub_dir = out_dir / f"_part_{idx}"
        sub_dir.mkdir(parents=True, exist_ok=True)
        sub_study = sub_dir / "study.json"
        sub_study.write_text(json.dumps(sub_cfg), encoding="utf-8")
        return run_ratio_study(case_dir, sub_study, sub_dir)

    with ThreadPoolExecutor(max_workers=n_workers) as pool:
        future_map = {pool.submit(_run_one_share, idx, sh): (idx, sh) for idx, sh in enumerate(shares)}
        for fut in as_completed(future_map):
            if cancel_event and cancel_event.is_set():
                for pending in future_map:
                    pending.cancel()
                emit_progress(
                    {
                        "stage": "cancelled",
                        "done": done_n,
                        "total": len(shares),
                        "elapsed_s": round(time.perf_counter() - t0, 2),
                    }
                )
                break
            part_rep = fut.result()
            if part_rep.get("cancelled"):
                continue
            for pt in part_rep.get("points", []):
                combined_points.append(pt)
            for cr in part_rep.get("critical_scr", []):
                combined_crit.append(cr)
            combined_points.sort(key=lambda x: (float(x.get("rho_gfm_pct", 0.0)), float(x.get("k_z", 1.0))))
            combined_crit.sort(key=lambda x: float(x.get("rho_gfm_pct", 0.0)))

            done_n += 1
            elapsed_s = time.perf_counter() - t0
            eta_s = (elapsed_s / done_n) * (len(shares) - done_n) if done_n > 0 else None
            emit_progress(
                {
                    "stage": f"เสร็จแล้ว {done_n}/{len(shares)} จุด ({n_workers} workers · {cpu_total} CPU threads)",
                    "done": done_n,
                    "total": len(shares),
                    "elapsed_s": round(elapsed_s, 2),
                    "eta_s": round(eta_s, 1) if eta_s is not None else None,
                    "points": list(combined_points),
                    "critical_scr": list(combined_crit),
                }
            )

    report = {"points": combined_points, "critical_scr": combined_crit}
    (out_dir / "gfm_gfl_ratio_results.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

    try:
        run_id = out_dir.relative_to(REPO_ROOT / "runs").as_posix()
    except ValueError:
        run_id = out_dir.name
    return {"run_id": run_id, "report": report}


def save_study_copy_sync(filename_stem: str, study_config: Dict[str, Any]) -> Dict[str, Any]:
    """Save a modified study JSON using exclusive creation (never overwrites existing files)."""
    raw_txt = json.dumps(study_config)
    _assert_safe_text(raw_txt)
    _assert_safe_text(filename_stem)
    if not _SAFE_ID_RE.match(filename_stem):
        raise ValueError("Invalid study filename. Use letters, digits, underscores, and hyphens only.")

    studies_dir = REPO_ROOT / "studies"
    studies_dir.mkdir(parents=True, exist_ok=True)
    target = studies_dir / f"{filename_stem}.json"
    if target.exists():
        raise FileExistsError(f"Study {target.name} already exists. Choose a new versioned filename.")

    payload = dict(study_config)
    payload["study_id"] = filename_stem
    with target.open("x", encoding="utf-8") as fp:
        json.dump(payload, fp, indent=2)
    return {"filename": target.name, "study_id": filename_stem}


class LiveSessionWorker:
    """Thread-isolated interactive HybridSession streamer supporting Play/Pause/Step & Step-API actions."""

    def __init__(
        self,
        *,
        case_id: str,
        study_config: Dict[str, Any],
        loop: asyncio.AbstractEventLoop,
        emit: Callable[[Dict[str, Any]], None],
        store: TrajectoryStore,
    ) -> None:
        self.case_id = case_id
        self.study_config = study_config
        self.loop = loop
        self.emit = emit
        self.store = store
        self.cmd_q: "queue.Queue[tuple[str, Any]]" = queue.Queue()
        self._stop_evt = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self.run_id: str = ""
        self.out_dir: Optional[Path] = None

    def start(self) -> None:
        self._thread = threading.Thread(target=self._run, name=f"LiveSession-{self.case_id}", daemon=True)
        self._thread.start()

    def send_cmd(self, cmd: str, arg: Any = None) -> None:
        self.cmd_q.put((cmd, arg))

    def stop(self) -> None:
        self._stop_evt.set()
        self.cmd_q.put(("stop", None))
        if self._thread and self._thread.is_alive():
            self._thread.join(timeout=3.0)

    def _emit_async(self, payload: Dict[str, Any]) -> None:
        self.loop.call_soon_threadsafe(self.emit, payload)

    def _snapshot_payload(self, sess: HybridSession, status: str) -> Dict[str, Any]:
        snap = sess.snapshot()
        return {
            "type": "live_snapshot",
            "status": status,
            "run_id": self.run_id,
            "halted": sess.halted,
            "converged": sess.converged,
            "snapshot": snap,
        }

    def _run(self) -> None:
        case_dir = REPO_ROOT / "cases" / self.case_id
        out_dir = _make_exclusive_run_dir(f"live_{self.case_id}")
        self.out_dir = out_dir
        runs_root = REPO_ROOT / "runs"
        try:
            self.run_id = out_dir.relative_to(runs_root).as_posix()
        except ValueError:
            self.run_id = out_dir.name

        cfg = json.loads(json.dumps(self.study_config))
        cfg["schema_version"] = 1
        cfg["case_dir"] = f"cases/{self.case_id}"
        cfg.setdefault("solver", {})
        cfg["solver"].setdefault("dt_s", 0.001)
        cfg["solver"].setdefault("t_end_s", 20.0)
        study_path = out_dir / "study_config.json"
        study_path.write_text(json.dumps(cfg, indent=2), encoding="utf-8")

        playing = False
        t_end_s = float(cfg["solver"].get("t_end_s", 20.0))
        dt_s = float(cfg["solver"].get("dt_s", 0.001))
        chunk_steps = max(1, int(round(0.04 / max(dt_s, 1e-5))))

        try:
            with HybridSession(case_dir, study_path, out_dir) as sess:
                self._emit_async(self._snapshot_payload(sess, "ready"))
                while not self._stop_evt.is_set():
                    try:
                        timeout = 0.01 if playing else 0.1
                        cmd, arg = self.cmd_q.get(timeout=timeout)
                        if cmd == "stop":
                            break
                        elif cmd == "play":
                            playing = True
                            self._emit_async(self._snapshot_payload(sess, "playing"))
                        elif cmd == "pause":
                            playing = False
                            self._emit_async(self._snapshot_payload(sess, "paused"))
                        elif cmd == "step":
                            playing = False
                            n = max(1, int(arg or 10))
                            for _ in range(n):
                                if sess.halted or sess.time >= t_end_s - 1e-12:
                                    break
                                sess.step()
                            st_lbl = "halted" if sess.halted else ("finished" if sess.time >= t_end_s - 1e-12 else "paused")
                            self._emit_async(self._snapshot_payload(sess, st_lbl))
                        elif cmd == "apply_event":
                            rc = sess.apply_event(dict(arg or {}))
                            self._emit_async(
                                {
                                    "type": "live_event_ack",
                                    "rc": rc,
                                    "event": arg,
                                    "snapshot": sess.snapshot(),
                                }
                            )
                        elif cmd == "switch_ibr":
                            rc = sess.switch_ibr(
                                int(arg["ibr_index"]),
                                int(arg["target_mode"]),
                                evidence=str(arg.get("evidence", "gui_live_override")),
                            )
                            self._emit_async(
                                {
                                    "type": "live_switch_ack",
                                    "rc": rc,
                                    "ibr_index": int(arg["ibr_index"]),
                                    "target_mode": int(arg["target_mode"]),
                                    "snapshot": sess.snapshot(),
                                }
                            )
                        elif cmd == "close_sg":
                            rc = sess.close_sg(int(arg["sg_index"]), reason="gui_live_reclose")
                            self._emit_async({"type": "live_event_ack", "rc": rc, "snapshot": sess.snapshot()})
                        elif cmd == "evaluate_sssa":
                            snap = sess.snapshot()
                            gfm_indices = [
                                int(r["index"])
                                for r in snap.get("ibrs", [])
                                if int(r.get("mode", 0)) == 1 and int(r.get("online", 1)) == 1
                            ]
                            sssa = sess.evaluate_sssa(gfm_indices, solve_equil=True, continuation=True, zeta_min_target=0.05)
                            self._emit_async(
                                {
                                    "type": "live_sssa_result",
                                    "t_s": snap["t_s"],
                                    "gfm_indices": gfm_indices,
                                    "sssa": sssa,
                                }
                            )
                    except queue.Empty:
                        pass

                    if playing:
                        if sess.halted or sess.time >= t_end_s - 1e-12:
                            playing = False
                            st_lbl = "halted" if sess.halted else "finished"
                            self._emit_async(self._snapshot_payload(sess, st_lbl))
                            continue
                        for _ in range(chunk_steps):
                            if sess.halted or sess.time >= t_end_s - 1e-12:
                                break
                            sess.step()
                        st_lbl = "halted" if sess.halted else ("finished" if sess.time >= t_end_s - 1e-12 else "playing")
                        self._emit_async(self._snapshot_payload(sess, st_lbl))
                        if st_lbl in ("halted", "finished"):
                            playing = False
        except Exception as exc:
            self._emit_async({"type": "live_error", "message": str(exc)})
        finally:
            self.store.invalidate(self.run_id)
            self._emit_async({"type": "live_closed", "run_id": self.run_id})
