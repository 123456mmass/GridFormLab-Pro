"""MATPOWER (.m), CSV, and interactive Web GUI case importer & validator (stdlib + NumPy only)."""

from __future__ import annotations

import csv
import io
import json
import re
import tempfile
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from backend import REPO_ROOT
from gfl_hybrid.session import HybridSession, solve_pf


LOCKED_BASELINE_CASES = frozenset(
    {"ieee9_hybrid", "ieee14_1sg4ibr", "ne39_5sg5ibr", "ne39_1sg9ibr"}
)
_SAFE_CASE_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_\-]{0,63}$")
_FORBIDDEN_RE = re.compile("ee" + "con" + "49", re.IGNORECASE)


def _strip_matlab_comments(text: str) -> str:
    out_lines: List[str] = []
    for raw in text.splitlines():
        line = re.sub(r"%.*$", "", raw).rstrip()
        if line.endswith("..."):
            line = line[:-3] + " "
        out_lines.append(line)
    return "\n".join(out_lines)


def _extract_matlab_matrix(cleaned: str, var_name: str) -> List[List[float]]:
    pattern = re.compile(
        rf"(?:\bmpc\.)?{re.escape(var_name)}\s*=\s*\[(.*?)\]\s*;?",
        re.DOTALL,
    )
    m = pattern.search(cleaned)
    if not m:
        return []
    body = m.group(1)
    rows: List[List[float]] = []
    for raw_row in re.split(r"[;\n]+", body):
        s = raw_row.strip()
        if not s:
            continue
        tokens = [tok for tok in re.split(r"[\s,]+", s) if tok]
        if not tokens:
            continue
        rows.append([float(tok) for tok in tokens])
    return rows


