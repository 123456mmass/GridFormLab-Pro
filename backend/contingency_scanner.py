"""Parallel N-1 Contingency (SG Trips, Non-Islanding Line Outages) and Binary-Search CCT Scanner."""

from __future__ import annotations

from collections import deque
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import math
import os
import tempfile
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

from backend import REPO_ROOT
from backend.case_parser import parse_devices_json, parse_network_json
from gfl_hybrid.session import HybridSession


def _is_connected_without_branch(
    bus_ids: List[int], branches: List[Dict[str, Any]], skip_idx: int
) -> bool:
    """Return True iff the network graph remains a single connected component after removing branch skip_idx."""
    if not bus_ids:
        return True
    adj: Dict[int, List[int]] = {int(b): [] for b in bus_ids}
    for i, br in enumerate(branches):
        if i == skip_idx or int(br.get("status", 1)) == 0:
            continue
        u = int(br["from"])
        v = int(br["to"])
        if u in adj and v in adj:
            adj[u].append(v)
            adj[v].append(u)
    start = int(bus_ids[0])
    seen = {start}
    q = deque([start])
    while q:
        cur = q.popleft()
        for nb in adj.get(cur, ()):
            if nb not in seen:
                seen.add(nb)
                q.append(nb)
    return len(seen) == len(bus_ids)


def _default_adaptive_method() -> Dict[str, Any]:
    return {
        "name": "adaptive_restoration",
        "gfm_family": "coordinated",
        "selector_mode": "automatic",
        "transfer_tol": 1e-10,
        "jf_mode": "band",
        "jf_band_hz": 0.5,
        "sev_df_hz": 0.5,
        "sev_hyst": 0.30,
        "full_handback": True,
        "qstop": {"mode": "band", "df_hz": 0.5, "rocof_hz_s": 1.0, "vmin_pu": 0.90, "t_meas_s": 0.5},
        "scr_screening": {"enabled": False, "scr_star": 3.0},
        "sssa_gate": {"enabled": False},
        "release": {
            "enabled": True,
            "gamma_on": 0.30,
            "gamma_off": 0.20,
            "dwell_on_s": 0.08,
            "dwell_off_s": 0.80,
            "release_band_hz": 0.10,
        },
        "freq_restore": {
            "gfm_enabled": False,
            "sg_enabled": True,
            "sg_ki": 0.02,
            "sg_deadband_hz": 0.02,
            "sg_max_trim_pu": 0.30,
            "sg_rate_pu_s": 0.20,
        },
    }


