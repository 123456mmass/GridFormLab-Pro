"""Pure-NumPy Python frontend for GFM:GFL ratio sweeps & critical-SCR bracketing."""

from __future__ import annotations

import csv
import ctypes
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np

from gfl_hybrid import _ffi


def run_ratio_study(
    case_dir: str | Path,
    study_json_path: str | Path,
    out_dir: str | Path = "",
) -> Dict[str, Any]:
    case_p = Path(case_dir)
    net_path = case_p / "network.json"
    dev_path = case_p / "devices.json"
    if out_dir:
        Path(out_dir).mkdir(parents=True, exist_ok=True)
    out_ptr = ctypes.c_void_p()
    rc = _ffi.get_lib().gfl_hybrid_run_gfm_ratio_json(
        str(net_path).encode("utf-8"),
        str(dev_path).encode("utf-8"),
        str(study_json_path).encode("utf-8"),
        str(out_dir).encode("utf-8"),
        ctypes.byref(out_ptr),
    )
    report = _ffi.consume_json_ptr(out_ptr)
    if rc != 0 or report is None:
        raise _ffi.HybridFFIError(f"run_ratio_study failed (rc={rc}): {_ffi.last_error()}")
    return report


def load_ratio_csv(csv_path: str | Path) -> Dict[str, np.ndarray | List[str]]:
    with Path(csv_path).open("r", encoding="utf-8", newline="") as fp:
        reader = csv.DictReader(fp)
        rows = list(reader)
    if not rows:
        return {}
    cols: Dict[str, np.ndarray | List[str]] = {}
    for key in rows[0]:
        vals = [r[key] for r in rows]
        if key == "label":
            cols[key] = vals
        else:
            cols[key] = np.asarray([float(v) for v in vals], dtype=np.float64)
    return cols


def compare_m1_against_reference(
    report: Dict[str, Any],
    reference_pairs: List[Tuple[float, float]],
    *,
    tol_pct: float = 0.05,
    k_z: float = 1.0,
) -> Tuple[bool, float, List[Tuple[float, float, float]]]:
    points = report.get("points", [])
    max_err = 0.0
    details: List[Tuple[float, float, float]] = []
    ok = True
    for rho_pct, expected_zeta in reference_pairs:
        match = [
            p
            for p in points
            if abs(float(p["rho_gfm_pct"]) - rho_pct) < 1e-6 and abs(float(p["k_z"]) - k_z) < 1e-6
        ]
        if not match or not match[0].get("m1_valid", False):
            ok = False
            details.append((rho_pct, float("nan"), expected_zeta))
            continue
        got = float(match[0]["zeta_min_pct"])
        err = abs(got - expected_zeta)
        max_err = max(max_err, err)
        if err > tol_pct:
            ok = False
        details.append((rho_pct, got, expected_zeta))
    return ok, max_err, details