def parse_matpower_m(text: str, case_name: str = "") -> Dict[str, Any]:
    """Parse a standard MATPOWER case (.m) string into Hybrid case JSON preview."""
    cleaned = _strip_matlab_comments(text)
    m_base = re.search(r"(?:\bmpc\.)?baseMVA\s*=\s*([0-9eE.+\-]+)", cleaned)
    base_mva = float(m_base.group(1)) if m_base else 100.0

    bus_rows = _extract_matlab_matrix(cleaned, "bus")
    gen_rows = _extract_matlab_matrix(cleaned, "gen")
    branch_rows = _extract_matlab_matrix(cleaned, "branch")
    if not bus_rows or not branch_rows:
        raise ValueError("ไม่พบ mpc.bus หรือ mpc.branch ในไฟล์ MATPOWER .m")

    m_fn = re.search(r"function\s+mpc\s*=\s*([A-Za-z0-9_]+)", cleaned)
    inferred_id = re.sub(r"[^A-Za-z0-9_\-]", "_", (case_name or (m_fn.group(1) if m_fn else "matpower_case")))

    v_base_kv = 230.0
    buses: List[Dict[str, Any]] = []
    bus_by_id: Dict[int, Dict[str, Any]] = {}
    for row in bus_rows:
        if len(row) < 9:
            raise ValueError("แถว mpc.bus มีคอลัมน์น้อยกว่า 9 คอลัมน์")
        bid = int(round(row[0]))
        bt_int = int(round(row[1]))
        btype = {3: "Slack", 2: "PV", 1: "PQ"}.get(bt_int, "PQ")
        if len(row) >= 10 and row[9] > 0:
            v_base_kv = float(row[9])
        bobj = {
            "id": bid,
            "type": btype,
            "v_spec_pu": float(row[7]) if row[7] > 0 else 1.0,
            "angle_deg": float(row[8]),
            "angle_spec_deg": float(row[8]),
            "p_gen_pu": 0.0,
            "q_gen_pu": 0.0,
            "p_load_pu": float(row[2]) / base_mva,
            "q_load_pu": float(row[3]) / base_mva,
            "g_shunt_pu": float(row[4]) / base_mva,
            "b_shunt_pu": float(row[5]) / base_mva,
        }
        buses.append(bobj)
        bus_by_id[bid] = bobj

    sgs: List[Dict[str, Any]] = []
    ibrs: List[Dict[str, Any]] = []
    for gi, grow in enumerate(gen_rows):
        if len(grow) < 6:
            continue
        status = int(round(grow[7])) if len(grow) >= 8 else 1
        if status <= 0:
            continue
        bid = int(round(grow[0]))
        pg_mw = float(grow[1])
        qg_mvar = float(grow[2])
        vg = float(grow[5]) if grow[5] > 0 else 1.0
        mbase = float(grow[6]) if len(grow) >= 7 and grow[6] > 0 else base_mva
        if bid in bus_by_id:
            bus_by_id[bid]["p_gen_pu"] += pg_mw / base_mva
            bus_by_id[bid]["q_gen_pu"] += qg_mvar / base_mva
            if bus_by_id[bid]["type"] in ("Slack", "PV"):
                bus_by_id[bid]["v_spec_pu"] = vg

        is_slack = bus_by_id.get(bid, {}).get("type") == "Slack"
        if is_slack or len(sgs) == 0:
            sgs.append(
                {
                    "id": f"SG{bid}" if not any(s["bus"] == bid for s in sgs) else f"SG{bid}_{gi + 1}",
                    "kind": "sg_kundur6",
                    "bus": bid,
                    "online": 1,
                    "mbase_mva": max(mbase, abs(pg_mw) * 1.35, 100.0),
                    "h_s": 5.0,
                    "pmax_pu": 1.25,
                    "has_excitation": True,
                }
            )
        else:
            ibrs.append(
                {
                    "id": f"IBR{bid}" if not any(r["bus"] == bid for r in ibrs) else f"IBR{bid}_{gi + 1}",
                    "kind": "ibr_dual",
                    "bus": bid,
                    "initial_mode": "GFL",
                    "online": 1,
                    "rating_mva": max(mbase, abs(pg_mw) * 1.25, 100.0),
                    "rating_rule": "explicit",
                }
            )

    branches: List[Dict[str, Any]] = []
    for k, brow in enumerate(branch_rows):
        if len(brow) < 5:
            raise ValueError("แถว mpc.branch มีคอลัมน์น้อยกว่า 5 คอลัมน์")
        tap = float(brow[8]) if len(brow) >= 9 and brow[8] != 0 else 1.0
        shift = float(brow[9]) if len(brow) >= 10 else 0.0
        st = int(round(brow[10])) if len(brow) >= 11 else 1
        branches.append(
            {
                "index": k,
                "from": int(round(brow[0])),
                "to": int(round(brow[1])),
                "r_pu": float(brow[2]),
                "x_pu": float(brow[3]),
                "b_total_pu": float(brow[4]),
                "tap_ratio": tap,
                "shift_deg": shift,
                "status": st,
                "is_transformer": abs(tap - 1.0) > 1e-6 or (float(brow[2]) == 0.0 and float(brow[4]) == 0.0),
            }
        )

    return {
        "case_id": inferred_id,
        "name": f"Imported MATPOWER ({inferred_id})",
        "base_mva": base_mva,
        "f_base_hz": 60.0,
        "v_base_kv": v_base_kv,
        "buses": buses,
        "branches": branches,
        "sgs": sgs,
        "ibrs": ibrs,
    }


def _pick(row: Dict[str, str], keys: Tuple[str, ...], default: float = 0.0) -> float:
    lower_map = {k.strip().lower(): v for k, v in row.items() if k is not None}
    for k in keys:
        if k.lower() in lower_map and str(lower_map[k.lower()]).strip() != "":
            return float(lower_map[k.lower()])
    return default


def _pick_str(row: Dict[str, str], keys: Tuple[str, ...], default: str = "") -> str:
    lower_map = {k.strip().lower(): v for k, v in row.items() if k is not None}
    for k in keys:
        if k.lower() in lower_map and str(lower_map[k.lower()]).strip() != "":
            return str(lower_map[k.lower()]).strip()
    return default


