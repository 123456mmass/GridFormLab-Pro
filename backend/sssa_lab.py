"""Small-Signal Eigenvalue, Participation Factor, Mode Shape, and Parallel Root-Locus Lab (Pure NumPy)."""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import math
import os
import tempfile
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

import numpy as np

from backend import REPO_ROOT
from backend.case_parser import parse_devices_json, parse_network_json
from gfl_hybrid.session import HybridSession


def _build_scaled_case_dir(
    case_id: str,
    tmp_dir: Path,
    *,
    k_z: float = 1.0,
    gfm_indices: Optional[List[int]] = None,
) -> Path:
    """Create a temporary case directory with optional branch impedance scaling k_z and initial GFM modes."""
    src_dir = REPO_ROOT / "cases" / case_id
    net = parse_network_json(src_dir / "network.json")
    dev_raw = json.loads((src_dir / "devices.json").read_text(encoding="utf-8"))

    # Copy scaled network
    scaled_buses = [
        {
            "id": int(b["id"]),
            "type": str(b["type"]).lower(),
            "v_spec_pu": float(b["v_spec_pu"]),
            "angle_spec_deg": float(b.get("angle_deg", 0.0)),
            "p_gen_pu": float(b["p_gen_pu"]),
            "q_gen_pu": float(b["q_gen_pu"]),
            "p_load_pu": float(b["p_load_pu"]),
            "q_load_pu": float(b["q_load_pu"]),
            "g_shunt_pu": float(b["g_shunt_pu"]),
            "b_shunt_pu": float(b["b_shunt_pu"]),
        }
        for b in net["buses"]
    ]
    scaled_branches = [
        {
            "from": int(br["from"]),
            "to": int(br["to"]),
            "r_pu": float(br["r_pu"]) * k_z,
            "x_pu": float(br["x_pu"]) * k_z,
            "b_total_pu": float(br["b_total_pu"]),
            "tap_ratio": float(br.get("tap_ratio", 1.0)) or 1.0,
            "shift_deg": float(br.get("shift_deg", 0.0)),
            "status": int(br.get("status", 1)),
        }
        for br in net["branches"]
    ]
    (tmp_dir / "network.json").write_text(
        json.dumps(
            {
                "schema_version": 1,
                "case_id": net["case_id"],
                "base_mva": net["base_mva"],
                "f_base_hz": net["f_base_hz"],
                "v_base_kv": net["v_base_kv"],
                "buses": scaled_buses,
                "branches": scaled_branches,
            }
        ),
        encoding="utf-8",
    )

    if gfm_indices is not None:
        gset = set(int(i) for i in gfm_indices)
        ibr_idx = 0
        for arr_key in ("devices", "ibr"):
            if isinstance(dev_raw.get(arr_key), list):
                for item in dev_raw[arr_key]:
                    kind = str(item.get("kind", ""))
                    if arr_key == "ibr" or kind in ("ibr", "ibr_dual"):
                        item["initial_mode"] = "GFM" if ibr_idx in gset else "GFL"
                        ibr_idx += 1

    (tmp_dir / "devices.json").write_text(json.dumps(dev_raw), encoding="utf-8")
    return tmp_dir


