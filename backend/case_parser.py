"""Parser for GridFormLab-Hybrid cases, studies, runs, and IEEE paper SLD topology coordinates."""

from __future__ import annotations

import json
import math
import struct
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

from backend import REPO_ROOT


def decode_hex_or_float(val: Any) -> float:
    """Decode numeric JSON field supporting 64-bit IEEE-754 '0x...' hexfloat strings."""
    if isinstance(val, (int, float)):
        return float(val)
    if isinstance(val, str):
        s = val.strip()
        if s.lower().startswith("0x") and len(s) == 18:
            raw_bytes = bytes.fromhex(s[2:])
            return float(struct.unpack(">d", raw_bytes)[0])
        return float(s)
    raise ValueError(f"Unsupported numeric field: {val!r}")


def _unwrap_flat(blk: Any, cols: int) -> Optional[Tuple[int, List[float]]]:
    if not isinstance(blk, list) or not blk:
        return None
    flat = blk[0] if (len(blk) == 1 and isinstance(blk[0], list)) else blk
    if not isinstance(flat, list) or not flat or (len(flat) % cols) != 0:
        return None
    rows = len(flat) // cols
    return rows, [decode_hex_or_float(v) for v in flat]


def _mcol(flat: List[float], rows: int, r1: int, c1: int) -> float:
    return flat[(c1 - 1) * rows + (r1 - 1)]


# Exact coordinates extracted from topology_ieee14_r02.tex (bounding box 415.28 x 292.00 pt)
_IEEE14_TIKZ_BUS_COORDS: Dict[int, Tuple[float, float]] = {
    1: (44.0, 83.0),
    2: (104.0, 38.0),
    3: (231.5, 38.0),
    4: (196.5, 105.5),
    5: (119.0, 95.5),
    6: (161.5, 150.5),
    7: (279.0, 133.0),
    8: (329.0, 155.5),
    9: (276.5, 180.5),
    10: (249.0, 215.5),
    11: (194.0, 220.5),
    12: (71.5, 218.0),
    13: (121.5, 248.0),
    14: (231.5, 248.0),
}

# Exact coordinates extracted from topology_ne39_r02.tex (bounding box 415.28 x 382.78 pt)
_NE39_TIKZ_BUS_COORDS: Dict[int, Tuple[float, float]] = {
    1: (63.15, 210.57),
    2: (81.84, 231.13),
    3: (112.99, 190.64),
    4: (112.99, 162.60),
    5: (84.96, 145.78),
    6: (84.96, 84.73),
    7: (84.96, 108.40),
    8: (66.27, 128.34),
    9: (56.92, 165.72),
    10: (172.18, 92.20),
    11: (153.49, 127.09),
    12: (153.49, 152.01),
    13: (240.71, 145.78),
    14: (206.44, 158.24),
    15: (222.02, 171.95),
    16: (256.28, 195.62),
    17: (206.44, 221.79),
    18: (131.68, 210.57),
    19: (274.97, 109.65),
    20: (256.28, 71.02),
    21: (324.81, 175.06),
    22: (343.50, 154.50),
    23: (324.81, 78.50),
    24: (293.66, 137.68),
    25: (112.99, 259.17),
    26: (215.79, 256.05),
    27: (256.28, 240.48),
    28: (296.78, 259.17),
    29: (343.50, 259.17),
    30: (91.19, 302.78),
    31: (112.99, 53.58),
    32: (172.18, 53.58),
    33: (295.53, 38.00),
    34: (256.28, 38.00),
    35: (384.00, 128.34),
    36: (345.37, 38.00),
    37: (153.49, 302.78),
    38: (365.31, 224.90),
    39: (32.00, 195.62),
}

# Symmetric schematic layout for WSCC 9-bus (viewBox 1000 x 620)
_IEEE9_SVG_COORDS: Dict[int, Tuple[float, float]] = {
    1: (180.0, 480.0),
    4: (310.0, 390.0),
    5: (310.0, 230.0),
    6: (500.0, 460.0),
    7: (500.0, 170.0),
    2: (500.0, 95.0),
    8: (690.0, 230.0),
    9: (690.0, 390.0),
    3: (820.0, 480.0),
}


