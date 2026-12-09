"""NumPy trajectory cache, derived electrical quantities, and min-max envelope downsampling."""

from __future__ import annotations

import json
import math
from collections import OrderedDict
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

from backend import REPO_ROOT


def downsample_minmax(
    t: np.ndarray,
    y: np.ndarray,
    t_min: float,
    t_max: float,
    max_buckets: int = 1200,
) -> Tuple[np.ndarray, np.ndarray]:
    """Slice [t_min, t_max] and return chronological min-max envelope points in pure NumPy.

    Preserves oscillation peaks & NaN gaps cleanly without ever replacing NaN with 0 or padding t.
    """
    n = t.shape[0]
    if n == 0:
        return t[:0], y[:0]

    idx0 = max(0, int(np.searchsorted(t, t_min, side="left")) - 1)
    idx1 = min(n, int(np.searchsorted(t, t_max, side="right")) + 1)
    if idx1 <= idx0:
        return t[:0], y[:0]

    ts = t[idx0:idx1]
    ys = y[idx0:idx1]
    m = ts.shape[0]
    if max_buckets <= 0 or m <= 2 * max_buckets:
        return ts.astype(np.float64, copy=False), ys.astype(np.float64, copy=False)

    usable = (m // max_buckets) * max_buckets
    k = max_buckets
    bsize = usable // k
    t_chunks = ts[:usable].reshape(k, bsize)
    y_chunks = ys[:usable].reshape(k, bsize)

    # Identify all-NaN buckets safely
    finite_mask = np.isfinite(y_chunks)
    any_finite = np.any(finite_mask, axis=1)

    y_for_min = np.where(finite_mask, y_chunks, np.inf)
    y_for_max = np.where(finite_mask, y_chunks, -np.inf)
    i_min = np.argmin(y_for_min, axis=1)
    i_max = np.argmax(y_for_max, axis=1)

    rows = np.arange(k)
    t_first = np.where(i_min <= i_max, t_chunks[rows, i_min], t_chunks[rows, i_max])
    y_first = np.where(i_min <= i_max, y_chunks[rows, i_min], y_chunks[rows, i_max])
    t_second = np.where(i_min <= i_max, t_chunks[rows, i_max], t_chunks[rows, i_min])
    y_second = np.where(i_min <= i_max, y_chunks[rows, i_max], y_chunks[rows, i_min])

    t_first = np.where(any_finite, t_first, t_chunks[:, 0])
    y_first = np.where(any_finite, y_first, np.nan)
    t_second = np.where(any_finite, t_second, t_chunks[:, -1])
    y_second = np.where(any_finite, y_second, np.nan)

    t_out = np.empty(2 * k + (m - usable), dtype=np.float64)
    y_out = np.empty(2 * k + (m - usable), dtype=np.float64)
    t_out[0 : 2 * k : 2] = t_first
    t_out[1 : 2 * k : 2] = t_second
    y_out[0 : 2 * k : 2] = y_first
    y_out[1 : 2 * k : 2] = y_second
    if usable < m:
        t_out[2 * k :] = ts[usable:]
        y_out[2 * k :] = ys[usable:]
    return t_out, y_out


def _compute_bus_freq_100ms(
    t: np.ndarray,
    angle_rad: np.ndarray,
    f0_hz: float = 60.0,
    win_s: float = 0.10,
) -> np.ndarray:
    """Exact 100 ms unwrapped bus-angle frequency estimate matching freq_estimator.cpp."""
    n = t.shape[0]
    if n == 0:
        return np.empty(0, dtype=np.float64)
    unw = np.unwrap(angle_rad)
    dt = np.diff(t)
    # Match freq_estimator.cpp: sliding window [t - 0.10, t]
    # Use vectorized pointer over sorted t
    f_out = np.full(n, f0_hz, dtype=np.float64)
    if n < 2 or not np.all(dt >= 0.0):
        return f_out
    j = 0
    two_pi = 2.0 * math.pi
    for i in range(1, n):
        ti = float(t[i])
        while j + 1 < i and float(t[j + 1]) <= ti - win_s:
            j += 1
        span = ti - float(t[j])
        if span > 1e-9:
            f_out[i] = f0_hz + (float(unw[i]) - float(unw[j])) / (two_pi * span)
    return f_out


def _read_optional_json(path: Path) -> Optional[Any]:
    if not path.exists():
        return None
    return json.loads(path.read_text(encoding="utf-8"))


class CachedRunData:
    """In-memory NumPy store for one simulation output directory."""

    def __init__(self, run_id: str, run_dir: Path) -> None:
        self.run_id = run_id
        self.run_dir = run_dir
        self.mode_events = _read_optional_json(run_dir / "mode_events.json") or {}
        self.guard_stage2 = _read_optional_json(run_dir / "guard_stage2.json")
        self.kundur6_recovery = _read_optional_json(run_dir / "kundur6_recovery.json")
        self.solver_failure = _read_optional_json(run_dir / "solver_failure.json")
        self.converter_rating = _read_optional_json(run_dir / "converter_rating.json") or {}
        self.study_config = _read_optional_json(run_dir / "study_config.json")

        self.system_base_mva = float(self.converter_rating.get("system_base_MVA", 100.0))
        self.f_base_hz = 60.0

        self.columns: Dict[str, np.ndarray] = {}
        self.t: np.ndarray = np.empty(0, dtype=np.float64)
        self.sg_ids: List[str] = []
        self.ibr_ids: List[str] = []
        self.bus_ids: List[int] = []
        self.ibr_bus_map: Dict[str, int] = {}
        self.mode_intervals: List[Dict[str, Any]] = []
        self.severity_source: str = "none"

        for conv in self.converter_rating.get("converters", []):
            self.ibr_bus_map[str(conv["id"])] = int(conv["bus"])

        self._load_traj()
        self._load_mode_timeline()
        self._load_or_reconstruct_severity()

    def _load_traj(self) -> None:
        traj_path = self.run_dir / "traj_stage2.csv"
        if not traj_path.exists():
            return
        with traj_path.open("r", encoding="utf-8") as fp:
            header_line = fp.readline().strip()
        if not header_line:
            return
        headers = [h.strip() for h in header_line.split(",")]
        arr = np.loadtxt(traj_path, delimiter=",", skiprows=1, dtype=np.float64)
        if arr.size == 0:
            return
        if arr.ndim == 1:
            arr = arr.reshape(1, -1)
        for ci, name in enumerate(headers):
            if ci < arr.shape[1]:
                self.columns[name] = np.ascontiguousarray(arr[:, ci], dtype=np.float64)

        self.t = self.columns.get("t", np.empty(0, dtype=np.float64))
        for name in headers:
            if name.startswith("delta_"):
                self.sg_ids.append(name[len("delta_") :])
            elif name.startswith("Vdc_"):
                self.ibr_ids.append(name[len("Vdc_") :])
            elif name.startswith("bus_voltage_bus"):
                try:
                    self.bus_ids.append(int(name[len("bus_voltage_bus") :]))
                except ValueError:
                    pass

        if len(self.t) == 0:
            return

        # Normalize P/Q to pu matching paper plots (traj_stage2 writes P/Q * system_base_MVA)
        inv_base = 1.0 / self.system_base_mva if self.system_base_mva > 0.0 else 0.01
        for sg_id in self.sg_ids:
            if f"omega_{sg_id}" in self.columns:
                self.columns[f"f_{sg_id}_hz"] = self.f_base_hz * self.columns[f"omega_{sg_id}"]
            # An open-breaker SG is not part of the network: its terminal P/Q/Pref are undefined,
            # not zero. Mask them as NaN so plots show a gap. Shaft states (omega, delta) stay,
            # because the synchrocheck needs them.
            online = self.columns.get(f"online_{sg_id}")
            if online is not None:
                open_mask = online < 0.5
                if np.any(open_mask):
                    for pfx in ("P", "Q", "Pref"):
                        col = f"{pfx}_{sg_id}"
                        if col in self.columns:
                            masked = self.columns[col].copy()
                            masked[open_mask] = np.nan
                            self.columns[col] = masked
            for pfx in ("P", "Q"):
                col = f"{pfx}_{sg_id}"
                if col in self.columns:
                    self.columns[f"{col}_pu"] = self.columns[col] * inv_base

        for ibr_id in self.ibr_ids:
            for pfx in ("P", "Q"):
                col = f"{pfx}_{ibr_id}"
                if col in self.columns:
                    self.columns[f"{col}_pu"] = self.columns[col] * inv_base
            if f"wVSG_{ibr_id}" in self.columns:
                self.columns[f"f_vsg_{ibr_id}_hz"] = self.f_base_hz * self.columns[f"wVSG_{ibr_id}"]

        # Compute 100 ms unwrapped bus frequencies + f_sys_hz + v_min_pu
        bus_freqs: List[np.ndarray] = []
        bus_volts: List[np.ndarray] = []
        for bid in self.bus_ids:
            ang_col = self.columns.get(f"bus_angle_bus{bid}")
            if ang_col is not None:
                f_bus = _compute_bus_freq_100ms(self.t, ang_col, self.f_base_hz)
                self.columns[f"f_bus{bid}_hz"] = f_bus
                bus_freqs.append(f_bus)
            v_col = self.columns.get(f"bus_voltage_bus{bid}")
            if v_col is not None:
                bus_volts.append(v_col)

        if bus_freqs:
            self.columns["f_sys_hz"] = np.mean(np.vstack(bus_freqs), axis=0)
        elif self.sg_ids and f"f_{self.sg_ids[0]}_hz" in self.columns:
            self.columns["f_sys_hz"] = self.columns[f"f_{self.sg_ids[0]}_hz"]

        if bus_volts:
            self.columns["v_min_pu"] = np.min(np.vstack(bus_volts), axis=0)

        # Map each IBR to its terminal bus voltage and local 100 ms unwrapped frequency
        for ibr_id in self.ibr_ids:
            bus_ext = self.ibr_bus_map.get(ibr_id)
            if bus_ext is None and ibr_id.startswith("IBR") and ibr_id[3:].isdigit():
                bus_ext = int(ibr_id[3:])
            if bus_ext is not None:
                if f"bus_voltage_bus{bus_ext}" in self.columns:
                    self.columns[f"V_{ibr_id}_pu"] = self.columns[f"bus_voltage_bus{bus_ext}"]
                if f"f_bus{bus_ext}_hz" in self.columns:
                    self.columns[f"f_{ibr_id}_hz"] = self.columns[f"f_bus{bus_ext}_hz"]

    def _load_mode_timeline(self) -> None:
        mpath = self.run_dir / "mode_timeline.csv"
        if not mpath.exists() or len(self.t) == 0:
            return
        with mpath.open("r", encoding="utf-8") as fp:
            hdr = [h.strip() for h in fp.readline().strip().split(",")]
        arr = np.loadtxt(mpath, delimiter=",", skiprows=1, dtype=np.float64)
        if arr.size == 0:
            return
        if arr.ndim == 1:
            arr = arr.reshape(1, -1)
        mt = arr[:, 0]
        for ci, name in enumerate(hdr):
            if not name.startswith("mode_") or ci >= arr.shape[1]:
                continue
            ibr_id = name[len("mode_") :]
            vals = arr[:, ci]
            self.columns[f"mode_{ibr_id}"] = vals
            # Build exact contiguous GFM intervals from mode_events (exact transition times) or timeline
            cur_mode = int(round(float(vals[0])))
            start_t = float(mt[0])
            for k in range(1, len(mt)):
                m_k = int(round(float(vals[k])))
                if m_k != cur_mode:
                    if cur_mode == 1:
                        self.mode_intervals.append({"ibr_id": ibr_id, "start_t": start_t, "end_t": float(mt[k]), "mode": 1})
                    cur_mode = m_k
                    start_t = float(mt[k])
            if cur_mode == 1:
                self.mode_intervals.append({"ibr_id": ibr_id, "start_t": start_t, "end_t": float(mt[-1]), "mode": 1})

        # Override with exact switching timestamps from mode_events.json when available
        ev_list = self.mode_events.get("events", [])
        if ev_list and self.ibr_ids:
            exact: List[Dict[str, Any]] = []
            t_end_actual = float(self.t[-1])
            by_dev: Dict[int, List[Dict[str, Any]]] = {i: [] for i in range(len(self.ibr_ids))}
            for ev in ev_list:
                if int(ev.get("committed", 1)) == 1:
                    by_dev.setdefault(int(ev["device"]), []).append(ev)
            for idx, ibr_id in enumerate(self.ibr_ids):
                devs_evs = sorted(by_dev.get(idx, []), key=lambda x: float(x["t"]))
                if not devs_evs:
                    # keep initial mode check from timeline
                    mode_arr = self.columns.get(f"mode_{ibr_id}")
                    if mode_arr is not None and len(mode_arr) > 0 and int(round(float(mode_arr[0]))) == 1:
                        exact.append({"ibr_id": ibr_id, "start_t": float(self.t[0]), "end_t": t_end_actual, "mode": 1})
                    continue
                cur = int(devs_evs[0]["from"])
                open_start: Optional[float] = float(self.t[0]) if cur == 1 else None
                for ev in devs_evs:
                    te = float(ev["t"])
                    to_m = int(ev["to"])
                    if to_m == 1 and open_start is None:
                        open_start = te
                    elif to_m != 1 and open_start is not None:
                        exact.append({"ibr_id": ibr_id, "start_t": open_start, "end_t": te, "mode": 1})
                        open_start = None
                if open_start is not None:
                    exact.append({"ibr_id": ibr_id, "start_t": open_start, "end_t": t_end_actual, "mode": 1})
            self.mode_intervals = exact

    def _load_or_reconstruct_severity(self) -> None:
        spath = self.run_dir / "severity_trace.csv"
        if spath.exists() and len(self.t) > 0:
            arr = np.loadtxt(spath, delimiter=",", skiprows=1, dtype=np.float64)
            if arr.size > 0:
                if arr.ndim == 1:
                    arr = arr.reshape(1, -1)
                for q, ibr_id in enumerate(self.ibr_ids):
                    sub = arr[arr[:, 1] == q]
                    if len(sub) > 0:
                        self.columns[f"S_{ibr_id}"] = np.interp(self.t, sub[:, 0], sub[:, 3])
                self.severity_source = "exact"
                return

        if len(self.t) == 0 or not self.ibr_ids:
            return

        # Fallback clean composite disturbance severity index in [0, 1] matching paper structure
        # Used only when run directory did not enable solver.severity_trace=true
        n = len(self.t)
        dt = np.maximum(np.diff(self.t, prepend=self.t[0]), 1e-4)
        for ibr_id in self.ibr_ids:
            v = self.columns.get(f"V_{ibr_id}_pu")
            f = self.columns.get(f"f_{ibr_id}_hz")
            if v is None:
                self.columns[f"S_{ibr_id}"] = np.zeros(n, dtype=np.float64)
                continue
            v0 = float(v[0])
            jv = np.abs(v - v0) / 0.10
            jf = np.maximum(0.0, np.abs(f - self.f_base_hz) - 0.5) / 0.5 if f is not None else 0.0
            df_dt = np.abs(np.gradient(f, self.t)) if (f is not None and n >= 3) else 0.0
            dv_dt = np.abs(np.gradient(v, self.t)) if n >= 3 else 0.0
            jrocof = df_dt / 2.0
            jrocov = dv_dt / 0.5
            s_raw = np.sqrt(0.35 * (jv ** 2) + 0.25 * (jf ** 2) + 0.20 * (jrocof ** 2) + 0.20 * (jrocov ** 2))
            self.columns[f"S_{ibr_id}"] = np.clip(s_raw, 0.0, 1.0)
        self.severity_source = "reconstructed"

    def metadata(self) -> Dict[str, Any]:
        t_min = float(self.t[0]) if len(self.t) > 0 else 0.0
        t_max = float(self.t[-1]) if len(self.t) > 0 else 0.0
        return {
            "run_id": self.run_id,
            "n_samples": int(len(self.t)),
            "t_min": t_min,
            "t_max": t_max,
            "system_base_mva": self.system_base_mva,
            "f_base_hz": self.f_base_hz,
            "sg_ids": self.sg_ids,
            "ibr_ids": self.ibr_ids,
            "bus_ids": self.bus_ids,
            "available_columns": sorted(self.columns.keys()),
            "mode_intervals": self.mode_intervals,
            "mode_events": self.mode_events,
            "guard_stage2": self.guard_stage2,
            "kundur6_recovery": self.kundur6_recovery,
            "solver_failure": self.solver_failure,
            "converter_rating": self.converter_rating,
            "study_config": self.study_config,
            "severity_source": self.severity_source,
        }


class TrajectoryStore:
    """LRU cache managing loaded runs in runs/."""

    def __init__(self, max_cached: int = 8) -> None:
        self._max_cached = max_cached
        self._cache: "OrderedDict[str, CachedRunData]" = OrderedDict()

    def invalidate(self, run_id: str) -> None:
        self._cache.pop(run_id, None)

    def get(self, run_id: str) -> CachedRunData:
        safe_rel = Path(run_id)
        if safe_rel.is_absolute() or ".." in safe_rel.parts:
            raise ValueError(f"Invalid run_id: {run_id}")
        run_dir = (REPO_ROOT / "runs" / safe_rel).resolve()
        runs_root = (REPO_ROOT / "runs").resolve()
        if runs_root not in run_dir.parents and run_dir != runs_root:
            raise ValueError(f"Run path escapes runs directory: {run_id}")
        if not run_dir.exists():
            raise FileNotFoundError(f"Run not found: {run_id}")
        if run_id in self._cache:
            self._cache.move_to_end(run_id)
            return self._cache[run_id]
        data = CachedRunData(run_id, run_dir)
        self._cache[run_id] = data
        if len(self._cache) > self._max_cached:
            self._cache.popitem(last=False)
        return data

    def query_columns(
        self,
        run_id: str,
        columns: List[str],
        t_min: Optional[float] = None,
        t_max: Optional[float] = None,
        max_points: int = 1200,
    ) -> Tuple[Dict[str, Any], List[np.ndarray]]:
        run = self.get(run_id)
        if len(run.t) == 0:
            return {"run_id": run_id, "series": []}, []
        lo = float(run.t[0]) if t_min is None else max(float(run.t[0]), float(t_min))
        hi = float(run.t[-1]) if t_max is None else min(float(run.t[-1]), float(t_max))
        if hi < lo:
            lo, hi = float(run.t[0]), float(run.t[-1])

        series_meta: List[Dict[str, Any]] = []
        arrays: List[np.ndarray] = []
        for col in columns:
            y = run.columns.get(col)
            if y is None:
                continue
            tx, yx = downsample_minmax(run.t, y, lo, hi, max_points)
            series_meta.append({"column": col, "length": int(len(tx))})
            arrays.append(tx)
            arrays.append(yx)
        return {
            "run_id": run_id,
            "t_min": lo,
            "t_max": hi,
            "series": series_meta,
        }, arrays