def analyze_state_matrix_modal(
    A_ss: np.ndarray,
    state_labels: List[str],
    device_tags: List[str],
    is_angle_state: List[int],
    rotational_gauge: np.ndarray,
    *,
    zeta_target_pct: float = 5.0,
) -> Dict[str, Any]:
    """Compute exact complex eigenvalues, left/right eigenvectors, participation factors, and mode shapes."""
    nx = A_ss.shape[0]
    if nx == 0:
        return {"valid": False, "error": "Empty state matrix."}

    # Identify active (non-decoupled) rows/cols to avoid polluting eigensolver with inactive GFL/GFM shadow states
    row_max = np.max(np.abs(A_ss), axis=1)
    col_max = np.max(np.abs(A_ss), axis=0)
    diag_abs = np.maximum(1.0, np.abs(np.diag(A_ss)))
    active_mask = (row_max > 1e-10 * diag_abs) & (col_max > 1e-10 * diag_abs)
    active_idx = np.where(active_mask)[0]
    if len(active_idx) == 0:
        return {"valid": False, "error": "No active dynamic states found."}

    A_act = A_ss[np.ix_(active_idx, active_idx)]
    act_labels = [state_labels[int(i)] for i in active_idx]
    act_devs = [device_tags[int(i)] for i in active_idx]
    act_ang = [int(is_angle_state[int(i)]) for i in active_idx]
    gauge_act = rotational_gauge[active_idx] if len(rotational_gauge) == nx else np.zeros(len(active_idx))

    m = A_act.shape[0]
    eigvals, V = np.linalg.eig(A_act)

    # Left eigenvectors W = V^-1 (with pseudoinverse fallback if defective)
    try:
        W = np.linalg.inv(V)
    except np.linalg.LinAlgError:
        W = np.linalg.pinv(V)

    # Participation matrix: P[state, mode] = |V[state, mode] * W[mode, state]|
    P_raw = np.abs(V * W.T)
    col_sums = np.sum(P_raw, axis=0)
    col_sums = np.where(col_sums > 1e-15, col_sums, 1.0)
    P_norm = P_raw / col_sums[None, :]

    # Gauge-mode check
    an = float(np.max(np.abs(A_act))) if m > 0 else 1.0
    n_ang = int(np.sum(np.abs(gauge_act) > 0.0))
    ae = float(np.max(np.abs(A_act @ gauge_act))) if n_ang > 0 else 1e9
    gauge_free = (n_ang >= 2) and (an > 0.0) and (ae <= 1e-4 * an)
    amax = float(np.max(np.abs(eigvals))) if m > 0 else 1.0
    re_tol = 1e-9 * max(1.0, an)

    modes: List[Dict[str, Any]] = []
    zeta_min_pct = 100.0
    re_max = -1e9
    n_unstable = 0
    n_poorly_damped = 0

    for k in range(m):
        lam = eigvals[k]
        re = float(np.real(lam))
        im = float(np.imag(lam))
        mag = math.hypot(re, im)
        if mag <= 1e-11:
            continue
        if gauge_free and abs(im) <= 1e-10 and mag <= 1e-4 * amax:
            continue
        # For conjugate pairs, keep positive-imaginary representative (plus real modes) in detailed table,
        # while tagging conjugate flag so eigenvalue plane can render both halves cleanly
        is_conj_upper = im > 1e-7
        is_conj_lower = im < -1e-7
        zeta_pct = (-re / mag) * 100.0
        f_hz = abs(im) / (2.0 * math.pi)

        if re > re_tol:
            n_unstable += 1
        if zeta_pct < zeta_target_pct:
            n_poorly_damped += 1
        if zeta_pct < zeta_min_pct:
            zeta_min_pct = zeta_pct
        if re > re_max:
            re_max = re

        # Top state participation factors
        pf_col = P_norm[:, k]
        order = np.argsort(pf_col)[::-1]
        top_states = [
            {
                "state": act_labels[int(idx)],
                "device": act_devs[int(idx)],
                "pf": round(float(pf_col[int(idx)]), 5),
            }
            for idx in order[:10]
            if float(pf_col[int(idx)]) >= 0.005
        ]

        # Aggregated device participation factors
        dev_pf_map: Dict[str, float] = {}
        for s_i in range(m):
            dtag = act_devs[s_i] or "System"
            dev_pf_map[dtag] = dev_pf_map.get(dtag, 0.0) + float(pf_col[s_i])
        top_devices = sorted(
            [{"device": d, "pf": round(v, 5)} for d, v in dev_pf_map.items() if v >= 0.005],
            key=lambda x: x["pf"],
            reverse=True,
        )[:10]

        # Mode shape phasors across angle states (SG rotor deltas & IBR PLL/VSG angles)
        shape_raw = []
        for s_i in range(m):
            if act_ang[s_i]:
                vc = V[s_i, k]
                amp = float(abs(vc))
                ang_deg = math.degrees(math.atan2(float(np.imag(vc)), float(np.real(vc))))
                shape_raw.append({"device": act_devs[s_i], "state": act_labels[s_i], "amp": amp, "angle_deg": ang_deg})
        max_amp = max((x["amp"] for x in shape_raw), default=1.0) or 1.0
        mode_shape = [
            {
                "device": x["device"],
                "state": x["state"],
                "magnitude": round(x["amp"] / max_amp, 4),
                "angle_deg": round(x["angle_deg"], 2),
            }
            for x in sorted(shape_raw, key=lambda r: r["amp"], reverse=True)[:12]
        ]

        dominant_dev = top_devices[0]["device"] if top_devices else "—"
        dominant_state = top_states[0]["state"] if top_states else "—"

        modes.append(
            {
                "id": k,
                "sigma": round(re, 6),
                "omega": round(im, 6),
                "f_hz": round(f_hz, 5),
                "zeta_pct": round(zeta_pct, 4),
                "is_oscillatory": bool(abs(im) > 1e-4),
                "is_upper_conj": bool(is_conj_upper),
                "is_lower_conj": bool(is_conj_lower),
                "dominant_device": dominant_dev,
                "dominant_state": dominant_state,
                "top_states": top_states,
                "top_devices": top_devices,
                "mode_shape": mode_shape,
            }
        )

    # Sort modes by worst damping ratio first (most critical oscillatory/unstable modes at top)
    modes.sort(key=lambda r: (r["zeta_pct"], -r["sigma"]))
    osc_modes = [r for r in modes if r["is_oscillatory"] and not r["is_lower_conj"]]
    crit = osc_modes[0] if osc_modes else (modes[0] if modes else None)

    return {
        "valid": True,
        "nx_total": nx,
        "nx_active": m,
        "n_modes": len(modes),
        "n_unstable": n_unstable,
        "n_poorly_damped": n_poorly_damped,
        "zeta_min_pct": round(zeta_min_pct, 4),
        "re_max": round(re_max, 6),
        "passed": bool(n_unstable == 0 and zeta_min_pct >= zeta_target_pct),
        "zeta_target_pct": zeta_target_pct,
        "critical_mode": crit,
        "modes": modes,
    }