def _tikz_to_svg_coords(
    tikz_map: Dict[int, Tuple[float, float]],
    bbox_w: float,
    bbox_h: float,
    view_w: float = 1000.0,
    view_h: float = 640.0,
) -> Dict[int, Tuple[float, float]]:
    sx = view_w / bbox_w
    sy = view_h / bbox_h
    return {bid: (round(tx * sx, 2), round((bbox_h - ty) * sy, 2)) for bid, (tx, ty) in tikz_map.items()}


def _build_ieee118_3area_coords() -> Dict[int, Tuple[float, float]]:
    """Clean 3-area geometric cluster layout for 118-bus hybrid grid (viewBox 1280 x 760)."""
    base = _tikz_to_svg_coords(_NE39_TIKZ_BUS_COORDS, 415.28, 382.78, 410.0, 310.0)
    coords: Dict[int, Tuple[float, float]] = {}
    # Area 1: top-left, Area 2: top-right, Area 3: bottom-center, Bus 118: central EHV hub
    area_shifts = [(30.0, 28.0), (810.0, 28.0), (420.0, 415.0)]
    for a, (ox, oy) in enumerate(area_shifts):
        off = a * 39
        for bid, (bx, by) in base.items():
            coords[bid + off] = (round(bx + ox, 2), round(by + oy, 2))
    coords[118] = (640.0, 355.0)
    return coords


def _spectral_fallback_coords(bus_ids: List[int], branches: List[Dict[str, Any]]) -> Dict[int, Tuple[float, float]]:
    n = len(bus_ids)
    if n == 0:
        return {}
    if n == 1:
        return {bus_ids[0]: (500.0, 320.0)}
    idx = {bid: i for i, bid in enumerate(bus_ids)}
    lap = np.zeros((n, n), dtype=np.float64)
    for br in branches:
        u = idx.get(br["from"])
        v = idx.get(br["to"])
        if u is not None and v is not None and u != v:
            lap[u, v] = -1.0
            lap[v, u] = -1.0
    for i in range(n):
        lap[i, i] = -np.sum(lap[i]) + 1e-6
    _, vecs = np.linalg.eigh(lap)
    xs = vecs[:, min(1, n - 1)]
    ys = vecs[:, min(2, n - 1)] if n >= 3 else np.sin(np.linspace(0.0, math.pi, n))
    x_min, x_max = float(np.min(xs)), float(np.max(xs))
    y_min, y_max = float(np.min(ys)), float(np.max(ys))
    x_span = max(x_max - x_min, 1e-6)
    y_span = max(y_max - y_min, 1e-6)
    return {
        bid: (
            round(110.0 + ((float(xs[i]) - x_min) / x_span) * 780.0, 2),
            round(95.0 + ((float(ys[i]) - y_min) / y_span) * 450.0, 2),
        )
        for i, bid in enumerate(bus_ids)
    }