def parse_csv_case(
    buses_csv: str,
    branches_csv: str,
    devices_csv: str = "",
    *,
    case_id: str = "custom_csv_case",
    base_mva: float = 100.0,
    f_base_hz: float = 60.0,
) -> Dict[str, Any]:
    """Parse Buses CSV, Branches CSV, and optional Devices CSV into Hybrid case preview."""
    bus_reader = csv.DictReader(io.StringIO(buses_csv.strip()))
    buses: List[Dict[str, Any]] = []
    for row in bus_reader:
        bt_raw = _pick_str(row, ("type", "bus_type"), "PQ").lower()
        bt = "Slack" if bt_raw in ("slack", "3") else ("PV" if bt_raw in ("pv", "2") else "PQ")
        buses.append(
            {
                "id": int(round(_pick(row, ("id", "bus", "bus_id"), len(buses) + 1))),
                "type": bt,
                "v_spec_pu": _pick(row, ("v_spec_pu", "vm", "v_pu"), 1.0),
                "angle_deg": _pick(row, ("angle_spec_deg", "va", "angle_deg"), 0.0),
                "angle_spec_deg": _pick(row, ("angle_spec_deg", "va", "angle_deg"), 0.0),
                "p_gen_pu": _pick(row, ("p_gen_pu", "p_gen", "pg_pu"), 0.0),
                "q_gen_pu": _pick(row, ("q_gen_pu", "q_gen", "qg_pu"), 0.0),
                "p_load_pu": _pick(row, ("p_load_pu", "p_load", "pl_pu"), 0.0),
                "q_load_pu": _pick(row, ("q_load_pu", "q_load", "ql_pu"), 0.0),
                "g_shunt_pu": _pick(row, ("g_shunt_pu", "gs"), 0.0),
                "b_shunt_pu": _pick(row, ("b_shunt_pu", "bs"), 0.0),
            }
        )
    if not buses:
        raise ValueError("CSV บัสว่างเปล่าหรือไม่พบคอลัมน์ id")

    br_reader = csv.DictReader(io.StringIO(branches_csv.strip()))
    branches: List[Dict[str, Any]] = []
    for idx, row in enumerate(br_reader):
        tap = _pick(row, ("tap_ratio", "tap"), 1.0) or 1.0
        r_pu = _pick(row, ("r_pu", "r"), 0.01)
        x_pu = _pick(row, ("x_pu", "x"), 0.1)
        b_tot = _pick(row, ("b_total_pu", "b_pu", "b"), 0.0)
        branches.append(
            {
                "index": idx,
                "from": int(round(_pick(row, ("from", "fbus", "from_bus")))),
                "to": int(round(_pick(row, ("to", "tbus", "to_bus")))),
                "r_pu": r_pu,
                "x_pu": x_pu,
                "b_total_pu": b_tot,
                "tap_ratio": tap,
                "shift_deg": _pick(row, ("shift_deg", "shift"), 0.0),
                "status": int(round(_pick(row, ("status",), 1))),
                "is_transformer": abs(tap - 1.0) > 1e-6 or (r_pu == 0.0 and b_tot == 0.0),
            }
        )
    if not branches:
        raise ValueError("CSV สายส่งว่างเปล่าหรือไม่พบคอลัมน์ from/to")

    sgs: List[Dict[str, Any]] = []
    ibrs: List[Dict[str, Any]] = []
    if devices_csv.strip():
        dev_reader = csv.DictReader(io.StringIO(devices_csv.strip()))
        for row in dev_reader:
            kind = _pick_str(row, ("kind", "type"), "sg_kundur6").lower()
            bus_id = int(round(_pick(row, ("bus", "bus_id"), 1)))
            dev_id = _pick_str(row, ("id", "device_id"), f"DEV{bus_id}")
            if kind.startswith("sg"):
                sgs.append(
                    {
                        "id": dev_id,
                        "kind": "sg_classical" if "classical" in kind else "sg_kundur6",
                        "bus": bus_id,
                        "online": int(round(_pick(row, ("online",), 1))),
                        "mbase_mva": _pick(row, ("mbase_mva", "rating_mva"), 200.0),
                        "h_s": _pick(row, ("h_s", "h"), 5.0),
                        "pmax_pu": _pick(row, ("pmax_pu",), 1.25),
                        "has_excitation": True,
                    }
                )
            else:
                ibrs.append(
                    {
                        "id": dev_id,
                        "kind": "ibr_dual",
                        "bus": bus_id,
                        "initial_mode": _pick_str(row, ("initial_mode", "mode"), "GFL").upper(),
                        "online": int(round(_pick(row, ("online",), 1))),
                        "rating_mva": _pick(row, ("rating_mva", "mbase_mva"), 100.0),
                        "rating_rule": "explicit",
                    }
                )
    else:
        for b in buses:
            if b["type"] in ("Slack", "PV"):
                if b["type"] == "Slack" or len(sgs) == 0:
                    sgs.append(
                        {
                            "id": f"SG{b['id']}",
                            "kind": "sg_kundur6",
                            "bus": b["id"],
                            "online": 1,
                            "mbase_mva": max(200.0, abs(b["p_gen_pu"]) * base_mva * 1.4),
                            "h_s": 5.0,
                            "pmax_pu": 1.25,
                            "has_excitation": True,
                        }
                    )
                else:
                    ibrs.append(
                        {
                            "id": f"IBR{b['id']}",
                            "kind": "ibr_dual",
                            "bus": b["id"],
                            "initial_mode": "GFL",
                            "online": 1,
                            "rating_mva": max(100.0, abs(b["p_gen_pu"]) * base_mva * 1.3),
                            "rating_rule": "explicit",
                        }
                    )

    return {
        "case_id": case_id,
        "name": f"CSV Case ({case_id})",
        "base_mva": float(base_mva),
        "f_base_hz": float(f_base_hz),
        "v_base_kv": 230.0,
        "buses": buses,
        "branches": branches,
        "sgs": sgs,
        "ibrs": ibrs,
    }


