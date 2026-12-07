"""Multi-Algorithm Real-DAE Parallel Optimization Engine (Pure NumPy: NSGA-II, Constrained CMA-ES, Batch GP-EI BO)."""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import copy
import json
import math
import os
import tempfile
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

import numpy as np

from backend import REPO_ROOT
from backend.case_parser import parse_devices_json, parse_network_json
from gfl_hybrid.session import HybridSession


PARAM_SPECS: Dict[str, Dict[str, Any]] = {
    # Switching policy parameters (study_config["method"])
    "gamma_on": {
        "key": "gamma_on",
        "group": "policy",
        "label": "GFM Engage Threshold (γ_on)",
        "unit": "pu",
        "min": 0.12,
        "max": 0.75,
        "default": 0.30,
    },
    "gamma_off": {
        "key": "gamma_off",
        "group": "policy",
        "label": "GFM Release Threshold (γ_off)",
        "unit": "pu",
        "min": 0.05,
        "max": 0.55,
        "default": 0.20,
    },
    "dwell_on_s": {
        "key": "dwell_on_s",
        "group": "policy",
        "label": "Engage Dwell Time (t_on)",
        "unit": "s",
        "min": 0.02,
        "max": 0.45,
        "default": 0.10,
    },
    "dwell_off_s": {
        "key": "dwell_off_s",
        "group": "policy",
        "label": "Release Dwell Time (t_off)",
        "unit": "s",
        "min": 0.20,
        "max": 2.50,
        "default": 1.00,
    },
    "w_V": {
        "key": "w_V",
        "group": "policy",
        "label": "Severity Weight w_V (Voltage)",
        "unit": "-",
        "min": 0.05,
        "max": 0.90,
        "default": 0.35,
    },
    "w_f": {
        "key": "w_f",
        "group": "policy",
        "label": "Severity Weight w_f (Frequency)",
        "unit": "-",
        "min": 0.05,
        "max": 0.90,
        "default": 0.35,
    },
    "w_RoCoF": {
        "key": "w_RoCoF",
        "group": "policy",
        "label": "Severity Weight w_RoCoF",
        "unit": "-",
        "min": 0.05,
        "max": 0.60,
        "default": 0.15,
    },
    "w_RoCoV": {
        "key": "w_RoCoV",
        "group": "policy",
        "label": "Severity Weight w_RoCoV",
        "unit": "-",
        "min": 0.05,
        "max": 0.60,
        "default": 0.15,
    },
    # Converter & stabilizer parameters (devices.json)
    "M": {
        "key": "M",
        "group": "converter",
        "label": "VSG Virtual Inertia (M)",
        "unit": "s",
        "min": 1.0,
        "max": 10.0,
        "default": 2.4,
    },
    "Dv": {
        "key": "Dv",
        "group": "converter",
        "label": "VSG Virtual Damping (D_v)",
        "unit": "pu",
        "min": 8.0,
        "max": 55.0,
        "default": 20.0,
    },
    "kQ": {
        "key": "kQ",
        "group": "converter",
        "label": "Reactive Power Droop (k_Q)",
        "unit": "pu",
        "min": 0.05,
        "max": 0.65,
        "default": 0.25,
    },
    "K_pss": {
        "key": "K_pss",
        "group": "converter",
        "label": "SG PSS Stabilizer Gain (K_pss)",
        "unit": "pu",
        "min": 1.0,
        "max": 22.0,
        "default": 10.0,
    },
    "k_qv": {
        "key": "k_qv",
        "group": "converter",
        "label": "IEEE 2800 LVRT Gain (k_qv)",
        "unit": "pu",
        "min": 0.5,
        "max": 5.0,
        "default": 2.0,
    },
}


def get_param_specs() -> List[Dict[str, Any]]:
    return [dict(v) for v in PARAM_SPECS.values()]


BUILTIN_AUTOTUNE_PRESETS: List[Dict[str, Any]] = [
    {
        "id": "auto_fast",
        "name": "Auto-Tune เร็ว (แนะนำ)",
        "badge": "Balanced Smart · 1-Click",
        "description": "เลือกอัลกอริทึมตามขนาดกริดอัตโนมัติ (CMA-ES สำหรับเคสเล็ก / Batch GP-EI BO สำหรับเคสใหญ่) จูนทั้ง Switching Policy + VSG Gains ภายใต้ข้อจำกัดแข็ง I ≤ 1.2 pu, V ≥ 0.90 pu",
        "builtin": True,
        "objective_weights": {"severity": 0.65, "duty": 0.35},
    },
    {
        "id": "auto_eco_gfm",
        "name": "Auto-Tune เน้นประหยัด GFM",
        "badge": "Min-Duty Eco · Constrained CMA-ES",
        "description": "เน้นลด GFM Duty (MVA·s) สูงสุดเพื่อประหยัด reserve/storage โดยยังรักษาแรงดัน V_min ≥ 0.90 pu และกระแส I_peak ≤ 1.20 pu ผ่าน Deb's Feasibility Rules",
        "builtin": True,
        "objective_weights": {"severity": 0.35, "duty": 0.65},
    },
    {
        "id": "auto_pareto",
        "name": "Auto-Tune เต็มรูปแบบ (Pareto)",
        "badge": "Multi-Objective · SSSA-Guided NSGA-II",
        "description": "สร้างเส้น Pareto Front เต็มรูปแบบเทียบ GFM Duty (MVA·s) กับ Severity Score ให้คลิกสลับดูกราฟคลื่น Before vs After ของแต่ละจุด trade-off ได้ทันที",
        "builtin": True,
        "objective_weights": {"severity": 0.60, "duty": 0.40},
    },
]