_SSSA_FAIL_MESSAGES: Dict[str, str] = {
    "rot_equil_not_converged": "ไม่พบจุดสมดุลหลังเหตุการณ์ (Rotational Equilibrium Not Converged) — ระบบอาจเข้าใกล้จุดแรงดันยุบ (Voltage Collapse) หรือกำลังผลิตไม่พอในเงื่อนไข k_z / SG Trip นี้",
    "rot_jacobian_singular": "เมทริกซ์ Jacobian เอกฐาน (Singular) — โครงข่ายอาจแยกเกาะ (Islanding) หรือไม่มีแหล่งสร้างแรงดัน/ความถี่อ้างอิงเหลืออยู่",
    "no_active_rotational_anchor": "ไม่มีแหล่งอ้างอิงมุมเฟส (SG หรือ GFM IBR) เหลืออยู่ในระบบ — ลองเปิด IBR อย่างน้อย 1 เครื่องเป็นโหมด GFM",
    "lm_solve_failed": "ไม่สามารถลู่เข้าจุดสมดุลหลังเหตุการณ์ได้ภายใต้เงื่อนไขนี้ — ลองลด k_z หรือเพิ่มจำนวน IBR โหมด GFM",
    "pf_failed": "คำนวณ Power Flow เริ่มต้นไม่ลู่เข้าที่ค่า k_z นี้ (แรงดันเกินขีดจำกัดเสถียรภาพสถิต)",
}


def _friendly_sssa_error(raw_reason: str) -> str:
    key = str(raw_reason or "").strip()
    if key in _SSSA_FAIL_MESSAGES:
        return f"{_SSSA_FAIL_MESSAGES[key]} [{key}]"
    return key or "State matrix linearization failed."