def parse_network_json(network_path: Path) -> Dict[str, Any]:
    """Parse network.json supporting both clean and legacy hex-float schemas."""
    raw = json.loads(network_path.read_text(encoding="utf-8"))
    if "buses" in raw and "branches" in raw:
        buses: List[Dict[str, Any]] = []
        for b in raw["buses"]:
            bt = b.get("type", 3)
            if isinstance(bt, int):
                bt_str = {1: "Slack", 2: "PV", 3: "PQ"}.get(bt, "PQ")
            else:
                bt_s = str(bt).lower()
                bt_str = "Slack" if bt_s == "slack" else ("PV" if bt_s == "pv" else "PQ")
            buses.append(
                {
                    "id": int(b["id"]),
                    "type": bt_str,
                    "v_spec_pu": float(b.get("v_spec_pu", 1.0)),
                    "angle_deg": float(b.get("angle_spec_deg", b.get("angle_deg", 0.0))),
                    "p_gen_pu": float(b.get("p_gen_pu", 0.0)),
                    "q_gen_pu": float(b.get("q_gen_pu", 0.0)),
                    "p_load_pu": float(b.get("p_load_pu", 0.0)),
                    "q_load_pu": float(b.get("q_load_pu", 0.0)),
                    "g_shunt_pu": float(b.get("g_shunt_pu", 0.0)),
                    "b_shunt_pu": float(b.get("b_shunt_pu", 0.0)),
                }
            )
        branches: List[Dict[str, Any]] = []
        for idx, br in enumerate(raw["branches"]):
            tap = float(br.get("tap_ratio", 1.0)) or 1.0
            branches.append(
                {
                    "index": idx,
                    "from": int(br["from"]),
                    "to": int(br["to"]),
                    "r_pu": float(br.get("r_pu", 0.0)),
                    "x_pu": float(br.get("x_pu", 0.0)),
                    "b_total_pu": float(br.get("b_total_pu", br.get("b_pu", 0.0))),
                    "tap_ratio": tap,
                    "shift_deg": float(br.get("shift_deg", br.get("phase_deg", 0.0))),
                    "status": int(br.get("status", 1)),
                    "is_transformer": abs(tap - 1.0) > 1e-6 or float(br.get("r_pu", 0.0)) == 0.0 and float(br.get("b_total_pu", br.get("b_pu", 0.0))) == 0.0,
                }
            )
        return {
            "case_id": raw.get("case_id", network_path.parent.name),
            "name": raw.get("name", raw.get("system_name", network_path.parent.name)),
            "base_mva": float(raw.get("base_mva", 100.0)),
            "f_base_hz": float(raw.get("f_base_hz", 60.0)),
            "v_base_kv": float(raw.get("v_base_kv", 230.0)),
            "buses": buses,
            "branches": branches,
        }

    # Legacy hex-table schema matching src/network/case_loader.cpp
    base_mva = decode_hex_or_float(raw.get("baseMVA", 100.0))
    f_base_hz = 60.0
    v_base_kv = 230.0
    meta = raw.get("meta", {})
    name = str(meta.get("system_name", raw.get("case_id", network_path.parent.name)))

    pf_case = raw.get("pf_case", {})
    if "base_values" in pf_case:
        bv = pf_case["base_values"]
        if "V_base_kV" in bv:
            v_base_kv = decode_hex_or_float(bv["V_base_kV"])
        if "frequency_Hz" in bv:
            f_base_hz = decode_hex_or_float(bv["frequency_Hz"])

    mpc = raw.get("mpc", {})
    bus_tbl = _unwrap_flat(pf_case.get("bus_data"), 12)
    line_tbl = _unwrap_flat(pf_case.get("line_data"), 7)
    mpc_br_tbl = _unwrap_flat(mpc.get("branch"), 13)

    buses = []
    if bus_tbl is not None:
        nb, bvals = bus_tbl
        for r in range(1, nb + 1):
            btype_int = int(round(_mcol(bvals, nb, r, 2)))
            buses.append(
                {
                    "id": int(round(_mcol(bvals, nb, r, 1))),
                    "type": {1: "Slack", 2: "PV", 3: "PQ"}.get(btype_int, "PQ"),
                    "v_spec_pu": _mcol(bvals, nb, r, 3),
                    "angle_deg": _mcol(bvals, nb, r, 4),
                    "p_gen_pu": _mcol(bvals, nb, r, 5),
                    "q_gen_pu": _mcol(bvals, nb, r, 6),
                    "p_load_pu": _mcol(bvals, nb, r, 7),
                    "q_load_pu": _mcol(bvals, nb, r, 8),
                    "g_shunt_pu": _mcol(bvals, nb, r, 9),
                    "b_shunt_pu": _mcol(bvals, nb, r, 10),
                }
            )
    branches = []
    if line_tbl is not None:
        nl, lvals = line_tbl
        mpc_rows = mpc_br_tbl[0] if mpc_br_tbl is not None else 0
        for k in range(1, nl + 1):
            tap = _mcol(lvals, nl, k, 6)
            shift_deg = _mcol(lvals, nl, k, 7)
            r_pu = _mcol(lvals, nl, k, 3)
            b_total = 2.0 * _mcol(lvals, nl, k, 5)
            status = (
                int(round(_mcol(mpc_br_tbl[1], mpc_rows, k, 11)))
                if (mpc_br_tbl is not None and mpc_rows == nl)
                else 1
            )
            branches.append(
                {
                    "index": k - 1,
                    "from": int(round(_mcol(lvals, nl, k, 1))),
                    "to": int(round(_mcol(lvals, nl, k, 2))),
                    "r_pu": r_pu,
                    "x_pu": _mcol(lvals, nl, k, 4),
                    "b_total_pu": b_total,
                    "tap_ratio": tap if tap != 0.0 else 1.0,
                    "shift_deg": shift_deg,
                    "status": status,
                    "is_transformer": abs((tap if tap != 0.0 else 1.0) - 1.0) > 1e-6 or (r_pu == 0.0 and b_total == 0.0),
                }
            )
    return {
        "case_id": raw.get("case_id", network_path.parent.name),
        "name": name,
        "base_mva": base_mva,
        "f_base_hz": f_base_hz,
        "v_base_kv": v_base_kv,
        "buses": buses,
        "branches": branches,
    }