def build_autotune_request(case_id: str, preset_id: str = "auto_fast") -> Dict[str, Any]:
    """Auto-inspect `case_id` topology/size and build a zero-config ready-to-run optimizer request."""
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")
    net_meta = parse_network_json(case_dir / "network.json")
    n_bus = len(net_meta["buses"])

    # Size-aware DAE horizon and parallel budget so 1-click Auto-Tune completes briskly on any grid
    if n_bus <= 10:
        t_end_s, dt_s, pop_base, gen_base = 3.0, 0.001, 6, 4
    elif n_bus <= 20:
        t_end_s, dt_s, pop_base, gen_base = 5.0, 0.001, 6, 4
    elif n_bus <= 50:
        t_end_s, dt_s, pop_base, gen_base = 6.0, 0.001, 6, 4
    else:
        t_end_s, dt_s, pop_base, gen_base = 5.0, 0.002, 4, 3

    pid = str(preset_id or "auto_fast").lower()
    if pid == "auto_eco_gfm":
        return {
            "case_id": case_id,
            "preset_id": "auto_eco_gfm",
            "preset_name": "Auto-Tune เน้นประหยัด GFM",
            "algorithm": "cmaes",
            "param_keys": ["gamma_on", "gamma_off", "dwell_on_s", "dwell_off_s", "w_V", "w_f", "Dv"],
            "pop_size": pop_base,
            "n_generations": gen_base,
            "t_end_s": t_end_s,
            "dt_s": dt_s,
            "check_sssa": False,
            "objective_weights": {"severity": 0.35, "duty": 0.65},
            "constraints": {"i_max_pu": 1.20, "v_min_pu": 0.90, "zeta_min_pct": 5.0},
        }
    if pid == "auto_pareto":
        return {
            "case_id": case_id,
            "preset_id": "auto_pareto",
            "preset_name": "Auto-Tune เต็มรูปแบบ (Pareto)",
            "algorithm": "nsga2",
            "param_keys": ["gamma_on", "gamma_off", "dwell_on_s", "dwell_off_s", "M", "Dv", "kQ"],
            "pop_size": max(6, pop_base + 2) if n_bus <= 50 else 6,
            "n_generations": gen_base,
            "t_end_s": t_end_s,
            "dt_s": dt_s,
            "check_sssa": False,
            "objective_weights": {"severity": 0.60, "duty": 0.40},
            "constraints": {"i_max_pu": 1.20, "v_min_pu": 0.90, "zeta_min_pct": 5.0},
        }
    # Default: auto_fast (CMA-ES for small/medium grids, Batch GP-EI BO for large >= 30 bus grids)
    algo = "bo" if n_bus >= 30 else "cmaes"
    return {
        "case_id": case_id,
        "preset_id": "auto_fast",
        "preset_name": "Auto-Tune เร็ว (แนะนำ)",
        "algorithm": algo,
        "param_keys": ["gamma_on", "gamma_off", "dwell_on_s", "dwell_off_s", "M", "Dv", "kQ"],
        "pop_size": pop_base,
        "n_generations": gen_base,
        "t_end_s": t_end_s,
        "dt_s": dt_s,
        "check_sssa": False,
        "objective_weights": {"severity": 0.65, "duty": 0.35},
        "constraints": {"i_max_pu": 1.20, "v_min_pu": 0.90, "zeta_min_pct": 5.0},
    }


def _default_events_for_case(case_id: str, t_end_s: float) -> List[Dict[str, Any]]:
    t_trip = min(1.0, max(0.15, t_end_s * 0.15))
    if case_id == "ieee9_hybrid":
        return [{"t_s": min(0.25, t_trip), "kind": "sg_trip", "device_index": 0}]
    return [{"t_s": t_trip, "kind": "sg_trip", "device_index": 0}]


def _apply_params_to_configs(
    base_dev_raw: Dict[str, Any],
    base_method: Dict[str, Any],
    params: Dict[str, float],
) -> Tuple[Dict[str, Any], Dict[str, Any]]:
    """Produce patched (devices_json, method_json) reflecting candidate parameter values."""
    dev = copy.deepcopy(base_dev_raw)
    meth = copy.deepcopy(base_method)

    # Ensure release dict exists
    rel = dict(meth.get("release") or {})
    rel.setdefault("enabled", True)
    rel.setdefault("gamma_on", 0.30)
    rel.setdefault("gamma_off", 0.20)
    rel.setdefault("dwell_on_s", 0.10)
    rel.setdefault("dwell_off_s", 1.00)
    rel.setdefault("release_band_hz", 0.10)

    if "gamma_on" in params:
        rel["gamma_on"] = float(params["gamma_on"])
    if "gamma_off" in params:
        rel["gamma_off"] = float(params["gamma_off"])
    # Enforce hysteresis gap gamma_off <= gamma_on - 0.03
    if rel["gamma_off"] > rel["gamma_on"] - 0.03:
        rel["gamma_off"] = max(0.03, rel["gamma_on"] - 0.03)
    if "dwell_on_s" in params:
        rel["dwell_on_s"] = float(params["dwell_on_s"])
    if "dwell_off_s" in params:
        rel["dwell_off_s"] = float(params["dwell_off_s"])
    meth["release"] = rel

    # Severity weights (normalize to sum=1.0 if any weight is tuned)
    if any(k in params for k in ("w_V", "w_f", "w_RoCoF", "w_RoCoV")):
        wv = float(params.get("w_V", 0.35))
        wf = float(params.get("w_f", 0.35))
        wrf = float(params.get("w_RoCoF", 0.15))
        wrv = float(params.get("w_RoCoV", 0.15))
        s = max(1e-9, wv + wf + wrf + wrv)
        meth["severity_weights"] = [round(wv / s, 5), round(wf / s, 5), round(wrf / s, 5), round(wrv / s, 5)]

    # Converter / PSS / LVRT device overrides
    has_vsg = any(k in params for k in ("M", "Dv", "kQ"))
    has_lvrt = "k_qv" in params
    has_pss = "K_pss" in params

    if has_pss:
        dev["pss_enabled"] = True

    if has_vsg or has_lvrt or has_pss:
        for arr_key in ("devices", "ibr", "sg"):
            arr = dev.get(arr_key)
            if not isinstance(arr, list):
                continue
            for item in arr:
                kind = str(item.get("kind", ""))
                if arr_key == "ibr" or kind in ("ibr", "ibr_dual"):
                    if has_vsg:
                        p = dict(item.get("params") or {})
                        if "M" in params:
                            p["M"] = float(params["M"])
                        if "Dv" in params:
                            p["Dv"] = float(params["Dv"])
                        if "kQ" in params:
                            p["kQ"] = float(params["kQ"])
                        item["params"] = p
                    if has_lvrt:
                        lv = dict(item.get("lvrt") or {})
                        lv["enabled"] = True
                        lv["k_qv"] = float(params["k_qv"])
                        lv.setdefault("v_on_pu", 0.85)
                        lv.setdefault("v_deadband_pu", 0.10)
                        lv.setdefault("q_priority", True)
                        item["lvrt"] = lv
                elif arr_key == "sg" or kind in ("sg_kundur6", "kundur6"):
                    if has_pss:
                        ps = dict(item.get("pss") or {})
                        ps["enabled"] = True
                        ps["K_pss"] = float(params["K_pss"])
                        item["pss"] = ps

    return dev, meth