def run_sssa_modal_sync(
    case_id: str,
    *,
    gfm_indices: Optional[List[int]] = None,
    k_z: float = 1.0,
    trip_sg_index: Optional[int] = None,
    solve_equil: bool = True,
    zeta_target_pct: float = 5.0,
) -> Dict[str, Any]:
    """Run full SSSA modal + participation analysis on a case with optional k_z scaling and SG trip."""
    src_dir = REPO_ROOT / "cases" / case_id
    if not (src_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")

    devs_meta = parse_devices_json(src_dir / "devices.json")
    f_base_hz = float(devs_meta.get("f_base_hz", 60.0))
    n_ibr = len(devs_meta["ibrs"])
    if gfm_indices is None:
        gfm_list = [i for i, r in enumerate(devs_meta["ibrs"]) if str(r.get("initial_mode", "GFL")).upper() == "GFM"]
    else:
        gfm_list = [int(i) for i in gfm_indices if 0 <= int(i) < n_ibr]

    with tempfile.TemporaryDirectory(prefix="gfl_sssa_") as tmp:
        tmp_p = Path(tmp)
        case_dir = _build_scaled_case_dir(case_id, tmp_p, k_z=k_z, gfm_indices=gfm_list)
        study_p = tmp_p / "study.json"
        study_p.write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "study_id": f"{case_id}_sssa",
                    "case_dir": str(case_dir),
                    "pf": {"method": "newton_raphson", "tol": 1e-12, "exact_jacobian": True},
                    "solver": {"integrator": "trapezoidal", "dt_s": 0.001, "t_end_s": 1.0, "omp_threads": 2},
                    "method": {"name": "fixed", "gfm_family": "independent"},
                    "events": [],
                }
            ),
            encoding="utf-8",
        )
        try:
            with HybridSession(case_dir, study_p, "") as sess:
                if trip_sg_index is not None and trip_sg_index >= 0:
                    sess.apply_event({"t_s": 0.0, "kind": "sg_trip", "device_index": int(trip_sg_index)})
                mat = sess.export_state_matrix(gfm_list, solve_equil=solve_equil, continuation=True)
        except Exception as exc:
            return {
                "valid": False,
                "case_id": case_id,
                "k_z": k_z,
                "gfm_indices": gfm_list,
                "trip_sg_index": trip_sg_index,
                "error": _friendly_sssa_error("pf_failed" if "pf" in str(exc).lower() else str(exc)),
            }

    if not mat.get("valid"):
        return {
            "valid": False,
            "case_id": case_id,
            "k_z": k_z,
            "gfm_indices": gfm_list,
            "trip_sg_index": trip_sg_index,
            "error": _friendly_sssa_error(str(mat.get("fail_reason", ""))),
        }

    modal = analyze_state_matrix_modal(
        mat["A_ss"],
        mat["state_labels"],
        mat["device_tags"],
        mat["is_angle_state"],
        mat["rotational_gauge"],
        zeta_target_pct=zeta_target_pct,
    )
    df_eq = float(mat.get("df_equil_hz", 0.0))
    modal.update(
        {
            "case_id": case_id,
            "k_z": k_z,
            "gfm_indices": gfm_list,
            "trip_sg_index": trip_sg_index,
            "f_base_hz": f_base_hz,
            "df_equil_hz": round(df_eq, 5),
            "f_equil_hz": round(f_base_hz + df_eq, 5),
            "equil_max_residual": float(mat.get("equil_max_residual", 0.0)),
            "ibr_ids": [r["id"] for r in devs_meta["ibrs"]],
            "sg_ids": [s["id"] for s in devs_meta["sgs"]],
        }
    )
    return modal