def get_import_templates() -> Dict[str, Any]:
    matpower_sample = """function mpc = case3_hybrid_demo
%% MATPOWER 3-Bus Sample (Editable)
mpc.version = '2';
mpc.baseMVA = 100;
mpc.bus = [
  1  3  0    0   0  0  1  1.04  0   230  1  1.1  0.9;
  2  2  40   15  0  0  1  1.02  0   230  1  1.1  0.9;
  3  1  130  45  0  0  1  1.00  0   230  1  1.1  0.9;
];
mpc.gen = [
  1  100  0   300 -300  1.04  250  1  250  0;
  2  75   10  150 -150  1.02  150  1  150  0;
];
mpc.branch = [
  1  2  0.010  0.060  0.08  250 250 250 1.0  0  1;
  2  3  0.015  0.085  0.10  250 250 250 1.0  0  1;
  1  3  0.012  0.075  0.09  250 250 250 1.0  0  1;
];
"""
    buses_csv = "\n".join(
        [
            "id,type,v_spec_pu,angle_spec_deg,p_gen_pu,q_gen_pu,p_load_pu,q_load_pu,g_shunt_pu,b_shunt_pu",
            "1,Slack,1.04,0.0,0.0,0.0,0.0,0.0,0.0,0.0",
            "2,PV,1.025,0.0,0.85,0.0,0.40,0.15,0.0,0.0",
            "3,PQ,1.00,0.0,0.0,0.0,1.25,0.45,0.0,0.0",
        ]
    )
    branches_csv = "\n".join(
        [
            "from,to,r_pu,x_pu,b_total_pu,tap_ratio,shift_deg,status",
            "1,2,0.010,0.060,0.08,1.0,0.0,1",
            "2,3,0.015,0.085,0.10,1.0,0.0,1",
            "1,3,0.012,0.075,0.09,1.0,0.0,1",
        ]
    )
    devices_csv = "\n".join(
        [
            "id,kind,bus,online,mbase_mva,h_s,initial_mode,rating_mva",
            "SG1,sg_kundur6,1,1,250,5.0,,",
            "IBR2,ibr_dual,2,1,,,GFL,150",
        ]
    )
    return {
        "matpower_sample": matpower_sample,
        "buses_csv": buses_csv,
        "branches_csv": branches_csv,
        "devices_csv": devices_csv,
    }


