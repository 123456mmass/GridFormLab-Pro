"""Pure-NumPy parity verification utilities against reference runs."""

from __future__ import annotations

import csv
import json
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np


@dataclass
class ModeEventParity:
    matched: bool
    n_expected: int
    n_actual: int
    max_t_diff_s: float
    mismatches: List[str]


def load_committed_mode_events(mode_events_json_path: str | Path) -> List[Dict]:
    raw = json.loads(Path(mode_events_json_path).read_text(encoding="utf-8"))
    if isinstance(raw, dict):
        events = raw.get("events", raw.get("mode_events", []))
    else:
        events = raw
    return [
        e
        for e in events
        if int(e.get("committed", 1)) == 1
    ]


def compare_mode_events(
    actual_json: str | Path,
    expected_json: str | Path,
    *,
    t_tol_s: float = 0.0005,
) -> ModeEventParity:
    act = load_committed_mode_events(actual_json)
    exp = load_committed_mode_events(expected_json)
    mismatches: List[str] = []
    if len(act) != len(exp):
        mismatches.append(f"count mismatch: actual={len(act)} expected={len(exp)}")

    max_dt = 0.0
    for idx, (a, e) in enumerate(zip(act, exp)):
        ta = float(a.get("t_s", a.get("t", -1.0)))
        te = float(e.get("t_s", e.get("t", -1.0)))
        dt = abs(ta - te)
        max_dt = max(max_dt, dt)
        da = int(a.get("device_index", a.get("device", -1)))
        de = int(e.get("device_index", e.get("device", -1)))
        fa = int(a.get("from_mode", a.get("from", -1)))
        fe = int(e.get("from_mode", e.get("from", -1)))
        ma = int(a.get("to_mode", a.get("to", -1)))
        me = int(e.get("to_mode", e.get("to", -1)))
        if da != de or fa != fe or ma != me or dt > t_tol_s:
            mismatches.append(
                f"idx {idx}: actual=(t={ta:.6f}, dev={da}, {fa}->{ma}) "
                f"vs expected=(t={te:.6f}, dev={de}, {fe}->{me})"
            )

    return ModeEventParity(
        matched=(len(mismatches) == 0),
        n_expected=len(exp),
        n_actual=len(act),
        max_t_diff_s=max_dt,
        mismatches=mismatches,
    )


def load_csv_columns(csv_path: str | Path) -> Tuple[List[str], np.ndarray]:
    with Path(csv_path).open("r", encoding="utf-8", newline="") as fp:
        reader = csv.reader(fp)
        header = next(reader)
        rows = [[float(c) if c != "" else float("nan") for c in r] for r in reader]
    arr = np.asarray(rows, dtype=np.float64)
    return header, arr