def run_root_locus_sweep_sync(
    req: Dict[str, Any],
    emit_progress: Optional[Callable[[Dict[str, Any]], None]] = None,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Parallel 14-thread Root-Locus sweep over k_z (grid impedance) or discrete GFM recruitment count."""
    case_id = str(req.get("case_id", "ne39_5sg5ibr"))
    sweep_param = str(req.get("sweep_param", "k_z"))  # "k_z" | "gfm_count"
    trip_sg_index = req.get("trip_sg_index")
    if trip_sg_index is not None:
        trip_sg_index = int(trip_sg_index)
    zeta_target_pct = float(req.get("zeta_target_pct", 5.0))
    base_gfm = [int(x) for x in (req.get("gfm_indices") or [])]
    base_kz = float(req.get("k_z", 1.0))

    devs_meta = parse_devices_json(REPO_ROOT / "cases" / case_id / "devices.json")
    n_ibr = len(devs_meta["ibrs"])

    tasks: List[Dict[str, Any]] = []
    if sweep_param == "gfm_count":
        for cnt in range(0, n_ibr + 1):
            tasks.append({"param_val": float(cnt), "label": f"{cnt}/{n_ibr} GFM", "k_z": base_kz, "gfm": list(range(cnt))})
    else:
        kz_vals = [float(x) for x in (req.get("k_z_values") or [0.7, 0.85, 1.0, 1.15, 1.3, 1.45, 1.6, 1.8, 2.0])]
        for kv in kz_vals:
            tasks.append({"param_val": kv, "label": f"k_z={kv:.2f}", "k_z": kv, "gfm": base_gfm})

    total = max(1, len(tasks))
    t0 = time.perf_counter()
    results: List[Optional[Dict[str, Any]]] = [None] * len(tasks)
    cpu_total = max(1, os.cpu_count() or 4)
    n_workers = min(len(tasks), cpu_total)

    def _eval_one(idx: int, task: Dict[str, Any]) -> Dict[str, Any]:
        if cancel_event and cancel_event.is_set():
            return {"valid": False, "cancelled": True}
        res = run_sssa_modal_sync(
            case_id,
            gfm_indices=task["gfm"],
            k_z=task["k_z"],
            trip_sg_index=trip_sg_index,
            solve_equil=True,
            zeta_target_pct=zeta_target_pct,
        )
        # Keep compact mode list for Root-Locus plotting (oscillatory + near-origin modes)
        compact_modes = [
            {
                "sigma": m["sigma"],
                "omega": m["omega"],
                "f_hz": m["f_hz"],
                "zeta_pct": m["zeta_pct"],
                "dominant_device": m["dominant_device"],
                "dominant_state": m["dominant_state"],
            }
            for m in res.get("modes", [])
            if m["sigma"] > -40.0
        ]
        return {
            "idx": idx,
            "param_val": task["param_val"],
            "label": task["label"],
            "k_z": task["k_z"],
            "gfm_indices": task["gfm"],
            "valid": bool(res.get("valid", False)),
            "passed": bool(res.get("passed", False)),
            "zeta_min_pct": res.get("zeta_min_pct"),
            "re_max": res.get("re_max"),
            "n_unstable": res.get("n_unstable", 0),
            "critical_mode": res.get("critical_mode"),
            "modes": compact_modes,
            "error": res.get("error"),
        }

    done = 0
    with ThreadPoolExecutor(max_workers=n_workers) as pool:
        futs = {pool.submit(_eval_one, i, t): i for i, t in enumerate(tasks)}
        for fut in as_completed(futs):
            i = futs[fut]
            results[i] = fut.result()
            done += 1
            if emit_progress:
                elapsed = time.perf_counter() - t0
                eta = (elapsed / done) * (total - done) if done > 0 else None
                emit_progress(
                    {
                        "done": done,
                        "total": total,
                        "stage": f"คำนวณ Root-Locus {done}/{total} ({n_workers} threads)",
                        "elapsed_s": round(elapsed, 2),
                        "eta_s": round(eta, 1) if eta is not None else None,
                        "steps": [r for r in results if r is not None],
                    }
                )

    return {
        "case_id": case_id,
        "sweep_param": sweep_param,
        "zeta_target_pct": zeta_target_pct,
        "elapsed_s": round(time.perf_counter() - t0, 2),
        "steps": [r for r in results if r is not None],
    }