def _load_sg_preset() -> Dict[str, Any]:
    preset_path = REPO_ROOT / "cases" / "presets" / "sg_kundur6_base.json"
    if preset_path.exists():
        return json.loads(preset_path.read_text(encoding="utf-8"))
    return {
        "machine": {
            "Mbase_MVA": 250.0, "Vbase_kV": 230.0, "fbase_Hz": 60.0,
            "H": 5.0, "D": 0.0, "Ra": 0.0025, "Xl": 0.045,
            "Lad": 1.66, "Lfd": 0.165, "L1d": 0.12, "Rfd": 0.0006, "R1d": 0.02,
            "Laq": 1.61, "L1q": 0.725, "L2q": 0.09, "R1q": 0.006, "R2q": 0.03, "Ladu": 1.66,
        },
        "control": {
            "no_load_loss_pu": 0.01, "Pmax_pu": 1.25, "Tsv_s": 0.2, "Tch_s": 0.5,
            "Komega": 20.0, "Ktheta": 0.05, "K_online_droop": 20.0,
            "pll_Kp_rad_s": 20.0, "pll_Ki_rad_s2": 200.0,
            "pll_phase_limit_rad": 1.5707963267948966, "pll_frequency_limit_pu": 0.1,
            "omega_min_pu": 0.2, "trim_owner": "external", "agc_Ki": 0.0, "agc_max_trim": 0.0,
        },
        "excitation": {
            "Kp_goc": 4.4, "Ki_goc_per_s": 1.5, "Ta_s": 0.05, "Tt_s": 0.05,
            "Emin_pu": 0.0, "Emax_factor": 2.0, "rate_factor_per_s": 1.0,
        },
    }


def build_clean_case_files(case_spec: Dict[str, Any]) -> Tuple[Dict[str, Any], Dict[str, Any]]:
    """Build clean declarative network.json and devices.json dictionaries from a UI case spec."""
    base_mva = float(case_spec.get("base_mva", 100.0))
    f_base_hz = float(case_spec.get("f_base_hz", 60.0))
    v_base_kv = float(case_spec.get("v_base_kv", 230.0))
    case_id = str(case_spec.get("case_id", "custom_case"))
    name = str(case_spec.get("name", case_id))

    buses_out = []
    for b in case_spec.get("buses", []):
        bt = str(b.get("type", "PQ")).lower()
        buses_out.append(
            {
                "id": int(b["id"]),
                "type": "slack" if bt == "slack" else ("PV" if bt == "pv" else "PQ"),
                "v_spec_pu": float(b.get("v_spec_pu", 1.0)),
                "angle_spec_deg": float(b.get("angle_spec_deg", b.get("angle_deg", 0.0))),
                "p_gen_pu": float(b.get("p_gen_pu", 0.0)),
                "q_gen_pu": float(b.get("q_gen_pu", 0.0)),
                "p_load_pu": float(b.get("p_load_pu", 0.0)),
                "q_load_pu": float(b.get("q_load_pu", 0.0)),
                "g_shunt_pu": float(b.get("g_shunt_pu", 0.0)),
                "b_shunt_pu": float(b.get("b_shunt_pu", 0.0)),
            }
        )

    branches_out = []
    for br in case_spec.get("branches", []):
        branches_out.append(
            {
                "from": int(br["from"]),
                "to": int(br["to"]),
                "r_pu": float(br.get("r_pu", 0.0)),
                "x_pu": float(br.get("x_pu", 0.1)),
                "b_total_pu": float(br.get("b_total_pu", br.get("b_pu", 0.0))),
                "tap_ratio": float(br.get("tap_ratio", 1.0)) or 1.0,
                "shift_deg": float(br.get("shift_deg", 0.0)),
                "status": int(br.get("status", 1)),
            }
        )

    net_json = {
        "schema_version": 1,
        "case_id": case_id,
        "name": name,
        "base_mva": base_mva,
        "f_base_hz": f_base_hz,
        "v_base_kv": v_base_kv,
        "buses": buses_out,
        "branches": branches_out,
    }

    # Preserve existing full machine params if cloning from an existing case, else use preset
    existing_dev_map: Dict[str, Dict[str, Any]] = {}
    src_case_id = str(case_spec.get("source_case_id") or case_id)
    src_dev_path = REPO_ROOT / "cases" / src_case_id / "devices.json"
    if src_dev_path.exists():
        try:
            old_raw = json.loads(src_dev_path.read_text(encoding="utf-8"))
            for item in old_raw.get("devices", []):
                existing_dev_map[str(item.get("id"))] = item
        except Exception:
            existing_dev_map = {}

    sg_preset = _load_sg_preset()
    devices_out: List[Dict[str, Any]] = []

    for sg in case_spec.get("sgs", []):
        dev_id = str(sg["id"])
        kind = str(sg.get("kind", "sg_kundur6"))
        base_entry = dict(existing_dev_map.get(dev_id, {}))
        if kind == "sg_classical":
            devices_out.append(
                {
                    "id": dev_id,
                    "kind": "sg_classical",
                    "bus": int(sg["bus"]),
                    "online": int(sg.get("online", 1)),
                    "H": float(sg.get("h_s", 5.0)),
                    "D": 2.0,
                    "Xd_p": 0.20,
                    "Mbase_MVA": float(sg.get("mbase_mva", 100.0)),
                }
            )
        else:
            machine = dict(base_entry.get("machine") or sg_preset["machine"])
            machine["Mbase_MVA"] = float(sg.get("mbase_mva", machine.get("Mbase_MVA", 250.0)))
            if "Vbase_kV" not in machine:
                machine["Vbase_kV"] = v_base_kv
            machine["fbase_Hz"] = f_base_hz
            machine["H"] = float(sg.get("h_s", machine.get("H", 5.0)))

            control = dict(base_entry.get("control") or sg_preset["control"])
            control["Pmax_pu"] = float(sg.get("pmax_pu", control.get("Pmax_pu", 1.25)))

            sys_vbase_kv = float(base_entry.get("system_voltage_base_kV", machine.get("Vbase_kV", v_base_kv)))
            entry: Dict[str, Any] = {
                "id": dev_id,
                "kind": "sg_kundur6",
                "bus": int(sg["bus"]),
                "online": int(sg.get("online", 1)),
                "system_base_MVA": base_mva,
                "system_voltage_base_kV": sys_vbase_kv,
                "machine": machine,
                "control": control,
            }
            if sg.get("has_excitation", True):
                entry["excitation"] = dict(base_entry.get("excitation") or sg_preset["excitation"])
            devices_out.append(entry)

    for ibr in case_spec.get("ibrs", []):
        dev_id = str(ibr["id"])
        base_entry = dict(existing_dev_map.get(dev_id, {}))
        user_rating = float(ibr.get("rating_mva", 100.0))
        use_design_rule = (
            base_entry.get("rating_rule") == "design_n1"
            and abs(user_rating - 100.0) < 1e-6
        )
        ibr_out: Dict[str, Any] = {
            "id": dev_id,
            "kind": "ibr_dual",
            "bus": int(ibr["bus"]),
            "initial_mode": str(ibr.get("initial_mode", "GFL")),
            "online": int(ibr.get("online", 1)),
            "post_trip": base_entry.get(
                "post_trip",
                {"rule": "rating_proportional", "incremental": True},
            ),
        }
        if use_design_rule:
            ibr_out["rating_rule"] = "design_n1"
            for fk in ("design_peak_factor", "design_loss_margin", "design_seed_target"):
                if fk in base_entry:
                    ibr_out[fk] = base_entry[fk]
        else:
            ibr_out["rating_rule"] = "explicit"
            ibr_out["rating_MVA"] = user_rating
        devices_out.append(ibr_out)

    dev_json = {
        "schema_version": 1,
        "system_base_MVA": base_mva,
        "f_base_Hz": f_base_hz,
        "excitation_enabled": True,
        "excitation_mode": "governed",
        "devices": devices_out,
    }
    return net_json, dev_json