def _decode_vector(u: np.ndarray, keys: List[str], bounds: List[Tuple[float, float]]) -> Dict[str, float]:
    out: Dict[str, float] = {}
    for i, k in enumerate(keys):
        lo, hi = bounds[i]
        val = lo + float(np.clip(u[i], 0.0, 1.0)) * (hi - lo)
        out[k] = round(val, 5)
    if "gamma_on" in out and "gamma_off" in out and out["gamma_off"] > out["gamma_on"] - 0.03:
        out["gamma_off"] = round(max(0.03, out["gamma_on"] - 0.03), 5)
    return out


def _evaluate_candidate(
    trial_id: int,
    params: Dict[str, float],
    *,
    case_id: str,
    src_net_text: str,
    base_dev_raw: Dict[str, Any],
    base_method: Dict[str, Any],
    events: List[Dict[str, Any]],
    t_end_s: float,
    dt_s: float,
    f_base_hz: float,
    total_ibr_mva: float,
    omp_threads: int,
    constraints: Dict[str, float],
    objective_weights: Dict[str, float],
    check_sssa: bool,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Run one real C++17 DAE simulation for `params` and compute Pareto objectives + Deb constraints."""
    dev_cfg, meth_cfg = _apply_params_to_configs(base_dev_raw, base_method, params)

    i_max_lim = float(constraints.get("i_max_pu", 1.20))
    v_min_lim = float(constraints.get("v_min_pu", 0.90))
    zeta_min_lim = float(constraints.get("zeta_min_pct", 5.0))
    t_dist = min((float(e.get("t_s", 0.0)) for e in events), default=0.0)

    with tempfile.TemporaryDirectory(prefix="gfl_opt_") as tmp:
        tmp_p = Path(tmp)
        (tmp_p / "network.json").write_text(src_net_text, encoding="utf-8")
        (tmp_p / "devices.json").write_text(json.dumps(dev_cfg), encoding="utf-8")
        study_p = tmp_p / "study.json"
        study_cfg = {
            "schema_version": 1,
            "study_id": f"opt_t{trial_id}",
            "case_dir": str(tmp_p),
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
            "method": meth_cfg,
            "events": events,
        }
        study_p.write_text(json.dumps(study_cfg), encoding="utf-8")

        gfm_duty_mvas = 0.0
        peak_df_hz = 0.0
        v_min_pu = 9.9
        i_peak_pu = 0.0
        n_switches = 0
        prev_modes: Dict[str, int] = {}
        t_last_outside = t_dist
        prev_t = 0.0
        converged = False
        zeta_min_pct: Optional[float] = None
        sample_stride = max(1, int(round(0.04 / max(1e-5, dt_s))))
        tr_t: List[float] = []
        tr_f: List[float] = []
        tr_v: List[float] = []
        tr_gfm: List[float] = []

        try:
            with HybridSession(tmp_p, study_p, "") as sess:
                # Record t=0 initial point for smooth Before/After waveform start
                snap0 = sess.snapshot()
                tr_t.append(round(float(snap0.get("t_s", 0.0)), 4))
                tr_f.append(round(float(snap0.get("f_sys_hz", f_base_hz)), 5))
                tr_v.append(round(float(snap0.get("v_min_pu", 1.0)), 5))
                tr_gfm.append(
                    round(
                        sum(float(r.get("rating_mva", 100.0)) for r in snap0.get("ibrs", []) if int(r.get("mode", 0)) == 1),
                        2,
                    )
                )

                step_i = 0
                while not sess.halted and sess.time < t_end_s - 1e-12:
                    if cancel_event and cancel_event.is_set():
                        return {"trial_id": trial_id, "cancelled": True, "converged": False, "feasible": False, "cv": 99.0}
                    rem = t_end_s - sess.time
                    sess.step(rem if rem < dt_s - 1e-12 else 0.0)
                    step_i += 1
                    if step_i % sample_stride == 0 or sess.halted or sess.time >= t_end_s - 1e-12:
                        snap = sess.snapshot()
                        t_now = float(snap.get("t_s", sess.time))
                        dt_seg = max(0.0, t_now - prev_t)
                        prev_t = t_now

                        v_m = float(snap.get("v_min_pu", 1.0))
                        f_s = float(snap.get("f_sys_hz", f_base_hz))
                        df = abs(f_s - f_base_hz)
                        if math.isfinite(v_m):
                            v_min_pu = min(v_min_pu, v_m)
                        if math.isfinite(df):
                            peak_df_hz = max(peak_df_hz, df)
                        if t_now >= t_dist and (df > 0.10 or v_m < 0.92):
                            t_last_outside = t_now

                        active_gfm_mva = 0.0
                        for r in snap.get("ibrs", []):
                            rid = str(r.get("id", ""))
                            md = int(r.get("mode", 0))
                            if rid in prev_modes and prev_modes[rid] != md:
                                n_switches += 1
                            prev_modes[rid] = md
                            if md == 1:
                                rmva = float(r.get("rating_mva", 100.0))
                                gfm_duty_mvas += rmva * dt_seg
                                active_gfm_mva += rmva
                            v_bus = max(0.05, float(r.get("v_mag_pu", 1.0)))
                            s_sys = math.hypot(float(r.get("p_sys_pu", 0.0)), float(r.get("q_sys_pu", 0.0)))
                            i_conv = (s_sys / v_bus) * float(r.get("kappa", 1.0))
                            if math.isfinite(i_conv):
                                i_peak_pu = max(i_peak_pu, i_conv)

                        if math.isfinite(f_s) and math.isfinite(v_m):
                            tr_t.append(round(t_now, 4))
                            tr_f.append(round(f_s, 5))
                            tr_v.append(round(v_m, 5))
                            tr_gfm.append(round(active_gfm_mva, 2))

                converged = bool(sess.converged and not sess.halted and sess.time >= t_end_s - 2.0 * dt_s)
                if check_sssa and converged:
                    try:
                        ss = sess.evaluate_sssa(solve_equil=True, continuation=True, zeta_min_target=zeta_min_lim / 100.0)
                        if ss.get("valid"):
                            zeta_min_pct = round(float(ss.get("zeta_min", 0.0)) * 100.0, 3)
                    except Exception:
                        zeta_min_pct = None
        except Exception:
            converged = False

    # Decimate waveform trace to <= 140 points for crisp, lightweight WebSocket rendering
    if len(tr_t) > 140:
        idxs = np.linspace(0, len(tr_t) - 1, 140, dtype=int)
        tr_t = [tr_t[int(i)] for i in idxs]
        tr_f = [tr_f[int(i)] for i in idxs]
        tr_v = [tr_v[int(i)] for i in idxs]
        tr_gfm = [tr_gfm[int(i)] for i in idxs]

    if v_min_pu > 5.0:
        v_min_pu = 0.0
    t_recover_s = max(0.0, t_last_outside - t_dist) if converged else t_end_s

    # Composite severity objective (Obj 2) vs GFM Duty MVA*s (Obj 1)
    severity_score = (
        0.45 * (peak_df_hz / 0.50)
        + 0.35 * (max(0.0, 1.0 - v_min_pu) / 0.10)
        + 0.20 * (t_recover_s / max(1.0, t_end_s - t_dist))
    )
    if not converged:
        severity_score += 5.0

    norm_duty = gfm_duty_mvas / max(50.0, total_ibr_mva * max(0.5, t_end_s))
    w_sev = float(objective_weights.get("severity", 0.65))
    w_duty = float(objective_weights.get("duty", 0.35))
    w_tot = max(1e-6, w_sev + w_duty)
    objective_single = (w_sev / w_tot) * severity_score + (w_duty / w_tot) * norm_duty

    # Deb's hard constraint violation cv
    cv_i = max(0.0, i_peak_pu - i_max_lim)
    cv_v = max(0.0, v_min_lim - v_min_pu)
    cv_z = max(0.0, (zeta_min_lim - zeta_min_pct) / 10.0) if zeta_min_pct is not None else 0.0
    cv = (10.0 if not converged else 0.0) + cv_i + cv_v + cv_z
    feasible = bool(converged and cv <= 1e-9)

    return {
        "trial_id": trial_id,
        "params": dict(params),
        "converged": converged,
        "feasible": feasible,
        "cv": round(cv, 6),
        "gfm_duty_mvas": round(gfm_duty_mvas, 3),
        "peak_df_hz": round(peak_df_hz, 5),
        "v_min_pu": round(v_min_pu, 5),
        "i_peak_pu": round(i_peak_pu, 4),
        "t_recover_s": round(t_recover_s, 3),
        "n_switches": n_switches,
        "zeta_min_pct": zeta_min_pct,
        "severity_score": round(severity_score, 5),
        "objective_single": round(objective_single, 5),
        "trace": {
            "t": tr_t,
            "f_sys_hz": tr_f,
            "v_min_pu": tr_v,
            "gfm_mva": tr_gfm,
        },
        "sim_override": {
            "case_id": case_id,
            "method": meth_cfg,
            "params": dict(params),
            "events": events,
            "t_end_s": t_end_s,
            "dt_s": dt_s,
        },
    }


def _deb_rank_key(trial: Dict[str, Any]) -> Tuple[int, float, float]:
    """Deb's feasibility ordering for single-objective optimization (lower tuple is better)."""
    if trial.get("feasible"):
        return (0, 0.0, float(trial.get("objective_single", 1e9)))
    return (1, float(trial.get("cv", 1e9)), float(trial.get("objective_single", 1e9)))


def _deb_dominates(a: Dict[str, Any], b: Dict[str, Any]) -> bool:
    """Constrained Pareto dominance (Deb et al. 2002) minimizing (gfm_duty_mvas, severity_score)."""
    fa, fb = bool(a.get("feasible")), bool(b.get("feasible"))
    if fa and not fb:
        return True
    if not fa and fb:
        return False
    if not fa and not fb:
        return float(a.get("cv", 1e9)) < float(b.get("cv", 1e9))
    a1, a2 = float(a["gfm_duty_mvas"]), float(a["severity_score"])
    b1, b2 = float(b["gfm_duty_mvas"]), float(b["severity_score"])
    return (a1 <= b1 and a2 <= b2) and (a1 < b1 or a2 < b2)


def _fast_non_dominated_sort(pop: List[Dict[str, Any]]) -> List[List[int]]:
    n = len(pop)
    S: List[List[int]] = [[] for _ in range(n)]
    n_dom = [0] * n
    fronts: List[List[int]] = [[]]

    for p in range(n):
        for q in range(n):
            if p == q:
                continue
            if _deb_dominates(pop[p], pop[q]):
                S[p].append(q)
            elif _deb_dominates(pop[q], pop[p]):
                n_dom[p] += 1
        if n_dom[p] == 0:
            fronts[0].append(p)

    i = 0
    while i < len(fronts) and fronts[i]:
        nxt: List[int] = []
        for p in fronts[i]:
            for q in S[p]:
                n_dom[q] -= 1
                if n_dom[q] == 0:
                    nxt.append(q)
        i += 1
        if nxt:
            fronts.append(nxt)
    return fronts


def _crowding_distance(pop: List[Dict[str, Any]], front: List[int]) -> Dict[int, float]:
    dist = {idx: 0.0 for idx in front}
    if len(front) <= 2:
        for idx in front:
            dist[idx] = float("inf")
        return dist
    for key in ("gfm_duty_mvas", "severity_score"):
        ordered = sorted(front, key=lambda idx: float(pop[idx][key]))
        dist[ordered[0]] = float("inf")
        dist[ordered[-1]] = float("inf")
        lo = float(pop[ordered[0]][key])
        hi = float(pop[ordered[-1]][key])
        span = max(1e-9, hi - lo)
        for j in range(1, len(ordered) - 1):
            if math.isinf(dist[ordered[j]]):
                continue
            dist[ordered[j]] += (float(pop[ordered[j + 1]][key]) - float(pop[ordered[j - 1]][key])) / span
    return dist


def _extract_pareto_front(trials: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
    valid = [t for t in trials if not t.get("cancelled")]
    if not valid:
        return []
    fronts = _fast_non_dominated_sort(valid)
    pf = [valid[i] for i in fronts[0]] if fronts else []
    pf.sort(key=lambda t: float(t.get("gfm_duty_mvas", 0.0)))
    return pf


# --- Pure-NumPy GP with Matérn-5/2 kernel & Analytical Expected Improvement ---


def _norm_pdf(z: np.ndarray) -> np.ndarray:
    return np.exp(-0.5 * z * z) / math.sqrt(2.0 * math.pi)


def _norm_cdf(z: np.ndarray) -> np.ndarray:
    return 0.5 * (1.0 + np.vectorize(math.erf)(z / math.sqrt(2.0)))


def _matern52_kernel(X1: np.ndarray, X2: np.ndarray, length_scale: float = 0.35, sigma_f: float = 1.0) -> np.ndarray:
    diff = X1[:, None, :] - X2[None, :, :]
    r = np.sqrt(np.maximum(0.0, np.sum(diff * diff, axis=2))) / max(1e-6, length_scale)
    s5 = math.sqrt(5.0) * r
    return (sigma_f * sigma_f) * (1.0 + s5 + (5.0 / 3.0) * r * r) * np.exp(-s5)


class _PureNumpyGP:
    """Lightweight Cholesky Gaussian Process with Matérn-5/2 kernel for real-DAE BO."""

    def __init__(self, length_scale: float = 0.35, noise: float = 1e-4) -> None:
        self.length_scale = length_scale
        self.noise = noise
        self.X: Optional[np.ndarray] = None
        self.y_mean: float = 0.0
        self.y_std: float = 1.0
        self.L: Optional[np.ndarray] = None
        self.alpha: Optional[np.ndarray] = None

    def fit(self, X: np.ndarray, y: np.ndarray) -> None:
        self.X = np.asarray(X, dtype=np.float64)
        yv = np.asarray(y, dtype=np.float64)
        self.y_mean = float(np.mean(yv))
        self.y_std = float(np.std(yv))
        if self.y_std < 1e-9:
            self.y_std = 1.0
        yn = (yv - self.y_mean) / self.y_std

        n = self.X.shape[0]
        K = _matern52_kernel(self.X, self.X, self.length_scale, 1.0)
        K[np.diag_indices(n)] += self.noise
        jitter = 1e-6
        for _ in range(6):
            try:
                self.L = np.linalg.cholesky(K)
                break
            except np.linalg.LinAlgError:
                K[np.diag_indices(n)] += jitter
                jitter *= 10.0
        else:
            # Ridge fallback
            self.L = np.linalg.cholesky(K + 1e-2 * np.eye(n))

        v = np.linalg.solve(self.L, yn)
        self.alpha = np.linalg.solve(self.L.T, v)

    def predict(self, X_star: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
        assert self.X is not None and self.L is not None and self.alpha is not None
        K_s = _matern52_kernel(X_star, self.X, self.length_scale, 1.0)
        mu_n = K_s @ self.alpha
        v = np.linalg.solve(self.L, K_s.T)
        var_n = np.maximum(1e-9, 1.0 - np.sum(v * v, axis=0))
        mu = self.y_mean + self.y_std * mu_n
        std = self.y_std * np.sqrt(var_n)
        return mu, std


def run_optimizer_sync(
    req: Dict[str, Any],
    emit_progress: Optional[Callable[[Dict[str, Any]], None]] = None,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Run real-DAE parallel tuning with NSGA-II, Constrained CMA-ES, or Batch GP-EI Bayesian Optimization."""
    case_id = str(req.get("case_id", "ieee9_hybrid"))
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")

    algorithm = str(req.get("algorithm", "nsga2")).lower()
    if algorithm not in ("nsga2", "cmaes", "bo"):
        raise ValueError(f"Unsupported optimizer algorithm: {algorithm}")

    param_keys = [str(k) for k in (req.get("param_keys") or ["gamma_on", "gamma_off", "dwell_on_s", "M", "Dv"])]
    param_keys = [k for k in param_keys if k in PARAM_SPECS]
    if not param_keys:
        param_keys = ["gamma_on", "gamma_off", "M", "Dv"]

    custom_bounds = req.get("bounds") or {}
    bounds: List[Tuple[float, float]] = []
    for k in param_keys:
        spec = PARAM_SPECS[k]
        b = custom_bounds.get(k)
        if isinstance(b, (list, tuple)) and len(b) == 2 and float(b[1]) > float(b[0]):
            bounds.append((float(b[0]), float(b[1])))
        else:
            bounds.append((float(spec["min"]), float(spec["max"])))

    t_end_s = max(0.5, float(req.get("t_end_s", 4.0 if case_id == "ieee9_hybrid" else 8.0)))
    dt_s = max(0.0002, min(0.005, float(req.get("dt_s", 0.001))))
    pop_size = max(4, min(32, int(req.get("pop_size", 8))))
    n_generations = max(2, min(40, int(req.get("n_generations", 5))))
    seed = int(req.get("seed", 42))
    check_sssa = bool(req.get("check_sssa", False))
    constraints = {
        "i_max_pu": float((req.get("constraints") or {}).get("i_max_pu", 1.20)),
        "v_min_pu": float((req.get("constraints") or {}).get("v_min_pu", 0.90)),
        "zeta_min_pct": float((req.get("constraints") or {}).get("zeta_min_pct", 5.0)),
    }
    raw_ow = req.get("objective_weights") or {}
    objective_weights = {
        "severity": max(0.05, float(raw_ow.get("severity", 0.65))),
        "duty": max(0.05, float(raw_ow.get("duty", 0.35))),
    }
    preset_id = req.get("preset_id")
    preset_name = req.get("preset_name")

    src_net_text = (case_dir / "network.json").read_text(encoding="utf-8")
    base_dev_raw = json.loads((case_dir / "devices.json").read_text(encoding="utf-8"))
    net_meta = parse_network_json(case_dir / "network.json")
    devs_meta = parse_devices_json(case_dir / "devices.json")
    f_base_hz = float(net_meta.get("f_base_hz", 60.0))
    total_ibr_mva = sum(float(r.get("rating_mva", 100.0)) for r in devs_meta["ibrs"]) or 100.0

    events = list(req.get("events") or _default_events_for_case(case_id, t_end_s))
    base_method = {
        "name": "adaptive_restoration",
        "gfm_family": "coordinated",
        "selector_mode": "automatic",
        "transfer_tol": 1e-10,
        "jf_mode": "band",
        "jf_band_hz": 0.5,
        "sev_df_hz": 0.5,
        "sev_hyst": 0.30,
        "full_handback": True,
        "qstop": {"mode": "band", "df_hz": 0.5, "rocof_hz_s": 1.0, "vmin_pu": 0.90, "t_meas_s": 0.4},
        "scr_screening": {"enabled": False, "scr_star": 3.0},
        "sssa_gate": {"enabled": False},
        "release": {
            "enabled": True,
            "gamma_on": 0.30,
            "gamma_off": 0.20,
            "dwell_on_s": 0.10,
            "dwell_off_s": 1.00,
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

    rng = np.random.default_rng(seed)
    dim = len(param_keys)
    cpu_total = max(1, os.cpu_count() or 4)
    n_workers = min(pop_size, cpu_total)
    omp_per_worker = max(1, cpu_total // max(1, n_workers))
    total_evals_planned = 1 + pop_size * n_generations
    t0 = time.perf_counter()

    all_trials: List[Dict[str, Any]] = []
    convergence: List[Dict[str, Any]] = []
    trial_counter = 0

    def _eval_batch(u_batch: List[np.ndarray]) -> List[Dict[str, Any]]:
        nonlocal trial_counter
        jobs_in: List[Tuple[int, Dict[str, float]]] = []
        for u in u_batch:
            trial_counter += 1
            jobs_in.append((trial_counter, _decode_vector(u, param_keys, bounds)))

        def _one(item: Tuple[int, Dict[str, float]]) -> Dict[str, Any]:
            tid, pdict = item
            return _evaluate_candidate(
                tid,
                pdict,
                case_id=case_id,
                src_net_text=src_net_text,
                base_dev_raw=base_dev_raw,
                base_method=base_method,
                events=events,
                t_end_s=t_end_s,
                dt_s=dt_s,
                f_base_hz=f_base_hz,
                total_ibr_mva=total_ibr_mva,
                omp_threads=omp_per_worker,
                constraints=constraints,
                objective_weights=objective_weights,
                check_sssa=check_sssa,
                cancel_event=cancel_event,
            )

        with ThreadPoolExecutor(max_workers=min(len(jobs_in), n_workers)) as pool:
            return list(pool.map(_one, jobs_in))

    def _strip_trace(t: Dict[str, Any]) -> Dict[str, Any]:
        return {k: v for k, v in t.items() if k != "trace"}

    def _build_report(baseline: Dict[str, Any], gen_idx: int) -> Dict[str, Any]:
        valid = [t for t in all_trials if not t.get("cancelled")]
        best = min(valid, key=_deb_rank_key) if valid else baseline
        pareto = _extract_pareto_front(valid)
        n_feas = sum(1 for t in valid if t.get("feasible"))
        return {
            "case_id": case_id,
            "f_base_hz": f_base_hz,
            "preset_id": preset_id,
            "preset_name": preset_name,
            "algorithm": algorithm,
            "param_keys": param_keys,
            "bounds": {k: list(b) for k, b in zip(param_keys, bounds)},
            "constraints": constraints,
            "objective_weights": objective_weights,
            "generation": gen_idx,
            "n_generations": n_generations,
            "n_evals": len(valid),
            "n_feasible": n_feas,
            "n_workers": n_workers,
            "elapsed_s": round(time.perf_counter() - t0, 2),
            "baseline": baseline,
            "best": best,
            "pareto_front": pareto,
            "convergence": list(convergence),
            "trials": [_strip_trace(t) for t in valid[-120:]],
        }

    # Step 0: Evaluate Baseline (default values) for exact Before vs After
    u_base = np.array(
        [
            np.clip((PARAM_SPECS[k]["default"] - lo) / max(1e-9, hi - lo), 0.0, 1.0)
            for k, (lo, hi) in zip(param_keys, bounds)
        ],
        dtype=np.float64,
    )
    baseline = _evaluate_candidate(
        0,
        _decode_vector(u_base, param_keys, bounds),
        case_id=case_id,
        src_net_text=src_net_text,
        base_dev_raw=base_dev_raw,
        base_method=base_method,
        events=events,
        t_end_s=t_end_s,
        dt_s=dt_s,
        f_base_hz=f_base_hz,
        total_ibr_mva=total_ibr_mva,
        omp_threads=min(4, cpu_total),
        constraints=constraints,
        objective_weights=objective_weights,
        check_sssa=check_sssa,
        cancel_event=cancel_event,
    )
    all_trials.append(baseline)
    convergence.append(
        {
            "gen": 0,
            "evals": 1,
            "best_obj": baseline["objective_single"],
            "best_severity": baseline["severity_score"],
            "best_duty": baseline["gfm_duty_mvas"],
            "best_cv": baseline["cv"],
            "feasible": baseline["feasible"],
        }
    )

    if emit_progress:
        emit_progress(
            {
                "done": 1,
                "total": total_evals_planned,
                "stage": f"คำนวณ Baseline เสร็จสิ้น · เริ่ม {algorithm.upper()} ({n_workers} threads)",
                "elapsed_s": round(time.perf_counter() - t0, 2),
                "eta_s": None,
                "report": _build_report(baseline, 0),
            }
        )

    # Helper: Latin Hypercube sample in [0, 1]^dim
    def _lhs_sample(n: int) -> np.ndarray:
        U = np.zeros((n, dim), dtype=np.float64)
        for d in range(dim):
            perm = rng.permutation(n)
            U[:, d] = (perm + rng.uniform(0.0, 1.0, size=n)) / float(n)
        return U

    # ---------------- Algorithm 1: SSSA-Guided Constrained NSGA-II ----------------
    if algorithm == "nsga2":
        pop_u = list(_lhs_sample(pop_size))
        pop_u[0] = u_base.copy()
        pop_trials = _eval_batch(pop_u)
        all_trials.extend([t for t in pop_trials if not t.get("cancelled")])

        for gen in range(1, n_generations + 1):
            if cancel_event and cancel_event.is_set():
                break
            valid = [t for t in all_trials if not t.get("cancelled")]
            best_now = min(valid, key=_deb_rank_key)
            convergence.append(
                {
                    "gen": gen,
                    "evals": len(valid),
                    "best_obj": best_now["objective_single"],
                    "best_severity": best_now["severity_score"],
                    "best_duty": best_now["gfm_duty_mvas"],
                    "best_cv": best_now["cv"],
                    "feasible": best_now["feasible"],
                }
            )
            if emit_progress:
                elapsed = time.perf_counter() - t0
                done = len(valid)
                eta = (elapsed / max(1, done)) * max(0, total_evals_planned - done)
                emit_progress(
                    {
                        "done": done,
                        "total": total_evals_planned,
                        "stage": f"NSGA-II รุ่นที่ {gen}/{n_generations} ({n_workers} threads)",
                        "elapsed_s": round(elapsed, 2),
                        "eta_s": round(eta, 1),
                        "report": _build_report(baseline, gen),
                    }
                )
            if gen == n_generations:
                break

            # Rank + Crowding for tournament selection
            fronts = _fast_non_dominated_sort(pop_trials)
            rank_of: Dict[int, int] = {}
            crowd_of: Dict[int, float] = {}
            for r_i, fr in enumerate(fronts):
                cd = _crowding_distance(pop_trials, fr)
                for idx in fr:
                    rank_of[idx] = r_i
                    crowd_of[idx] = cd[idx]

            def _tourn() -> int:
                a, b = int(rng.integers(0, len(pop_trials))), int(rng.integers(0, len(pop_trials)))
                if rank_of[a] != rank_of[b]:
                    return a if rank_of[a] < rank_of[b] else b
                return a if crowd_of[a] >= crowd_of[b] else b

            # SBX crossover + polynomial mutation
            off_u: List[np.ndarray] = []
            while len(off_u) < pop_size:
                p1 = pop_u[_tourn()]
                p2 = pop_u[_tourn()]
                c1, c2 = p1.copy(), p2.copy()
                if rng.random() < 0.9:
                    u_r = rng.random(dim)
                    eta_c = 15.0
                    beta = np.where(u_r <= 0.5, (2.0 * u_r) ** (1.0 / (eta_c + 1.0)), (1.0 / (2.0 * (1.0 - u_r))) ** (1.0 / (eta_c + 1.0)))
                    c1 = 0.5 * ((1.0 + beta) * p1 + (1.0 - beta) * p2)
                    c2 = 0.5 * ((1.0 - beta) * p1 + (1.0 + beta) * p2)
                for child in (c1, c2):
                    mut_mask = rng.random(dim) < (1.0 / max(1, dim))
                    if np.any(mut_mask):
                        r_m = rng.random(dim)
                        eta_m = 20.0
                        delta_q = np.where(
                            r_m < 0.5,
                            (2.0 * r_m) ** (1.0 / (eta_m + 1.0)) - 1.0,
                            1.0 - (2.0 * (1.0 - r_m)) ** (1.0 / (eta_m + 1.0)),
                        )
                        child = np.where(mut_mask, child + 0.25 * delta_q, child)
                    off_u.append(np.clip(child, 0.0, 1.0))
                    if len(off_u) >= pop_size:
                        break

            off_trials = _eval_batch(off_u)
            all_trials.extend([t for t in off_trials if not t.get("cancelled")])
            if cancel_event and cancel_event.is_set():
                break

            comb_u = pop_u + off_u
            comb_t = pop_trials + off_trials
            comb_fronts = _fast_non_dominated_sort(comb_t)
            next_u: List[np.ndarray] = []
            next_t: List[Dict[str, Any]] = []
            for fr in comb_fronts:
                if len(next_t) + len(fr) <= pop_size:
                    for idx in fr:
                        next_u.append(comb_u[idx])
                        next_t.append(comb_t[idx])
                else:
                    cd = _crowding_distance(comb_t, fr)
                    fr_sorted = sorted(fr, key=lambda idx: cd[idx], reverse=True)
                    rem = pop_size - len(next_t)
                    for idx in fr_sorted[:rem]:
                        next_u.append(comb_u[idx])
                        next_t.append(comb_t[idx])
                    break
            pop_u, pop_trials = next_u, next_t

    # ---------------- Algorithm 2: Constrained (μ/μ_w, λ)-CMA-ES + Deb's Rules ----------------
    elif algorithm == "cmaes":
        lam = pop_size
        mu = max(2, lam // 2)
        raw_w = np.log(mu + 0.5) - np.log(np.arange(1, mu + 1, dtype=np.float64))
        weights = raw_w / np.sum(raw_w)
        mu_eff = 1.0 / float(np.sum(weights * weights))

        c_sigma = (mu_eff + 2.0) / (dim + mu_eff + 5.0)
        d_sigma = 1.0 + 2.0 * max(0.0, math.sqrt((mu_eff - 1.0) / (dim + 1.0)) - 1.0) + c_sigma
        c_c = (4.0 + mu_eff / dim) / (dim + 4.0 + 2.0 * mu_eff / dim)
        c_1 = 2.0 / ((dim + 1.3) ** 2 + mu_eff)
        c_mu = min(1.0 - c_1, 2.0 * (mu_eff - 2.0 + 1.0 / mu_eff) / ((dim + 2.0) ** 2 + mu_eff))
        chi_n = math.sqrt(dim) * (1.0 - 1.0 / (4.0 * dim) + 1.0 / (21.0 * dim * dim))

        mean = u_base.copy()
        sigma = 0.25
        C = np.eye(dim, dtype=np.float64)
        p_sigma = np.zeros(dim, dtype=np.float64)
        p_c = np.zeros(dim, dtype=np.float64)

        for gen in range(1, n_generations + 1):
            if cancel_event and cancel_event.is_set():
                break
            C = 0.5 * (C + C.T)
            eigvals, B = np.linalg.eigh(C)
            eigvals = np.maximum(1e-10, eigvals)
            D = np.sqrt(eigvals)
            invsqrtC = B @ np.diag(1.0 / D) @ B.T

            arz = rng.standard_normal((lam, dim))
            arx = np.clip(mean[None, :] + sigma * (arz @ np.diag(D) @ B.T), 0.0, 1.0)
            trials = _eval_batch([arx[i] for i in range(lam)])
            all_trials.extend([t for t in trials if not t.get("cancelled")])
            if cancel_event and cancel_event.is_set():
                break

            order = sorted(range(lam), key=lambda i: _deb_rank_key(trials[i]))
            sel = arx[order[:mu]]
            old_mean = mean.copy()
            mean = np.sum(weights[:, None] * sel, axis=0)
            y_w = (mean - old_mean) / max(1e-9, sigma)

            p_sigma = (1.0 - c_sigma) * p_sigma + math.sqrt(c_sigma * (2.0 - c_sigma) * mu_eff) * (invsqrtC @ y_w)
            hsig = float(np.linalg.norm(p_sigma) / math.sqrt(1.0 - (1.0 - c_sigma) ** (2 * gen)) < (1.4 + 2.0 / (dim + 1.0)) * chi_n)
            p_c = (1.0 - c_c) * p_c + hsig * math.sqrt(c_c * (2.0 - c_c) * mu_eff) * y_w

            ys = (sel - old_mean[None, :]) / max(1e-9, sigma)
            rank_mu = np.zeros((dim, dim), dtype=np.float64)
            for j in range(mu):
                rank_mu += weights[j] * np.outer(ys[j], ys[j])
            C = (1.0 - c_1 - c_mu) * C + c_1 * (np.outer(p_c, p_c) + (1.0 - hsig) * c_c * (2.0 - c_c) * C) + c_mu * rank_mu
            sigma = float(np.clip(sigma * math.exp((c_sigma / d_sigma) * (np.linalg.norm(p_sigma) / chi_n - 1.0)), 0.02, 0.50))

            valid = [t for t in all_trials if not t.get("cancelled")]
            best_now = min(valid, key=_deb_rank_key)
            convergence.append(
                {
                    "gen": gen,
                    "evals": len(valid),
                    "best_obj": best_now["objective_single"],
                    "best_severity": best_now["severity_score"],
                    "best_duty": best_now["gfm_duty_mvas"],
                    "best_cv": best_now["cv"],
                    "feasible": best_now["feasible"],
                }
            )
            if emit_progress:
                elapsed = time.perf_counter() - t0
                done = len(valid)
                eta = (elapsed / max(1, done)) * max(0, total_evals_planned - done)
                emit_progress(
                    {
                        "done": done,
                        "total": total_evals_planned,
                        "stage": f"Constrained CMA-ES รุ่นที่ {gen}/{n_generations} (σ={sigma:.3f}, {n_workers} threads)",
                        "elapsed_s": round(elapsed, 2),
                        "eta_s": round(eta, 1),
                        "report": _build_report(baseline, gen),
                    }
                )

    # ---------------- Algorithm 3: Pure-NumPy Parallel Batch GP-EI Bayesian Optimization ----------------
    else:
        X_obs = [u_base.copy()]
        y_obs = [float(baseline["objective_single"]) + 3.0 * float(baseline["cv"])]

        # Batch 1: Latin-Hypercube Space-Filling Initialization
        U_init = _lhs_sample(pop_size)
        init_trials = _eval_batch([U_init[i] for i in range(pop_size)])
        for i, tr in enumerate(init_trials):
            if not tr.get("cancelled"):
                all_trials.append(tr)
                X_obs.append(U_init[i].copy())
                y_obs.append(float(tr["objective_single"]) + 3.0 * float(tr["cv"]))

        for gen in range(1, n_generations + 1):
            if cancel_event and cancel_event.is_set():
                break
            valid = [t for t in all_trials if not t.get("cancelled")]
            best_now = min(valid, key=_deb_rank_key)
            convergence.append(
                {
                    "gen": gen,
                    "evals": len(valid),
                    "best_obj": best_now["objective_single"],
                    "best_severity": best_now["severity_score"],
                    "best_duty": best_now["gfm_duty_mvas"],
                    "best_cv": best_now["cv"],
                    "feasible": best_now["feasible"],
                }
            )
            if emit_progress:
                elapsed = time.perf_counter() - t0
                done = len(valid)
                eta = (elapsed / max(1, done)) * max(0, total_evals_planned - done)
                emit_progress(
                    {
                        "done": done,
                        "total": total_evals_planned,
                        "stage": f"Batch GP-EI BO รอบที่ {gen}/{n_generations} ({n_workers} threads)",
                        "elapsed_s": round(elapsed, 2),
                        "eta_s": round(eta, 1),
                        "report": _build_report(baseline, gen),
                    }
                )
            if gen == n_generations:
                break

            # Kriging Believer parallel batch selection using Matérn-5/2 GP + Expected Improvement
            X_fant = np.vstack(X_obs)
            y_fant = np.array(y_obs, dtype=np.float64)
            next_batch: List[np.ndarray] = []

            for _ in range(pop_size):
                gp = _PureNumpyGP(length_scale=0.35, noise=1e-3)
                gp.fit(X_fant, y_fant)
                # Candidate pool: 600 uniform + 200 local perturbations around best observed
                best_idx = int(np.argmin(y_fant))
                C_global = rng.uniform(0.0, 1.0, size=(600, dim))
                C_local = np.clip(X_fant[best_idx][None, :] + rng.normal(0.0, 0.12, size=(200, dim)), 0.0, 1.0)
                C_pool = np.vstack([C_global, C_local])

                mu, std = gp.predict(C_pool)
                f_best = float(np.min(y_fant))
                imp = f_best - mu - 0.01
                z = imp / np.maximum(1e-9, std)
                ei = np.where(std > 1e-9, imp * _norm_cdf(z) + std * _norm_pdf(z), 0.0)

                pick = int(np.argmax(ei))
                x_new = C_pool[pick]
                next_batch.append(x_new)
                # Kriging Believer fantasy: augment GP with predicted mean at x_new
                X_fant = np.vstack([X_fant, x_new[None, :]])
                y_fant = np.append(y_fant, float(mu[pick]))

            batch_trials = _eval_batch(next_batch)
            for x_new, tr in zip(next_batch, batch_trials):
                if not tr.get("cancelled"):
                    all_trials.append(tr)
                    X_obs.append(x_new.copy())
                    y_obs.append(float(tr["objective_single"]) + 3.0 * float(tr["cv"]))

    return _build_report(baseline, n_generations)