def _eval_single_dae(
    case_dir: Path,
    events: List[Dict[str, Any]],
    *,
    method_cfg: Dict[str, Any],
    t_end_s: float,
    dt_s: float,
    omp_threads: int,
    f_base_hz: float,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Run one real-DAE trajectory in an isolated temp folder and extract survival + nadir KPIs."""
    with tempfile.TemporaryDirectory(prefix="gfl_cont_") as tmp:
        study_p = Path(tmp) / "study.json"
        cfg = {
            "schema_version": 1,
            "study_id": "contingency_eval",
            "case_dir": str(case_dir),
            "pf": {"method": "newton_raphson", "tol": 1e-12, "exact_jacobian": True},
            "solver": {
                "integrator": "trapezoidal",
                "dt_s": dt_s,
                "t_end_s": t_end_s,
                "jacobian_coloring": True,
                "jacobian_reuse": False,
                "warm_start": False,
                "stop_on_failure": True,
                "save_every_k_steps": 50,
                "omp_threads": max(1, int(omp_threads)),
            },
            "method": method_cfg,
            "events": events,
        }
        study_p.write_text(json.dumps(cfg), encoding="utf-8")

        v_min_all = 9.9
        v_min_post = 9.9
        max_df = 0.0
        max_gfm = 0
        t_reached = 0.0
        converged = False
        halted = False

        # Determine fault-clear time so we distinguish during-fault dip vs post-clearing voltage recovery
        t_clear = max((float(e.get("t_s", 0.0)) for e in events), default=0.0)
        sample_stride = max(1, int(round(0.05 / max(1e-5, dt_s))))

        try:
            with HybridSession(case_dir, study_p, "") as sess:
                step_i = 0
                while not sess.halted and sess.time < t_end_s - 1e-12:
                    if cancel_event and cancel_event.is_set():
                        return {
                            "converged": False,
                            "halted": True,
                            "status": "CANCELLED",
                            "t_reached_s": round(sess.time, 4),
                            "v_min_pu": None,
                            "max_df_hz": None,
                            "max_gfm": 0,
                        }
                    rem = t_end_s - sess.time
                    sess.step(rem if rem < dt_s - 1e-12 else 0.0)
                    step_i += 1
                    if step_i % sample_stride == 0 or sess.halted or sess.time >= t_end_s - 1e-12:
                        snap = sess.snapshot()
                        t_now = float(snap.get("t_s", sess.time))
                        v_m = float(snap.get("v_min_pu", 1.0))
                        f_s = float(snap.get("f_sys_hz", f_base_hz))
                        df = abs(f_s - f_base_hz)
                        if math.isfinite(v_m):
                            v_min_all = min(v_min_all, v_m)
                            if t_now >= t_clear + 0.25:
                                v_min_post = min(v_min_post, v_m)
                        if math.isfinite(df):
                            max_df = max(max_df, df)
                        n_g = sum(1 for r in snap.get("ibrs", []) if int(r.get("mode", 0)) == 1)
                        max_gfm = max(max_gfm, n_g)

                t_reached = float(sess.time)
                halted = bool(sess.halted)
                converged = bool(sess.converged and not halted and t_reached >= t_end_s - 2.0 * dt_s)
        except Exception:
            converged = False
            halted = True

        if v_min_all > 5.0:
            v_min_all = 0.0
        if v_min_post > 5.0:
            v_min_post = v_min_all

        survived = bool(converged and not halted and max_df < 3.0 and v_min_post >= 0.70)
        if not survived:
            status = "FAIL"
        elif v_min_post < 0.90 or max_df > 0.50:
            status = "MARGINAL"
        else:
            status = "PASS"

        return {
            "converged": converged,
            "halted": halted,
            "survived": survived,
            "status": status,
            "t_reached_s": round(t_reached, 4),
            "v_min_pu": round(v_min_all, 4),
            "v_min_post_pu": round(v_min_post, 4),
            "max_df_hz": round(max_df, 4),
            "max_gfm": max_gfm,
        }


def _find_bus_cct(
    case_dir: Path,
    bus_ext: int,
    *,
    method_cfg: Dict[str, Any],
    t_fault_s: float,
    t_end_s: float,
    dt_s: float,
    cct_min_s: float,
    cct_max_s: float,
    cct_iters: int,
    fault_r_pu: float,
    fault_x_pu: float,
    omp_threads: int,
    f_base_hz: float,
    cancel_event: Optional[threading.Event] = None,
) -> Tuple[float, Dict[str, Any]]:
    """Binary-search Critical Clearing Time (CCT) for a 3-phase fault at bus_ext."""

    def _run_dur(dur_s: float) -> Dict[str, Any]:
        evs = [
            {"t_s": t_fault_s, "kind": "bus_fault", "bus_ext": bus_ext, "r_pu": fault_r_pu, "x_pu": fault_x_pu},
            {"t_s": t_fault_s + dur_s, "kind": "fault_clear"},
        ]
        return _eval_single_dae(
            case_dir,
            evs,
            method_cfg=method_cfg,
            t_end_s=max(t_end_s, t_fault_s + dur_s + 2.0),
            dt_s=dt_s,
            omp_threads=omp_threads,
            f_base_hz=f_base_hz,
            cancel_event=cancel_event,
        )

    # Fast upper-bound check: if system survives cct_max_s, no bisection needed!
    hi_res = _run_dur(cct_max_s)
    if cancel_event and cancel_event.is_set():
        return 0.0, hi_res
    if hi_res["survived"]:
        return round(cct_max_s, 4), hi_res

    lo_res = _run_dur(cct_min_s)
    if cancel_event and cancel_event.is_set():
        return 0.0, lo_res
    if not lo_res["survived"]:
        return round(cct_min_s * 0.5, 4), lo_res

    lo = cct_min_s
    hi = cct_max_s
    best_res = lo_res
    for _ in range(max(1, cct_iters)):
        if cancel_event and cancel_event.is_set():
            break
        mid = 0.5 * (lo + hi)
        res = _run_dur(mid)
        if res["survived"]:
            lo = mid
            best_res = res
        else:
            hi = mid

    return round(lo, 4), best_res


def run_contingency_scan_sync(
    req: Dict[str, Any],
    emit_progress: Optional[Callable[[Dict[str, Any]], None]] = None,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Run parallel multi-core N-1 (SG Trip + Line Outage) & Per-Bus CCT screening."""
    case_id = str(req.get("case_id", "ne39_5sg5ibr"))
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")

    net = parse_network_json(case_dir / "network.json")
    devs = parse_devices_json(case_dir / "devices.json")
    f_base_hz = float(net.get("f_base_hz", 60.0))

    scan_sg = bool(req.get("scan_sg_trips", True))
    scan_lines = bool(req.get("scan_line_outages", True))
    scan_cct = bool(req.get("scan_bus_cct", True))
    compare_fixed = bool(req.get("compare_fixed", True))
    t_fault_s = max(0.05, float(req.get("t_fault_s", 0.5)))
    t_end_s = max(t_fault_s + 1.5, float(req.get("t_end_s", 5.0)))
    dt_s = max(0.0002, min(0.005, float(req.get("dt_s", 0.001))))
    cct_min_s = max(0.01, float(req.get("cct_min_s", 0.02)))
    cct_max_s = max(cct_min_s + 0.02, float(req.get("cct_max_s", 0.36)))
    cct_iters = max(2, min(8, int(req.get("cct_iters", 4))))
    fault_r_pu = float(req.get("fault_r_pu", 0.002))
    fault_x_pu = float(req.get("fault_x_pu", 0.010))
    max_lines = int(req.get("max_lines", 18))
    max_buses = int(req.get("max_buses", 14))

    adaptive_cfg = _default_adaptive_method()
    if isinstance(req.get("method_override"), dict):
        adaptive_cfg.update(req["method_override"])
    fixed_cfg = {"name": "fixed", "gfm_family": "coordinated"}

    tasks: List[Dict[str, Any]] = []
    n_skipped_islanding = 0

    # 1) All online SG trips
    if scan_sg:
        for sg in devs["sgs"]:
            if int(sg.get("online", 1)) == 0:
                continue
            tasks.append(
                {
                    "id": f"sg_{sg['index']}",
                    "kind": "sg_trip",
                    "label": f"Trip {sg['id']} (Bus {sg['bus']})",
                    "bus_ext": int(sg["bus"]),
                    "device_index": int(sg["index"]),
                    "events": [{"t_s": t_fault_s, "kind": "sg_trip", "device_index": int(sg["index"])}],
                }
            )

    # 2) Non-islanding N-1 transmission line outages
    bus_ids = [int(b["id"]) for b in net["buses"]]
    if scan_lines:
        candidate_lines: List[Dict[str, Any]] = []
        for idx, br in enumerate(net["branches"]):
            if int(br.get("status", 1)) == 0:
                continue
            if not _is_connected_without_branch(bus_ids, net["branches"], idx):
                n_skipped_islanding += 1
                continue
            candidate_lines.append({"idx": idx, "from": int(br["from"]), "to": int(br["to"])})
        if max_lines > 0 and len(candidate_lines) > max_lines:
            stride = len(candidate_lines) / float(max_lines)
            candidate_lines = [candidate_lines[int(i * stride)] for i in range(max_lines)]
        for cl in candidate_lines:
            tasks.append(
                {
                    "id": f"line_{cl['idx']}",
                    "kind": "line_outage",
                    "label": f"Line {cl['from']}-{cl['to']} (#{cl['idx']})",
                    "branch_index": cl["idx"],
                    "from_ext": cl["from"],
                    "to_ext": cl["to"],
                    "events": [{"t_s": t_fault_s, "kind": "branch_open", "branch_index": cl["idx"]}],
                }
            )

    # 3) Per-bus 3-phase fault CCT screening (prioritize SG/IBR/hub buses if capped)
    if scan_cct:
        important_buses = set(int(s["bus"]) for s in devs["sgs"]) | set(int(r["bus"]) for r in devs["ibrs"])
        deg: Dict[int, int] = {bid: 0 for bid in bus_ids}
        for br in net["branches"]:
            u, v = int(br["from"]), int(br["to"])
            if u in deg:
                deg[u] += 1
            if v in deg:
                deg[v] += 1
        ordered_buses = sorted(bus_ids, key=lambda b: (0 if b in important_buses else 1, -deg.get(b, 0), b))
        if max_buses > 0 and len(ordered_buses) > max_buses:
            ordered_buses = ordered_buses[:max_buses]
        for bid in sorted(ordered_buses):
            tasks.append(
                {
                    "id": f"cct_bus_{bid}",
                    "kind": "bus_cct",
                    "label": f"3Φ Fault Bus {bid}",
                    "bus_ext": bid,
                    "events": [
                        {"t_s": t_fault_s, "kind": "bus_fault", "bus_ext": bid, "r_pu": fault_r_pu, "x_pu": fault_x_pu},
                        {"t_s": round(t_fault_s + 0.12, 4), "kind": "fault_clear"},
                    ],
                }
            )

    total = max(1, len(tasks))
    cpu_total = max(1, os.cpu_count() or 4)
    n_workers = min(total, cpu_total)
    omp_per_worker = max(1, cpu_total // max(1, n_workers))
    t0 = time.perf_counter()

    def _run_task(task: Dict[str, Any]) -> Dict[str, Any]:
        if cancel_event and cancel_event.is_set():
            return {**task, "adaptive_status": "CANCELLED", "fixed_status": "CANCELLED", "risk_score": 0.0}

        kind = task["kind"]
        if kind == "bus_cct":
            cct_ad, res_ad = _find_bus_cct(
                case_dir,
                int(task["bus_ext"]),
                method_cfg=adaptive_cfg,
                t_fault_s=t_fault_s,
                t_end_s=t_end_s,
                dt_s=dt_s,
                cct_min_s=cct_min_s,
                cct_max_s=cct_max_s,
                cct_iters=cct_iters,
                fault_r_pu=fault_r_pu,
                fault_x_pu=fault_x_pu,
                omp_threads=omp_per_worker,
                f_base_hz=f_base_hz,
                cancel_event=cancel_event,
            )
            cct_fx: Optional[float] = None
            res_fx: Optional[Dict[str, Any]] = None
            if compare_fixed and not (cancel_event and cancel_event.is_set()):
                cct_fx, res_fx = _find_bus_cct(
                    case_dir,
                    int(task["bus_ext"]),
                    method_cfg=fixed_cfg,
                    t_fault_s=t_fault_s,
                    t_end_s=t_end_s,
                    dt_s=dt_s,
                    cct_min_s=cct_min_s,
                    cct_max_s=cct_max_s,
                    cct_iters=cct_iters,
                    fault_r_pu=fault_r_pu,
                    fault_x_pu=fault_x_pu,
                    omp_threads=omp_per_worker,
                    f_base_hz=f_base_hz,
                    cancel_event=cancel_event,
                )
            # Risk score: shorter CCT -> higher vulnerability (1.0 when CCT <= 0.05s, 0.1 when CCT >= cct_max_s)
            risk_ad = max(0.05, min(1.0, 1.0 - (cct_ad - cct_min_s) / max(1e-6, cct_max_s - cct_min_s)))
            ad_status = "PASS" if cct_ad >= 0.12 else ("MARGINAL" if cct_ad >= 0.06 else "FAIL")
            fx_status = (
                ("PASS" if cct_fx >= 0.12 else ("MARGINAL" if cct_fx >= 0.06 else "FAIL"))
                if cct_fx is not None
                else "--"
            )
            sim_events = [
                {
                    "t_s": t_fault_s,
                    "kind": "bus_fault",
                    "bus_ext": int(task["bus_ext"]),
                    "r_pu": fault_r_pu,
                    "x_pu": fault_x_pu,
                },
                {"t_s": round(t_fault_s + max(cct_min_s, cct_ad), 4), "kind": "fault_clear"},
            ]
            return {
                "id": task["id"],
                "kind": kind,
                "label": task["label"],
                "bus_ext": task["bus_ext"],
                "adaptive_status": ad_status,
                "fixed_status": fx_status,
                "adaptive_survived": bool(cct_ad >= 0.06),
                "fixed_survived": bool(cct_fx >= 0.06) if cct_fx is not None else None,
                "adaptive_v_min_pu": res_ad.get("v_min_pu"),
                "fixed_v_min_pu": res_fx.get("v_min_pu") if res_fx else None,
                "adaptive_max_df_hz": res_ad.get("max_df_hz"),
                "fixed_max_df_hz": res_fx.get("max_df_hz") if res_fx else None,
                "adaptive_max_gfm": res_ad.get("max_gfm", 0),
                "cct_adaptive_s": cct_ad,
                "cct_fixed_s": cct_fx,
                "risk_score": round(risk_ad, 3),
                "sim_events": sim_events,
            }

        # SG trip or Line outage
        res_ad = _eval_single_dae(
            case_dir,
            task["events"],
            method_cfg=adaptive_cfg,
            t_end_s=t_end_s,
            dt_s=dt_s,
            omp_threads=omp_per_worker,
            f_base_hz=f_base_hz,
            cancel_event=cancel_event,
        )
        res_fx = None
        if compare_fixed and not (cancel_event and cancel_event.is_set()):
            res_fx = _eval_single_dae(
                case_dir,
                task["events"],
                method_cfg=fixed_cfg,
                t_end_s=t_end_s,
                dt_s=dt_s,
                omp_threads=omp_per_worker,
                f_base_hz=f_base_hz,
                cancel_event=cancel_event,
            )

        if not res_ad["survived"]:
            risk = 1.0
        else:
            v_pen = max(0.0, (0.98 - float(res_ad.get("v_min_post_pu", 1.0))) / 0.20)
            f_pen = min(1.0, float(res_ad.get("max_df_hz", 0.0)) / 1.0)
            risk = max(0.05, min(0.95, 0.55 * v_pen + 0.45 * f_pen))

        return {
            "id": task["id"],
            "kind": kind,
            "label": task["label"],
            "bus_ext": task.get("bus_ext"),
            "branch_index": task.get("branch_index"),
            "from_ext": task.get("from_ext"),
            "to_ext": task.get("to_ext"),
            "device_index": task.get("device_index"),
            "adaptive_status": res_ad["status"],
            "fixed_status": res_fx["status"] if res_fx else "--",
            "adaptive_survived": bool(res_ad["survived"]),
            "fixed_survived": bool(res_fx["survived"]) if res_fx else None,
            "adaptive_v_min_pu": res_ad.get("v_min_pu"),
            "fixed_v_min_pu": res_fx.get("v_min_pu") if res_fx else None,
            "adaptive_max_df_hz": res_ad.get("max_df_hz"),
            "fixed_max_df_hz": res_fx.get("max_df_hz") if res_fx else None,
            "adaptive_max_gfm": res_ad.get("max_gfm", 0),
            "cct_adaptive_s": None,
            "cct_fixed_s": None,
            "risk_score": round(risk, 3),
            "sim_events": task["events"],
        }

    items: List[Optional[Dict[str, Any]]] = [None] * len(tasks)
    done = 0

    def _build_report(cur_items: List[Dict[str, Any]]) -> Dict[str, Any]:
        bus_risk: Dict[str, float] = {}
        branch_risk: Dict[str, float] = {}
        for it in cur_items:
            r = float(it.get("risk_score", 0.0))
            if it.get("bus_ext") is not None:
                k = str(int(it["bus_ext"]))
                bus_risk[k] = round(max(bus_risk.get(k, 0.0), r), 3)
            if it.get("branch_index") is not None:
                bk = str(int(it["branch_index"]))
                branch_risk[bk] = round(max(branch_risk.get(bk, 0.0), r), 3)
                for end_b in (it.get("from_ext"), it.get("to_ext")):
                    if end_b is not None:
                        ek = str(int(end_b))
                        bus_risk[ek] = round(max(bus_risk.get(ek, 0.0), r * 0.7), 3)

        ad_pass = sum(1 for it in cur_items if it.get("adaptive_survived"))
        fx_items = [it for it in cur_items if it.get("fixed_survived") is not None]
        fx_pass = sum(1 for it in fx_items if it.get("fixed_survived"))
        cct_ad_vals = [float(it["cct_adaptive_s"]) for it in cur_items if it.get("cct_adaptive_s") is not None]
        cct_fx_vals = [float(it["cct_fixed_s"]) for it in cur_items if it.get("cct_fixed_s") is not None]
        sorted_items = sorted(cur_items, key=lambda x: (-float(x.get("risk_score", 0.0)), x["label"]))

        return {
            "case_id": case_id,
            "compare_fixed": compare_fixed,
            "elapsed_s": round(time.perf_counter() - t0, 2),
            "n_workers": n_workers,
            "summary": {
                "total_contingencies": len(cur_items),
                "adaptive_pass": ad_pass,
                "adaptive_fail": len(cur_items) - ad_pass,
                "adaptive_survival_pct": round(100.0 * ad_pass / max(1, len(cur_items)), 1),
                "fixed_pass": fx_pass if fx_items else None,
                "fixed_fail": (len(fx_items) - fx_pass) if fx_items else None,
                "fixed_survival_pct": round(100.0 * fx_pass / max(1, len(fx_items)), 1) if fx_items else None,
                "avg_cct_adaptive_s": round(sum(cct_ad_vals) / len(cct_ad_vals), 4) if cct_ad_vals else None,
                "avg_cct_fixed_s": round(sum(cct_fx_vals) / len(cct_fx_vals), 4) if cct_fx_vals else None,
                "worst_case": sorted_items[0] if sorted_items else None,
                "n_skipped_islanding": n_skipped_islanding,
            },
            "items": sorted_items,
            "bus_risk_map": bus_risk,
            "branch_risk_map": branch_risk,
        }

    with ThreadPoolExecutor(max_workers=n_workers) as pool:
        futs = {pool.submit(_run_task, t): i for i, t in enumerate(tasks)}
        for fut in as_completed(futs):
            idx = futs[fut]
            items[idx] = fut.result()
            done += 1
            if emit_progress:
                cur_list = [x for x in items if x is not None]
                elapsed = time.perf_counter() - t0
                eta = (elapsed / done) * (total - done) if done > 0 else None
                emit_progress(
                    {
                        "done": done,
                        "total": total,
                        "stage": f"สแกน Contingency {done}/{total} ({n_workers} threads)",
                        "elapsed_s": round(elapsed, 2),
                        "eta_s": round(eta, 1) if eta is not None else None,
                        "report": _build_report(cur_list),
                    }
                )

    final_items = [x for x in items if x is not None]
    return _build_report(final_items)
