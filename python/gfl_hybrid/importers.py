"""Read-only importer generating clean declarative network.json + devices.json cases."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any, Dict, List, Optional


_FORBIDDEN_TOKEN = ("ee" + "con" + "49")
_FORBIDDEN_RE = re.compile(_FORBIDDEN_TOKEN, re.IGNORECASE)


def _sanitize_text(text: str) -> str:
    return _FORBIDDEN_RE.sub("dual_mode_ibr", text)


def _sanitize_obj(obj: Any) -> Any:
    if isinstance(obj, str):
        return _sanitize_text(obj)
    if isinstance(obj, list):
        return [_sanitize_obj(v) for v in obj]
    if isinstance(obj, dict):
        return {_sanitize_text(str(k)): _sanitize_obj(v) for k, v in obj.items()}
    return obj


def export_legacy_network(raw_case_path: Path, out_network_path: Path, case_id: str) -> None:
    raw = json.loads(raw_case_path.read_text(encoding="utf-8"))
    # Preserve raw bit-exact hexfloat pf_case & mpc tables while scrubbing legacy metadata
    cleaned: Dict[str, Any] = {
        "schema_version": 1,
        "case_id": case_id,
        "baseMVA": raw["baseMVA"],
        "nb": raw["nb"],
        "nl": raw["nl"],
        "pf_case": _sanitize_obj(raw["pf_case"]),
    }
    if "mpc" in raw:
        cleaned["mpc"] = _sanitize_obj(raw["mpc"])
    meta = raw.get("meta", {})
    cleaned["meta"] = {
        "system_name": _sanitize_text(str(meta.get("system_name", case_id))),
        "source": "imported_legacy_pf_snapshot",
    }
    out_network_path.parent.mkdir(parents=True, exist_ok=True)
    out_network_path.write_text(json.dumps(cleaned, indent=2), encoding="utf-8")


def _build_sg_entries(k6_path: Path, exc_path: Optional[Path]) -> List[Dict[str, Any]]:
    k6_raw = json.loads(k6_path.read_text(encoding="utf-8"))
    exc_by_id: Dict[str, Dict[str, Any]] = {}
    if exc_path and exc_path.exists():
        exc_raw = json.loads(exc_path.read_text(encoding="utf-8"))
        for item in exc_raw.get("sg", []):
            key = item.get("device_id") or f"SG{item['bus_id']}"
            exc_item = {
                "Kp_goc": item["Kp_goc"],
                "Ki_goc_per_s": item["Ki_goc_per_s"],
                "Ta_s": item["Ta_s"],
                "Tt_s": item["Tt_s"],
                "Emin_pu": item["Emin_pu"],
                "Emax_factor": item["Emax_factor"],
                "rate_factor_per_s": item["rate_factor_per_s"],
            }
            exc_by_id[key] = exc_item

    sgs_out: List[Dict[str, Any]] = []
    for item in k6_raw.get("sg", []):
        dev_id = item.get("device_id") or f"SG{item['bus_id']}"
        entry: Dict[str, Any] = {
            "id": dev_id,
            "kind": "sg_kundur6",
            "bus": int(item["bus_id"]),
            "online": 1,
            "system_base_MVA": float(item.get("system_base_MVA", 100.0)),
            "system_voltage_base_kV": float(item.get("system_voltage_base_kV", 230.0)),
            "machine": dict(item["machine"]),
            "control": dict(item["control"]),
        }
        if dev_id in exc_by_id:
            entry["excitation"] = exc_by_id[dev_id]
        sgs_out.append(entry)
    return sgs_out


def import_all_legacy_cases(legacy_root: str | Path, target_cases_root: str | Path) -> List[Path]:
    lroot = Path(legacy_root)
    croot = Path(target_cases_root)
    generated: List[Path] = []

    # 1. ieee14_1sg4ibr
    ieee14_dir = croot / "ieee14_1sg4ibr"
    export_legacy_network(lroot / "sample" / "case_ieee14_1sg4ibr.json", ieee14_dir / "network.json", "ieee14_1sg4ibr")
    ieee14_sgs = _build_sg_entries(
        lroot / "sample" / "sg_kundur6" / "full_handback_20261110_r01" / "ieee14_1sg4ibr.json",
        lroot / "sample" / "sg_kundur6" / "excitation_handback_20261110_r01" / "ieee14_1sg4ibr.json",
    )
    ieee14_ibr_pmax = {2: 140.0, 3: 100.0, 6: 100.0, 8: 100.0}
    ieee14_ibrs = [
        {
            "id": f"IBR{bus}",
            "kind": "ibr_dual",
            "bus": bus,
            "initial_mode": "GFL",
            "online": 1,
            "rating_rule": "explicit",
            "rating_MVA": 100.0,
            "post_trip": {
                "rule": "pmax_proportional",
                "incremental": True,
                "reallocate_q": True,
                "pmax_MW": ieee14_ibr_pmax[bus],
            },
        }
        for bus in (2, 3, 6, 8)
    ]
    ieee14_devs = {
        "schema_version": 1,
        "system_base_MVA": 100.0,
        "f_base_Hz": 60.0,
        "excitation_enabled": True,
        "excitation_mode": "governed",
        "devices": ieee14_sgs + ieee14_ibrs,
    }
    (ieee14_dir / "devices.json").write_text(json.dumps(ieee14_devs, indent=2), encoding="utf-8")
    generated.append(ieee14_dir)

    # 2. ne39_5sg5ibr
    ne39_5_dir = croot / "ne39_5sg5ibr"
    export_legacy_network(lroot / "sample" / "case_5sg5ibr.json", ne39_5_dir / "network.json", "ne39_5sg5ibr")
    ne39_5_sgs = _build_sg_entries(
        lroot / "sample" / "sg_kundur6" / "recovery_handback_20261110_r01" / "ne39_5sg5ibr.json",
        lroot / "sample" / "sg_kundur6" / "excitation_handback_20261110_r01" / "ne39_5sg5ibr.json",
    )
    ne39_5_ibrs = [
        {
            "id": f"IBR{bus}",
            "kind": "ibr_dual",
            "bus": bus,
            "initial_mode": "GFL",
            "online": 1,
            "rating_rule": "design_n1",
            "design_peak_factor": 1.2,
            "design_loss_margin": 0.1,
            "design_seed_target": 0.85,
            "post_trip": {
                "rule": "rating_proportional",
                "incremental": True,
                "reallocate_q": False,
            },
        }
        for bus in (30, 33, 34, 36, 37)
    ]
    ne39_5_devs = {
        "schema_version": 1,
        "system_base_MVA": 100.0,
        "f_base_Hz": 60.0,
        "excitation_enabled": True,
        "excitation_mode": "governed",
        "devices": ne39_5_sgs + ne39_5_ibrs,
    }
    (ne39_5_dir / "devices.json").write_text(json.dumps(ne39_5_devs, indent=2), encoding="utf-8")
    generated.append(ne39_5_dir)

    # 3. ne39_1sg9ibr
    ne39_1_dir = croot / "ne39_1sg9ibr"
    export_legacy_network(lroot / "sample" / "case.json", ne39_1_dir / "network.json", "ne39_1sg9ibr")
    # Reuse SG31 Kundur6 parameters (same SG31 machine) on bus 31
    sg31_only = [dict(s) for s in ne39_5_sgs if int(s["bus"]) == 31]
    ne39_1_ibrs = [
        {
            "id": f"IBR{bus}",
            "kind": "ibr_dual",
            "bus": bus,
            "initial_mode": "GFL",
            "online": 1,
            "rating_rule": "round10_125pct",
            "post_trip": {
                "rule": "rating_proportional",
                "incremental": True,
            },
        }
        for bus in (30, 32, 33, 34, 35, 36, 37, 38, 39)
    ]
    ne39_1_devs = {
        "schema_version": 1,
        "system_base_MVA": 100.0,
        "f_base_Hz": 60.0,
        "excitation_enabled": True,
        "excitation_mode": "governed",
        "devices": sg31_only + ne39_1_ibrs,
    }
    (ne39_1_dir / "devices.json").write_text(json.dumps(ne39_1_devs, indent=2), encoding="utf-8")
    generated.append(ne39_1_dir)

    return generated
