"""Persistent JSON store for Built-in Auto-Tune Presets, Custom Manual Presets, and Saved Tuned Result Profiles."""

from __future__ import annotations

from datetime import datetime
import json
from pathlib import Path
import re
import threading
from typing import Any, Dict, List, Optional
import uuid

from backend import REPO_ROOT
from backend.optimizer_engine import BUILTIN_AUTOTUNE_PRESETS
from backend.session_manager import _assert_safe_text, save_study_copy_sync

_PRESETS_LOCK = threading.Lock()
_DEFAULT_STORE_PATH = REPO_ROOT / "presets" / "optimizer_presets.json"


def _slug(text: str) -> str:
    s = re.sub(r"[^A-Za-z0-9_\-]+", "_", str(text).strip()).strip("_")
    return s[:40] or "preset"


def _read_store(store_path: Path = _DEFAULT_STORE_PATH) -> Dict[str, List[Dict[str, Any]]]:
    if not store_path.exists():
        return {"custom_configs": [], "saved_profiles": []}
    try:
        raw = json.loads(store_path.read_text(encoding="utf-8"))
        return {
            "custom_configs": list(raw.get("custom_configs") or []),
            "saved_profiles": list(raw.get("saved_profiles") or []),
        }
    except Exception:
        return {"custom_configs": [], "saved_profiles": []}


def _write_store(data: Dict[str, List[Dict[str, Any]]], store_path: Path = _DEFAULT_STORE_PATH) -> None:
    store_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_p = store_path.with_suffix(".json.tmp")
    tmp_p.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    tmp_p.replace(store_path)


def list_optimizer_presets(store_path: Path = _DEFAULT_STORE_PATH) -> Dict[str, Any]:
    with _PRESETS_LOCK:
        st = _read_store(store_path)
    return {
        "builtin": [dict(x) for x in BUILTIN_AUTOTUNE_PRESETS],
        "custom_configs": st["custom_configs"],
        "saved_profiles": st["saved_profiles"],
    }


def save_custom_config_preset(
    name: str,
    description: str,
    config: Dict[str, Any],
    *,
    store_path: Path = _DEFAULT_STORE_PATH,
) -> Dict[str, Any]:
    clean_name = str(name or "").strip()
    if not clean_name:
        raise ValueError("กรุณาระบุชื่อ Preset ก่อนบันทึก")
    _assert_safe_text(clean_name + " " + str(description or "") + " " + json.dumps(config))

    item = {
        "id": f"cfg_{_slug(clean_name)}_{uuid.uuid4().hex[:6]}",
        "name": clean_name,
        "description": str(description or "").strip() or "Custom Manual Tuning Preset",
        "created_at": datetime.now().strftime("%Y-%m-%d %H:%M"),
        "builtin": False,
        "config": dict(config),
    }
    with _PRESETS_LOCK:
        st = _read_store(store_path)
        st["custom_configs"].insert(0, item)
        st["custom_configs"] = st["custom_configs"][:50]
        _write_store(st, store_path)
    return item


def delete_custom_preset(
    preset_id: str,
    bucket: str = "custom_configs",
    *,
    store_path: Path = _DEFAULT_STORE_PATH,
) -> Dict[str, Any]:
    if bucket not in ("custom_configs", "saved_profiles"):
        raise ValueError(f"Unsupported preset bucket: {bucket}")
    pid = str(preset_id or "").strip()
    if any(b["id"] == pid for b in BUILTIN_AUTOTUNE_PRESETS):
        raise ValueError("ไม่สามารถลบ Built-in Preset ได้")

    with _PRESETS_LOCK:
        st = _read_store(store_path)
        before = len(st[bucket])
        st[bucket] = [x for x in st[bucket] if x.get("id") != pid]
        deleted = len(st[bucket]) < before
        if deleted:
            _write_store(st, store_path)
    return {"deleted": deleted, "preset_id": pid, "bucket": bucket}


def save_tuned_profile(
    name: str,
    case_id: str,
    algorithm: str,
    trial: Dict[str, Any],
    baseline: Optional[Dict[str, Any]] = None,
    *,
    export_study_copy: bool = False,
    store_path: Path = _DEFAULT_STORE_PATH,
) -> Dict[str, Any]:
    clean_name = str(name or "").strip()
    if not clean_name:
        raise ValueError("กรุณาระบุชื่อชุดพารามิเตอร์ที่ต้องการบันทึก")
    _assert_safe_text(clean_name + " " + str(case_id) + " " + json.dumps(trial.get("params") or {}))

    exported_study: Optional[str] = None
    if export_study_copy and isinstance(trial.get("sim_override"), dict):
        ov = trial["sim_override"]
        stem = f"tuned_{_slug(case_id)}_{_slug(clean_name)}_{datetime.now().strftime('%m%d_%H%M')}"
        study_cfg = {
            "schema_version": 1,
            "study_id": stem,
            "case_dir": f"cases/{case_id}",
            "pf": {"method": "newton_raphson", "tol": 1e-12, "exact_jacobian": True},
            "solver": {
                "integrator": "trapezoidal",
                "dt_s": float(ov.get("dt_s", 0.001)),
                "t_end_s": max(20.0, float(ov.get("t_end_s", 10.0))),
                "jacobian_coloring": True,
                "save_every_k_steps": 20,
            },
            "method": dict(ov.get("method") or {"name": "adaptive_restoration"}),
            "events": list(ov.get("events") or []),
            "pro_device_overrides": {
                k: float(v)
                for k, v in (trial.get("params") or {}).items()
                if k in ("M", "Dv", "kQ", "K_pss", "k_qv")
            },
        }
        try:
            saved = save_study_copy_sync(stem, study_cfg)
            exported_study = str(saved.get("filename"))
        except Exception:
            exported_study = None

    compact_trial = {k: v for k, v in trial.items() if k != "trace"}
    profile = {
        "id": f"prof_{_slug(clean_name)}_{uuid.uuid4().hex[:6]}",
        "name": clean_name,
        "case_id": str(case_id),
        "algorithm": str(algorithm),
        "created_at": datetime.now().strftime("%Y-%m-%d %H:%M"),
        "params": dict(trial.get("params") or {}),
        "metrics": {
            "gfm_duty_mvas": trial.get("gfm_duty_mvas"),
            "peak_df_hz": trial.get("peak_df_hz"),
            "v_min_pu": trial.get("v_min_pu"),
            "i_peak_pu": trial.get("i_peak_pu"),
            "severity_score": trial.get("severity_score"),
            "feasible": trial.get("feasible"),
        },
        "baseline_metrics": (
            {
                "gfm_duty_mvas": baseline.get("gfm_duty_mvas"),
                "peak_df_hz": baseline.get("peak_df_hz"),
                "v_min_pu": baseline.get("v_min_pu"),
                "severity_score": baseline.get("severity_score"),
            }
            if isinstance(baseline, dict)
            else None
        ),
        "sim_override": compact_trial.get("sim_override"),
        "exported_study": exported_study,
    }
    with _PRESETS_LOCK:
        st = _read_store(store_path)
        st["saved_profiles"].insert(0, profile)
        st["saved_profiles"] = st["saved_profiles"][:50]
        _write_store(st, store_path)
    return profile