def parse_devices_json(devices_path: Path) -> Dict[str, Any]:
    """Parse devices.json into clean SG and IBR descriptor lists."""
    raw = json.loads(devices_path.read_text(encoding="utf-8"))
    sgs: List[Dict[str, Any]] = []
    ibrs: List[Dict[str, Any]] = []
    for d in raw.get("devices", []):
        kind = str(d.get("kind", ""))
        if kind.startswith("sg"):
            m = d.get("machine", {})
            c = d.get("control", {})
            sgs.append(
                {
                    "index": len(sgs),
                    "id": str(d["id"]),
                    "kind": kind,
                    "bus": int(d["bus"]),
                    "online": int(d.get("online", 1)),
                    "mbase_mva": float(m.get("Mbase_MVA", d.get("Mbase_MVA", 100.0))),
                    "h_s": float(m.get("H", d.get("H", 5.0))),
                    "pmax_pu": float(c.get("Pmax_pu", 1.0)),
                    "has_excitation": "excitation" in d and bool(raw.get("excitation_enabled", True)),
                }
            )
        elif kind == "ibr_dual":
            rating = d.get("rating_MVA")
            if rating is None:
                pmax_mw = d.get("post_trip", {}).get("pmax_MW")
                rating = float(pmax_mw) if pmax_mw is not None else 100.0
            ibrs.append(
                {
                    "index": len(ibrs),
                    "id": str(d["id"]),
                    "kind": kind,
                    "bus": int(d["bus"]),
                    "initial_mode": str(d.get("initial_mode", "GFL")),
                    "online": int(d.get("online", 1)),
                    "rating_mva": float(rating),
                    "rating_rule": str(d.get("rating_rule", "explicit")),
                }
            )
    return {
        "system_base_mva": float(raw.get("system_base_MVA", 100.0)),
        "f_base_hz": float(raw.get("f_base_Hz", 60.0)),
        "excitation_enabled": bool(raw.get("excitation_enabled", True)),
        "sgs": sgs,
        "ibrs": ibrs,
    }


def get_case_topology(case_id: str) -> Dict[str, Any]:
    """Return full topology + devices + normalized [1000 x 640] schematic coordinates."""
    case_dir = REPO_ROOT / "cases" / case_id
    if not (case_dir / "network.json").exists():
        raise FileNotFoundError(f"Case not found: {case_id}")
    net = parse_network_json(case_dir / "network.json")
    devs = parse_devices_json(case_dir / "devices.json")

    bus_ids = [b["id"] for b in net["buses"]]
    if set(bus_ids) == set(_IEEE14_TIKZ_BUS_COORDS.keys()) and len(bus_ids) == 14:
        coord_map = _tikz_to_svg_coords(_IEEE14_TIKZ_BUS_COORDS, 415.28, 292.0)
        view_box = {"width": 1000.0, "height": 640.0}
    elif set(bus_ids) == set(_NE39_TIKZ_BUS_COORDS.keys()) and len(bus_ids) == 39:
        coord_map = _tikz_to_svg_coords(_NE39_TIKZ_BUS_COORDS, 415.28, 382.78, 1000.0, 680.0)
        view_box = {"width": 1000.0, "height": 680.0}
    elif set(bus_ids) == set(_IEEE9_SVG_COORDS.keys()) and len(bus_ids) == 9:
        coord_map = dict(_IEEE9_SVG_COORDS)
        view_box = {"width": 1000.0, "height": 580.0}
    elif len(bus_ids) == 118 and max(bus_ids) == 118 and min(bus_ids) == 1:
        coord_map = _build_ieee118_3area_coords()
        view_box = {"width": 1200.0, "height": 760.0}
    else:
        coord_map = _spectral_fallback_coords(bus_ids, net["branches"])
        view_box = {"width": 1000.0, "height": 640.0}

    for b in net["buses"]:
        x, y = coord_map.get(b["id"], (500.0, 320.0))
        b["x"] = x
        b["y"] = y

    return {
        **net,
        **devs,
        "view_box": view_box,
    }