def save_custom_case_sync(case_spec: Dict[str, Any], allow_update_custom: bool = False) -> Dict[str, Any]:
    """Validate and persist a custom declarative case under cases/<case_id>/ (never overwrites baseline cases)."""
    raw_txt = json.dumps(case_spec)
    if _FORBIDDEN_RE.search(raw_txt):
        raise ValueError("Forbidden identifier detected.")

    case_id = str(case_spec.get("case_id", "")).strip()
    if not _SAFE_CASE_ID_RE.match(case_id):
        raise ValueError("ชื่อ Case ID ต้องขึ้นต้นด้วยตัวอักษร/ตัวเลข และใช้ได้เฉพาะ A-Z, 0-9, _, - (ไม่เกิน 64 ตัว)")
    if case_id in LOCKED_BASELINE_CASES:
        raise ValueError(f"ไม่สามารถเขียนทับเคสมาตรฐาน '{case_id}' ได้ กรุณาตั้งชื่อเป็นเคสใหม่ (เช่น {case_id}_custom)")

    net_json, dev_json = build_clean_case_files(case_spec)
    case_dir = REPO_ROOT / "cases" / case_id
    if case_dir.exists() and not allow_update_custom:
        raise FileExistsError(f"มีเคส '{case_id}' อยู่แล้ว กรุณาเปลี่ยนชื่อ Case ID ใหม่หรือเปิดโหมดอัปเดตเคส")

    case_dir.mkdir(parents=True, exist_ok=True)
    net_path = case_dir / "network.json"
    dev_path = case_dir / "devices.json"
    net_path.write_text(json.dumps(net_json, indent=2), encoding="utf-8")
    dev_path.write_text(json.dumps(dev_json, indent=2), encoding="utf-8")

    pf_res = solve_pf(net_path, method="damped_newton", tol=1e-12, exact_jacobian=True)
    pf_conv = bool(pf_res.get("converged", False))

    # Auto-check SG power headroom & verify HybridSession equilibrium initialization so saved cases run cleanly
    sim_ready = False
    sim_error: Optional[str] = None
    if pf_conv:
        # Ensure Kundur6 SG Pmax_pu has headroom above net case load if user increased loads
        tot_load_pu = sum(max(0.0, float(b.get("p_load_pu", 0.0))) for b in net_json["buses"])
        bus_pgen = {int(b["id"]): float(b.get("p_gen_pu", 0.0)) for b in net_json["buses"]}
        bus_qgen = {int(b["id"]): float(b.get("q_gen_pu", 0.0)) for b in net_json["buses"]}
        bus_type = {int(b["id"]): str(b.get("type", "PQ")).lower() for b in net_json["buses"]}
        non_slack_pgen = sum(
            float(b.get("p_gen_pu", 0.0)) for b in net_json["buses"] if str(b.get("type", "")).lower() != "slack"
        )
        est_slack_pu = max(0.2, tot_load_pu - non_slack_pgen)
        dev_changed = False
        base_mva = float(net_json.get("base_mva", 100.0))
        for d in dev_json["devices"]:
            if d.get("kind") == "sg_kundur6":
                bid = int(d["bus"])
                est_p_sys = est_slack_pu if bus_type.get(bid) == "slack" else max(0.0, bus_pgen.get(bid, 0.0))
                mbase = max(1.0, float(d["machine"].get("Mbase_MVA", 100.0)))
                est_p_mach = est_p_sys * (base_mva / mbase)
                cur_pmax = float(d["control"].get("Pmax_pu", 1.25))
                if est_p_mach * 1.25 > cur_pmax:
                    d["control"]["Pmax_pu"] = round(max(1.25, est_p_mach * 1.35), 4)
                    dev_changed = True
            elif d.get("kind") == "ibr_dual" and d.get("rating_rule") == "explicit":
                bid = int(d["bus"])
                s_gen_mva = ((bus_pgen.get(bid, 0.0) ** 2 + bus_qgen.get(bid, 0.0) ** 2) ** 0.5) * base_mva
                cur_rat = float(d.get("rating_MVA", 100.0))
                if s_gen_mva * 1.30 > cur_rat:
                    d["rating_MVA"] = round(max(cur_rat, s_gen_mva * 1.35), 2)
                    dev_changed = True
        if dev_changed:
            dev_path.write_text(json.dumps(dev_json, indent=2), encoding="utf-8")

        try:
            with tempfile.TemporaryDirectory(prefix="gfl_validate_") as tmp_dir:
                tmp_p = Path(tmp_dir)
                val_study = tmp_p / "validate.json"
                val_study.write_text(
                    json.dumps(
                        {
                            "schema_version": 1,
                            "study_id": f"{case_id}_validate",
                            "case_dir": f"cases/{case_id}",
                            "pf": {"method": "newton_raphson", "tol": 1e-12, "exact_jacobian": True},
                            "solver": {"integrator": "trapezoidal", "dt_s": 0.001, "t_end_s": 0.01},
                            "method": {"name": "fixed"},
                            "events": [],
                        }
                    ),
                    encoding="utf-8",
                )
                with HybridSession(case_dir, val_study, tmp_p) as sess:
                    sess.step(0.0)
                    sim_ready = not sess.halted
        except Exception as exc:
            sim_ready = False
            sim_error = str(exc)

    return {
        "case_id": case_id,
        "pf_converged": pf_conv,
        "pf_iterations": int(pf_res.get("iterations", 0)),
        "pf_mismatch": float(pf_res.get("max_mismatch", 0.0)),
        "sim_ready": sim_ready,
        "sim_error": sim_error,
    }