def list_cases() -> List[Dict[str, Any]]:
    cases_dir = REPO_ROOT / "cases"
    out: List[Dict[str, Any]] = []
    if not cases_dir.exists():
        return out
    for sub in sorted(cases_dir.iterdir()):
        if not sub.is_dir() or sub.name == "presets":
            continue
        net_p = sub / "network.json"
        dev_p = sub / "devices.json"
        if not (net_p.exists() and dev_p.exists()):
            continue
        net = parse_network_json(net_p)
        devs = parse_devices_json(dev_p)
        out.append(
            {
                "case_id": sub.name,
                "name": net["name"],
                "n_bus": len(net["buses"]),
                "n_branch": len(net["branches"]),
                "n_sg": len(devs["sgs"]),
                "n_ibr": len(devs["ibrs"]),
                "base_mva": net["base_mva"],
                "f_base_hz": net["f_base_hz"],
            }
        )
    return out


def list_studies() -> List[Dict[str, Any]]:
    studies_dir = REPO_ROOT / "studies"
    out: List[Dict[str, Any]] = []
    if not studies_dir.exists():
        return out
    for p in sorted(studies_dir.glob("*.json")):
        try:
            raw = json.loads(p.read_text(encoding="utf-8"))
        except Exception:
            continue
        out.append(
            {
                "filename": p.name,
                "study_id": raw.get("study_id", p.stem),
                "case_dir": raw.get("case_dir", ""),
                "case_id": Path(raw.get("case_dir", "")).name,
                "pf_method": raw.get("pf", {}).get("method", "newton_raphson"),
                "integrator": raw.get("solver", {}).get("integrator", "trapezoidal"),
                "dt_s": raw.get("solver", {}).get("dt_s", 0.0005),
                "t_end_s": raw.get("solver", {}).get("t_end_s", raw.get("ratio_study", {}).get("observe_s", 20.0)),
                "method_name": raw.get("method", {}).get("name", "adaptive_restoration"),
                "is_ratio_study": "ratio_study" in raw and "t_end_s" not in raw.get("solver", {}),
                "config": raw,
            }
        )
    return out


def list_runs() -> List[Dict[str, Any]]:
    runs_dir = REPO_ROOT / "runs"
    out: List[Dict[str, Any]] = []
    if not runs_dir.exists():
        return out

    seen: set[Path] = set()
    candidates = sorted(
        list(runs_dir.rglob("traj_stage2.csv")) + list(runs_dir.rglob("gfm_gfl_ratio_results.json"))
    )
    for marker in candidates:
        rdir = marker.parent
        if any(part.startswith("_") for part in rdir.relative_to(runs_dir).parts):
            continue
        if rdir in seen:
            continue
        seen.add(rdir)
        rel = rdir.relative_to(runs_dir).as_posix()
        has_traj = (rdir / "traj_stage2.csv").exists()
        has_ratio = (rdir / "gfm_gfl_ratio_results.json").exists()
        failure = None
        if (rdir / "solver_failure.json").exists():
            try:
                failure = json.loads((rdir / "solver_failure.json").read_text(encoding="utf-8"))
            except Exception:
                failure = None
        mode_meta: Dict[str, Any] = {}
        if (rdir / "mode_events.json").exists():
            try:
                mode_meta = json.loads((rdir / "mode_events.json").read_text(encoding="utf-8"))
            except Exception:
                mode_meta = {}
        out.append(
            {
                "run_id": rel,
                "name": rdir.name,
                "kind": "trajectory" if has_traj else "ratio",
                "has_traj": has_traj,
                "has_ratio": has_ratio,
                "method": mode_meta.get("method"),
                "integrator": mode_meta.get("integrator"),
                "converged": mode_meta.get("converged"),
                "n_mode_events": mode_meta.get("n_events"),
                "solver_failure": failure,
            }
        )
    return out
