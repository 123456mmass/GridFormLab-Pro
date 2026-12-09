"""Server-scoped persistent background Job Manager with multi-core parallel Adaptive+Fixed simulation & live telemetry."""

from __future__ import annotations

import json
import math
import os
import queue
import threading
import time
import uuid
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

from backend import REPO_ROOT
from backend.contingency_scanner import run_contingency_scan_sync
from backend.optimizer_engine import _apply_params_to_configs, run_optimizer_sync
from backend.session_manager import (
    _assert_safe_text,
    _make_exclusive_run_dir,
    run_ratio_sweep_sync,
)
from backend.sssa_lab import run_root_locus_sweep_sync
from backend.trajectory_store import TrajectoryStore
from gfl_hybrid.session import HybridSession


def _safe_run_id(out_dir: Path) -> str:
    runs_root = REPO_ROOT / "runs"
    try:
        return out_dir.relative_to(runs_root).as_posix()
    except ValueError:
        return out_dir.name


class LiveTrackBuffer:
    """Thread-safe compact ring buffer storing real-time V, f, P, Q, Mode, and Severity Index series."""

    def __init__(self, f_base_hz: float = 60.0, max_points: int = 1600) -> None:
        self.f_base_hz = f_base_hz
        self.max_points = max_points
        self.lock = threading.Lock()
        self.t: List[float] = []
        self.f_sys_hz: List[float] = []
        self.v_min_pu: List[float] = []
        self.ibr_ids: List[str] = []
        self.sg_ids: List[str] = []
        self.ibr_p: Dict[str, List[float]] = {}
        self.ibr_q: Dict[str, List[float]] = {}
        self.ibr_v: Dict[str, List[float]] = {}
        self.ibr_f: Dict[str, List[float]] = {}
        self.ibr_mode: Dict[str, List[int]] = {}
        self.ibr_sev: Dict[str, List[float]] = {}
        self.sg_p: Dict[str, List[float]] = {}
        self.sg_q: Dict[str, List[float]] = {}
        self.sg_f: Dict[str, List[float]] = {}
        self.mode_intervals: List[Dict[str, Any]] = []
        self._open_gfm_start: Dict[str, float] = {}
        self.mode_events: List[Dict[str, Any]] = []
        self._prev_mode: Dict[str, int] = {}
        self.latest_snapshot: Optional[Dict[str, Any]] = None
        self.halted_at_t: Optional[float] = None
        self.converged: Optional[bool] = None

    def append_snapshot(self, snap: Dict[str, Any]) -> Dict[str, Any]:
        """Record snapshot into buffer and return compact delta point for WebSocket broadcast."""
        t_val = float(snap.get("t_s", 0.0))
        f_sys = float(snap.get("f_sys_hz", self.f_base_hz))
        v_min = float(snap.get("v_min_pu", 1.0))

        point_ibrs: Dict[str, Dict[str, float | int]] = {}
        point_sgs: Dict[str, Dict[str, float | int]] = {}

        with self.lock:
            self.latest_snapshot = snap
            if self.t and t_val <= self.t[-1] + 1e-12:
                # Duplicate timestamp (e.g., paused refresh)
                return {}

            self.t.append(t_val)
            self.f_sys_hz.append(f_sys)
            self.v_min_pu.append(v_min)

            for r in snap.get("ibrs", []):
                rid = str(r["id"])
                if rid not in self.ibr_p:
                    self.ibr_ids.append(rid)
                    self.ibr_p[rid] = []
                    self.ibr_q[rid] = []
                    self.ibr_v[rid] = []
                    self.ibr_f[rid] = []
                    self.ibr_mode[rid] = []
                    self.ibr_sev[rid] = []
                p_v = float(r.get("p_sys_pu", 0.0))
                q_v = float(r.get("q_sys_pu", 0.0))
                v_v = float(r.get("v_mag_pu", 1.0))
                f_v = float(r.get("f_local_hz", f_sys))
                md = int(r.get("mode", 0))
                sev = float(r.get("severity_index", 0.0))

                self.ibr_p[rid].append(p_v)
                self.ibr_q[rid].append(q_v)
                self.ibr_v[rid].append(v_v)
                self.ibr_f[rid].append(f_v)
                self.ibr_mode[rid].append(md)
                self.ibr_sev[rid].append(sev)
                point_ibrs[rid] = {"p": p_v, "q": q_v, "v": v_v, "f": f_v, "mode": md, "sev": sev}

                prev_md = self._prev_mode.get(rid)
                if prev_md is None:
                    self._prev_mode[rid] = md
                    if md == 1:
                        self._open_gfm_start[rid] = t_val
                elif prev_md != md:
                    self._prev_mode[rid] = md
                    self.mode_events.append(
                        {"t": t_val, "ibr_id": rid, "from": prev_md, "to": md}
                    )
                    if md == 1:
                        self._open_gfm_start[rid] = t_val
                    else:
                        st_t = self._open_gfm_start.pop(rid, None)
                        if st_t is not None:
                            self.mode_intervals.append(
                                {"ibr_id": rid, "start_t": st_t, "end_t": t_val, "mode": 1}
                            )

            for s in snap.get("sgs", []):
                sid = str(s["id"])
                if sid not in self.sg_p:
                    self.sg_ids.append(sid)
                    self.sg_p[sid] = []
                    self.sg_q[sid] = []
                    self.sg_f[sid] = []
                s_on = int(s.get("online", 1))
                # Open-breaker SG: terminal P/Q are undefined (NaN -> JSON null -> plot gap), not zero.
                sp = float(s.get("p_sys_pu", 0.0)) if s_on else math.nan
                sq = float(s.get("q_sys_pu", 0.0)) if s_on else math.nan
                sf = float(s.get("omega_pu", 1.0)) * self.f_base_hz
                self.sg_p[sid].append(sp)
                self.sg_q[sid].append(sq)
                self.sg_f[sid].append(sf)
                point_sgs[sid] = {"p": sp, "q": sq, "f": sf, "online": s_on}

            # Decimate by 2 if buffer exceeds max_points so memory & render stay instant
            if len(self.t) > self.max_points:
                keep = slice(0, None, 2)
                self.t = self.t[keep]
                self.f_sys_hz = self.f_sys_hz[keep]
                self.v_min_pu = self.v_min_pu[keep]
                for dmap in (self.ibr_p, self.ibr_q, self.ibr_v, self.ibr_f, self.ibr_mode, self.ibr_sev):
                    for k in dmap:
                        dmap[k] = dmap[k][keep]
                for dmap in (self.sg_p, self.sg_q, self.sg_f):
                    for k in dmap:
                        dmap[k] = dmap[k][keep]

        return {
            "t": t_val,
            "f_sys_hz": f_sys,
            "v_min_pu": v_min,
            "ibrs": point_ibrs,
            "sgs": point_sgs,
        }

    def current_intervals(self) -> List[Dict[str, Any]]:
        with self.lock:
            out = list(self.mode_intervals)
            t_now = self.t[-1] if self.t else 0.0
            for rid, st_t in self._open_gfm_start.items():
                if t_now >= st_t:
                    out.append({"ibr_id": rid, "start_t": st_t, "end_t": t_now, "mode": 1})
            return out

    def export_payload(self) -> Dict[str, Any]:
        with self.lock:
            intervals = list(self.mode_intervals)
            t_now = self.t[-1] if self.t else 0.0
            for rid, st_t in self._open_gfm_start.items():
                if t_now >= st_t:
                    intervals.append({"ibr_id": rid, "start_t": st_t, "end_t": t_now, "mode": 1})
            return {
                "t": list(self.t),
                "f_sys_hz": list(self.f_sys_hz),
                "v_min_pu": list(self.v_min_pu),
                "ibr_ids": list(self.ibr_ids),
                "sg_ids": list(self.sg_ids),
                "ibr_p": {k: list(v) for k, v in self.ibr_p.items()},
                "ibr_q": {k: list(v) for k, v in self.ibr_q.items()},
                "ibr_v": {k: list(v) for k, v in self.ibr_v.items()},
                "ibr_f": {k: list(v) for k, v in self.ibr_f.items()},
                "ibr_mode": {k: list(v) for k, v in self.ibr_mode.items()},
                "ibr_sev": {k: list(v) for k, v in self.ibr_sev.items()},
                "sg_p": {k: list(v) for k, v in self.sg_p.items()},
                "sg_q": {k: list(v) for k, v in self.sg_q.items()},
                "sg_f": {k: list(v) for k, v in self.sg_f.items()},
                "mode_intervals": intervals,
                "mode_events": list(self.mode_events),
                "latest_snapshot": self.latest_snapshot,
                "halted_at_t": self.halted_at_t,
                "converged": self.converged,
            }


@dataclass
class ManagedJob:
    job_id: str
    kind: str  # "simulation" | "simulation_pair" | "ratio_sweep"
    title: str
    case_id: str
    status: str = "running"  # "running" | "paused" | "completed" | "cancelled" | "failed"
    stage: str = "initializing"
    pct: float = 0.0
    t_s: float = 0.0
    t_end_s: float = 0.0
    done: int = 0
    total: int = 0
    elapsed_s: float = 0.0
    eta_s: Optional[float] = None
    f_sys_hz: Optional[float] = None
    v_min_pu: Optional[float] = None
    n_gfm: Optional[int] = None
    n_ibr: Optional[int] = None
    cpu_threads: int = 1
    compare_fixed: bool = False
    primary_method: str = ""
    created_at: str = field(default_factory=lambda: datetime.now().strftime("%H:%M:%S"))
    error: Optional[str] = None
    result: Dict[str, Any] = field(default_factory=dict)
    partial_report: Optional[Dict[str, Any]] = None
    latest_sssa: Optional[Dict[str, Any]] = None
    cancel_event: threading.Event = field(default_factory=threading.Event)
    cmd_queues: Dict[str, queue.Queue] = field(default_factory=dict)
    tracks: Dict[str, LiveTrackBuffer] = field(default_factory=dict)
    lock: threading.Lock = field(default_factory=threading.Lock)

    def public_summary(self) -> Dict[str, Any]:
        with self.lock:
            return {
                "job_id": self.job_id,
                "kind": self.kind,
                "title": self.title,
                "case_id": self.case_id,
                "status": self.status,
                "stage": self.stage,
                "pct": round(self.pct, 2),
                "t_s": round(self.t_s, 4),
                "t_end_s": self.t_end_s,
                "done": self.done,
                "total": self.total,
                "elapsed_s": round(self.elapsed_s, 2),
                "eta_s": round(self.eta_s, 1) if self.eta_s is not None else None,
                "f_sys_hz": self.f_sys_hz,
                "v_min_pu": self.v_min_pu,
                "n_gfm": self.n_gfm,
                "n_ibr": self.n_ibr,
                "cpu_threads": self.cpu_threads,
                "compare_fixed": self.compare_fixed,
                "primary_method": self.primary_method,
                "created_at": self.created_at,
                "error": self.error,
                "result": dict(self.result),
                "latest_sssa": self.latest_sssa,
            }


class JobManager:
    """Persistent multi-core background job registry shared across all WebSocket connections."""

    def __init__(
        self,
        store: TrajectoryStore,
        broadcast: Callable[[Dict[str, Any]], None],
        build_catalog: Callable[[], Dict[str, Any]],
    ) -> None:
        self.store = store
        self.broadcast = broadcast
        self.build_catalog = build_catalog
        self._jobs: Dict[str, ManagedJob] = {}
        self._order: List[str] = []
        self._lock = threading.Lock()
        self.cpu_count = max(1, os.cpu_count() or 4)

    def list_jobs(self) -> List[Dict[str, Any]]:
        with self._lock:
            ids = list(reversed(self._order[-25:]))
            return [self._jobs[jid].public_summary() for jid in ids if jid in self._jobs]

    def get_job_detail(self, job_id: str) -> Dict[str, Any]:
        with self._lock:
            job = self._jobs.get(job_id)
        if not job:
            raise KeyError(f"Job not found: {job_id}")
        detail: Dict[str, Any] = {"job": job.public_summary()}
        if job.tracks:
            detail["tracks"] = {name: buf.export_payload() for name, buf in job.tracks.items()}
        if job.partial_report is not None:
            detail["report"] = job.partial_report
        return detail

    def _register(self, job: ManagedJob) -> None:
        with self._lock:
            self._jobs[job.job_id] = job
            self._order.append(job.job_id)
            if len(self._order) > 40:
                old_id = self._order.pop(0)
                old_job = self._jobs.get(old_id)
                if old_job and old_job.status not in ("running", "paused"):
                    self._jobs.pop(old_id, None)

    def start_simulation_job(
        self,
        study_config: Dict[str, Any],
        *,
        compare_fixed: bool = True,
        fast_mode: bool = True,
        start_paused: bool = False,
    ) -> Dict[str, Any]:
        raw_txt = json.dumps(study_config)
        _assert_safe_text(raw_txt)

        case_rel = str(study_config.get("case_dir", ""))
        case_id = Path(case_rel).name if case_rel else str(study_config.get("case_id", ""))
        case_dir = REPO_ROOT / "cases" / case_id
        if not (case_dir / "network.json").exists():
            raise FileNotFoundError(f"Case not found: {case_id}")

        primary_method = str((study_config.get("method") or {}).get("name", "adaptive_restoration"))
        run_pair = bool(compare_fixed and primary_method != "fixed")
        t_end_s = max(0.05, float((study_config.get("solver") or {}).get("t_end_s", 10.0)))

        # Allocate full CPU cores cleanly across 1 or 2 parallel workers
        threads_per_worker = max(2, self.cpu_count // 2) if run_pair else self.cpu_count
        total_threads = threads_per_worker * (2 if run_pair else 1)

        job_id = f"sim_{uuid.uuid4().hex[:8]}"
        kind = "simulation_pair" if run_pair else "simulation"
        title = (
            f"{case_id} · Adaptive vs Fixed-GFL ({t_end_s:g}s)"
            if run_pair
            else f"{case_id} · {primary_method} ({t_end_s:g}s)"
        )
        job = ManagedJob(
            job_id=job_id,
            kind=kind,
            title=title,
            case_id=case_id,
            status="paused" if start_paused else "running",
            stage="เตรียมระบบและคำนวณสมดุล Power Flow...",
            t_end_s=t_end_s,
            cpu_threads=total_threads,
            compare_fixed=run_pair,
            primary_method=primary_method,
        )
        job.tracks["primary"] = LiveTrackBuffer()
        job.cmd_queues["primary"] = queue.Queue()
        if run_pair:
            job.tracks["baseline"] = LiveTrackBuffer()
            job.cmd_queues["baseline"] = queue.Queue()

        self._register(job)
        self.broadcast({"type": "job_update", "job": job.public_summary()})

        # Prepare per-track study configs
        def _prep_cfg(method_name: str, suffix: str) -> Dict[str, Any]:
            cfg = json.loads(json.dumps(study_config))
            cfg["schema_version"] = 1
            cfg["case_dir"] = f"cases/{case_id}"
            cfg["study_id"] = f"{case_id}_{method_name}_{suffix}"
            pf_block = dict(cfg.get("pf") or {})
            pf_block.setdefault("method", "newton_raphson")
            pf_block.setdefault("tol", 1e-12)
            pf_block["exact_jacobian"] = True
            cfg["pf"] = pf_block
            sv = dict(cfg.get("solver") or {})
            sv["t_end_s"] = t_end_s
            sv["omp_threads"] = threads_per_worker
            sv.setdefault("save_every_k_steps", 20)
            sv["stop_on_failure"] = True
            # Lossless acceleration only: Jacobian coloring + multi-thread OpenMP is bit-exact (0.0e+00 vs legacy)
            # and faster on Kundur6 cases than approximate Jacobian reuse.
            sv["jacobian_coloring"] = bool(fast_mode)
            sv["jacobian_reuse"] = False
            sv["warm_start"] = False
            cfg["solver"] = sv
            if method_name == "fixed":
                cfg["method"] = {
                    "name": "fixed",
                    "gfm_family": str((cfg.get("method") or {}).get("gfm_family", "coordinated")),
                }
            else:
                meth = dict(cfg.get("method") or {})
                meth["name"] = method_name
                cfg["method"] = meth
            return cfg

        pri_cfg = _prep_cfg(primary_method, "pri")
        base_cfg = _prep_cfg("fixed", "fixed_gfl") if run_pair else None

        coordinator = threading.Thread(
            target=self._run_simulation_coordinator,
            args=(job, case_dir, pri_cfg, base_cfg, start_paused),
            daemon=True,
        )
        coordinator.start()
        return job.public_summary()

    def _run_one_sim_track(
        self,
        job: ManagedJob,
        track_name: str,
        case_dir: Path,
        cfg: Dict[str, Any],
        start_paused: bool,
        t_wall0: float,
        track_progress: Dict[str, float],
        track_results: Dict[str, Dict[str, Any]],
    ) -> None:
        buf = job.tracks[track_name]
        cmd_q = job.cmd_queues[track_name]
        out_dir = _make_exclusive_run_dir(str(cfg.get("study_id", f"{job.case_id}_{track_name}")))
        study_path = out_dir / "study_config.json"
        with study_path.open("x", encoding="utf-8") as fp:
            json.dump(cfg, fp, indent=2)

        solver_cfg = cfg.get("solver", {})
        t_end_s = max(1e-4, float(solver_cfg.get("t_end_s", 10.0)))
        dt_nom = max(1e-5, float(solver_cfg.get("dt_s", 0.001)))
        integrator = str(solver_cfg.get("integrator", "trapezoidal"))
        sample_dt = max(0.02, min(0.5, t_end_s / 600.0))

        playing = not start_paused
        paused_sent = False

        effective_case_dir = case_dir
        dev_ov = cfg.get("pro_device_overrides")
        if isinstance(dev_ov, dict) and dev_ov and track_name == "primary":
            ov_dir = out_dir / "_case_override"
            ov_dir.mkdir(parents=True, exist_ok=True)
            (ov_dir / "network.json").write_text(
                (case_dir / "network.json").read_text(encoding="utf-8"), encoding="utf-8"
            )
            base_dev_raw = json.loads((case_dir / "devices.json").read_text(encoding="utf-8"))
            patched_dev, _ = _apply_params_to_configs(base_dev_raw, {}, {k: float(v) for k, v in dev_ov.items()})
            (ov_dir / "devices.json").write_text(json.dumps(patched_dev, indent=2), encoding="utf-8")
            effective_case_dir = ov_dir

        try:
            with HybridSession(effective_case_dir, study_path, out_dir) as sess:
                init_snap = sess.snapshot()
                delta0 = buf.append_snapshot(init_snap)
                if delta0:
                    self.broadcast(
                        {
                            "type": "job_telemetry",
                            "job_id": job.job_id,
                            "track": track_name,
                            "point": delta0,
                            "snapshot": init_snap if track_name == "primary" else None,
                            "mode_intervals": buf.current_intervals() if track_name == "primary" else None,
                        }
                    )

                last_emit_wall = time.perf_counter()
                next_sample_t = sample_dt

                while not job.cancel_event.is_set():
                    # Process interactive commands (Pause, Play, Step, Inject Event, Switch IBR, SSSA)
                    step_budget = 0
                    while True:
                        try:
                            cmd, payload = cmd_q.get_nowait()
                        except queue.Empty:
                            break
                        if cmd == "pause":
                            playing = False
                            paused_sent = False
                        elif cmd == "resume":
                            playing = True
                            paused_sent = False
                            if track_name == "primary":
                                with job.lock:
                                    if job.status == "paused":
                                        job.status = "running"
                                        job.stage = "กำลังจำลองต่อ..."
                                self.broadcast({"type": "job_update", "job": job.public_summary()})
                        elif cmd == "step":
                            playing = False
                            step_budget += max(1, int(payload or 10))
                        elif cmd == "apply_event":
                            ev = dict(payload or {})
                            ev["t_s"] = sess.time
                            sess.apply_event(ev)
                            snap_ev = sess.snapshot()
                            delta_ev = buf.append_snapshot(snap_ev)
                            self.broadcast(
                                {
                                    "type": "job_telemetry",
                                    "job_id": job.job_id,
                                    "track": track_name,
                                    "point": delta_ev or None,
                                    "snapshot": snap_ev if track_name == "primary" else None,
                                    "mode_intervals": buf.current_intervals() if track_name == "primary" else None,
                                }
                            )
                        elif cmd == "switch_ibr" and track_name == "primary":
                            pl = dict(payload or {})
                            sess.try_switch_ibr_mode(
                                int(pl["ibr_index"]),
                                int(pl["target_mode"]),
                                evidence=str(pl.get("evidence", "gui_live_override")),
                            )
                            snap_sw = sess.snapshot()
                            buf.append_snapshot(snap_sw)
                            self.broadcast(
                                {
                                    "type": "job_telemetry",
                                    "job_id": job.job_id,
                                    "track": "primary",
                                    "snapshot": snap_sw,
                                    "mode_intervals": buf.current_intervals(),
                                }
                            )
                        elif cmd == "close_sg" and track_name == "primary":
                            sess.try_close_sg(int(payload or 0))
                            snap_cl = sess.snapshot()
                            buf.append_snapshot(snap_cl)
                            self.broadcast(
                                {
                                    "type": "job_telemetry",
                                    "job_id": job.job_id,
                                    "track": "primary",
                                    "snapshot": snap_cl,
                                    "mode_intervals": buf.current_intervals(),
                                }
                            )
                        elif cmd == "evaluate_sssa" and track_name == "primary":
                            res_sssa = sess.evaluate_sssa()
                            with job.lock:
                                job.latest_sssa = res_sssa
                            self.broadcast(
                                {
                                    "type": "job_sssa",
                                    "job_id": job.job_id,
                                    "t_s": sess.time,
                                    "sssa": res_sssa,
                                }
                            )

                    if sess.halted or sess.time >= t_end_s - 1e-12:
                        break

                    if not playing and step_budget == 0:
                        if track_name == "primary" and not paused_sent:
                            paused_sent = True
                            with job.lock:
                                if job.status == "running":
                                    job.status = "paused"
                                    job.stage = f"พักชั่วคราวที่ t = {sess.time:.3f} s"
                            self.broadcast({"type": "job_update", "job": job.public_summary()})
                        time.sleep(0.03)
                        continue

                    n_burst = step_budget if step_budget > 0 else (50 if dt_nom <= 0.0005 else 25)
                    for _ in range(n_burst):
                        if job.cancel_event.is_set() or sess.halted or sess.time >= t_end_s - 1e-12:
                            break
                        rem = t_end_s - sess.time
                        if integrator != "adaptive_trapezoidal" and rem < dt_nom - 1e-12:
                            sess.step(rem)
                        elif integrator == "adaptive_trapezoidal":
                            sess.step(rem if rem < float(solver_cfg.get("adaptive_dt_max_s", 0.01)) else 0.0)
                        else:
                            sess.step(0.0)

                    now_wall = time.perf_counter()
                    if (
                        step_budget > 0
                        or sess.time >= next_sample_t
                        or (now_wall - last_emit_wall) >= 0.14
                        or sess.halted
                    ):
                        snap = sess.snapshot()
                        delta = buf.append_snapshot(snap)
                        frac = min(1.0, max(0.0, snap["t_s"] / t_end_s))
                        track_progress[track_name] = frac

                        if delta:
                            self.broadcast(
                                {
                                    "type": "job_telemetry",
                                    "job_id": job.job_id,
                                    "track": track_name,
                                    "point": delta,
                                    "snapshot": snap if track_name == "primary" else None,
                                    "mode_intervals": buf.current_intervals() if track_name == "primary" else None,
                                }
                            )

                        if track_name == "primary" or (now_wall - last_emit_wall) >= 0.25:
                            avg_frac = sum(track_progress.values()) / max(1, len(track_progress))
                            elapsed = now_wall - t_wall0
                            eta = (elapsed / avg_frac - elapsed) if avg_frac > 0.01 else None
                            with job.lock:
                                if track_name == "primary":
                                    job.t_s = float(snap["t_s"])
                                    job.f_sys_hz = float(snap["f_sys_hz"])
                                    job.v_min_pu = float(snap["v_min_pu"])
                                    job.n_gfm = sum(
                                        1 for r in snap.get("ibrs", []) if int(r.get("mode", 0)) == 1
                                    )
                                    job.n_ibr = len(snap.get("ibrs", []))
                                job.pct = avg_frac * 100.0
                                job.elapsed_s = elapsed
                                job.eta_s = eta
                                if job.status == "running":
                                    job.stage = (
                                        f"จำลองขนาน Adaptive + Fixed-GFL ({job.cpu_threads} threads)"
                                        if job.compare_fixed
                                        else f"กำลังจำลอง ({job.cpu_threads} threads)"
                                    )
                            self.broadcast({"type": "job_update", "job": job.public_summary()})

                        last_emit_wall = now_wall
                        while next_sample_t <= sess.time:
                            next_sample_t += sample_dt

                if not job.cancel_event.is_set() and not sess.halted:
                    sess.run_to(t_end_s)

                final_snap = sess.snapshot()
                delta_f = buf.append_snapshot(final_snap)
                buf.converged = bool(sess.converged and not job.cancel_event.is_set())
                if sess.halted:
                    buf.halted_at_t = float(final_snap["t_s"])
                track_progress[track_name] = 1.0
                if delta_f:
                    self.broadcast(
                        {
                            "type": "job_telemetry",
                            "job_id": job.job_id,
                            "track": track_name,
                            "point": delta_f,
                            "snapshot": final_snap if track_name == "primary" else None,
                            "mode_intervals": buf.current_intervals() if track_name == "primary" else None,
                        }
                    )
                sess.finalize()
                run_id = _safe_run_id(out_dir)
                self.store.invalidate(run_id)
                track_results[track_name] = {
                    "run_id": run_id,
                    "converged": bool(sess.converged and not job.cancel_event.is_set()),
                    "halted": bool(sess.halted),
                    "t_s": float(final_snap["t_s"]),
                    "error": None,
                }
        except Exception as exc:
            track_progress[track_name] = 1.0
            track_results[track_name] = {
                "run_id": None,
                "converged": False,
                "halted": True,
                "t_s": buf.t[-1] if buf.t else 0.0,
                "error": str(exc),
            }

    def _run_simulation_coordinator(
        self,
        job: ManagedJob,
        case_dir: Path,
        pri_cfg: Dict[str, Any],
        base_cfg: Optional[Dict[str, Any]],
        start_paused: bool,
    ) -> None:
        t_wall0 = time.perf_counter()
        track_progress: Dict[str, float] = {"primary": 0.0}
        track_results: Dict[str, Dict[str, Any]] = {}
        workers: List[threading.Thread] = []

        t_pri = threading.Thread(
            target=self._run_one_sim_track,
            args=(job, "primary", case_dir, pri_cfg, start_paused, t_wall0, track_progress, track_results),
            daemon=True,
        )
        workers.append(t_pri)

        if base_cfg is not None:
            track_progress["baseline"] = 0.0
            t_base = threading.Thread(
                target=self._run_one_sim_track,
                args=(job, "baseline", case_dir, base_cfg, start_paused, t_wall0, track_progress, track_results),
                daemon=True,
            )
            workers.append(t_base)

        for w in workers:
            w.start()
        for w in workers:
            w.join()

        elapsed_s = round(time.perf_counter() - t_wall0, 2)
        pri_res = track_results.get("primary", {})
        base_res = track_results.get("baseline")

        if job.cancel_event.is_set():
            with job.lock:
                job.status = "cancelled"
                job.stage = "ยกเลิกโดยผู้ใช้"
                job.elapsed_s = elapsed_s
                job.eta_s = 0.0
                job.result = {
                    "primary_run_id": pri_res.get("run_id"),
                    "baseline_run_id": base_res.get("run_id") if base_res else None,
                    "primary_summary": pri_res,
                    "baseline_summary": base_res,
                }
            self.broadcast({"type": "job_cancelled", "job": job.public_summary()})
            return

        if pri_res.get("error"):
            with job.lock:
                job.status = "failed"
                job.error = str(pri_res["error"])
                job.stage = "เกิดข้อผิดพลาด"
                job.elapsed_s = elapsed_s
                job.eta_s = 0.0
            self.broadcast({"type": "job_failed", "job": job.public_summary()})
            return

        cat = self.build_catalog()
        with job.lock:
            job.status = "completed"
            job.pct = 100.0
            job.elapsed_s = elapsed_s
            job.eta_s = 0.0
            job.stage = "เสร็จสมบูรณ์"
            job.result = {
                "primary_run_id": pri_res.get("run_id"),
                "baseline_run_id": base_res.get("run_id") if base_res else None,
                "primary_summary": pri_res,
                "baseline_summary": base_res,
            }
        self.broadcast({"type": "job_completed", "job": job.public_summary(), "runs": cat["runs"]})

    def start_ratio_job(self, ratio_request: Dict[str, Any]) -> Dict[str, Any]:
        case_id = str(ratio_request.get("case_id", "ne39_5sg5ibr"))
        shares = [float(x) for x in ratio_request.get("shares_pct", [0.0, 10.0, 20.0, 50.0, 100.0])]
        job_id = f"ratio_{uuid.uuid4().hex[:8]}"
        job = ManagedJob(
            job_id=job_id,
            kind="ratio_sweep",
            title=f"GFM:GFL Ratio · {case_id} ({len(shares)} จุด)",
            case_id=case_id,
            status="running",
            stage=f"กำลังเริ่มวิเคราะห์ขนานบน {self.cpu_count} CPU threads...",
            done=0,
            total=max(1, len(shares)),
            cpu_threads=self.cpu_count,
        )
        self._register(job)
        self.broadcast({"type": "job_update", "job": job.public_summary()})

        def _worker() -> None:
            t0 = time.perf_counter()

            def _emit(ev: Dict[str, Any]) -> None:
                done = int(ev.get("done", 0))
                total = max(1, int(ev.get("total", len(shares))))
                with job.lock:
                    job.done = done
                    job.total = total
                    job.pct = (done / total) * 100.0
                    job.stage = str(ev.get("stage", "running"))
                    job.elapsed_s = float(ev.get("elapsed_s", time.perf_counter() - t0))
                    job.eta_s = ev.get("eta_s")
                    if "points" in ev:
                        job.partial_report = {
                            "points": list(ev.get("points") or []),
                            "critical_scr": list(ev.get("critical_scr") or []),
                        }
                self.broadcast(
                    {
                        "type": "job_update",
                        "job": job.public_summary(),
                        "report": job.partial_report,
                    }
                )

            try:
                res = run_ratio_sweep_sync(ratio_request, _emit, job.cancel_event)
                elapsed_s = round(time.perf_counter() - t0, 2)
                if job.cancel_event.is_set():
                    with job.lock:
                        job.status = "cancelled"
                        job.stage = "ยกเลิกโดยผู้ใช้"
                        job.elapsed_s = elapsed_s
                        job.eta_s = 0.0
                    self.broadcast({"type": "job_cancelled", "job": job.public_summary()})
                    return

                cat = self.build_catalog()
                with job.lock:
                    job.status = "completed"
                    job.pct = 100.0
                    job.done = job.total
                    job.elapsed_s = elapsed_s
                    job.eta_s = 0.0
                    job.stage = "เสร็จสมบูรณ์"
                    job.partial_report = res["report"]
                    job.result = {"run_id": res["run_id"], "report": res["report"]}
                self.broadcast(
                    {
                        "type": "job_completed",
                        "job": job.public_summary(),
                        "report": res["report"],
                        "runs": cat["runs"],
                    }
                )
            except Exception as exc:
                with job.lock:
                    job.status = "failed"
                    job.error = str(exc)
                    job.stage = "เกิดข้อผิดพลาด"
                    job.elapsed_s = round(time.perf_counter() - t0, 2)
                self.broadcast({"type": "job_failed", "job": job.public_summary()})

        threading.Thread(target=_worker, daemon=True).start()
        return job.public_summary()

    def start_sssa_sweep_job(self, req: Dict[str, Any]) -> Dict[str, Any]:
        case_id = str(req.get("case_id", "ne39_5sg5ibr"))
        sweep_param = str(req.get("sweep_param", "k_z"))
        job_id = f"sssa_{uuid.uuid4().hex[:8]}"
        job = ManagedJob(
            job_id=job_id,
            kind="sssa_sweep",
            title=f"Root-Locus ({sweep_param}) · {case_id}",
            case_id=case_id,
            status="running",
            stage=f"กำลังเริ่มคำนวณ Root-Locus ขนาน ({self.cpu_count} threads)...",
            cpu_threads=self.cpu_count,
        )
        self._register(job)
        self.broadcast({"type": "job_update", "job": job.public_summary()})

        def _worker() -> None:
            t0 = time.perf_counter()

            def _emit(ev: Dict[str, Any]) -> None:
                done = int(ev.get("done", 0))
                total = max(1, int(ev.get("total", 1)))
                with job.lock:
                    job.done = done
                    job.total = total
                    job.pct = (done / total) * 100.0
                    job.stage = str(ev.get("stage", "running"))
                    job.elapsed_s = float(ev.get("elapsed_s", time.perf_counter() - t0))
                    job.eta_s = ev.get("eta_s")
                    job.partial_report = {"steps": ev.get("steps", []), "case_id": case_id, "sweep_param": sweep_param}
                self.broadcast({"type": "job_update", "job": job.public_summary(), "report": job.partial_report})

            try:
                rep = run_root_locus_sweep_sync(req, _emit, job.cancel_event)
                elapsed_s = round(time.perf_counter() - t0, 2)
                if job.cancel_event.is_set():
                    with job.lock:
                        job.status = "cancelled"
                        job.stage = "ยกเลิกโดยผู้ใช้"
                        job.elapsed_s = elapsed_s
                        job.eta_s = 0.0
                    self.broadcast({"type": "job_cancelled", "job": job.public_summary()})
                    return
                with job.lock:
                    job.status = "completed"
                    job.pct = 100.0
                    job.elapsed_s = elapsed_s
                    job.eta_s = 0.0
                    job.stage = "เสร็จสมบูรณ์"
                    job.partial_report = rep
                    job.result = {"report": rep}
                self.broadcast({"type": "job_completed", "job": job.public_summary(), "report": rep})
            except Exception as exc:
                with job.lock:
                    job.status = "failed"
                    job.error = str(exc)
                    job.stage = "เกิดข้อผิดพลาด"
                    job.elapsed_s = round(time.perf_counter() - t0, 2)
                self.broadcast({"type": "job_failed", "job": job.public_summary()})

        threading.Thread(target=_worker, daemon=True).start()
        return job.public_summary()

    def start_optimizer_job(self, req: Dict[str, Any]) -> Dict[str, Any]:
        _assert_safe_text(json.dumps(req))
        case_id = str(req.get("case_id", "ieee9_hybrid"))
        algo = str(req.get("algorithm", "nsga2")).upper()
        job_id = f"opt_{uuid.uuid4().hex[:8]}"
        job = ManagedJob(
            job_id=job_id,
            kind="optimizer",
            title=f"Real-DAE {algo} · {case_id}",
            case_id=case_id,
            status="running",
            stage=f"กำลังเริ่มจูนพารามิเตอร์ {algo} บน DAE C++17 จริง ({self.cpu_count} threads)...",
            cpu_threads=self.cpu_count,
        )
        self._register(job)
        self.broadcast({"type": "job_update", "job": job.public_summary()})

        def _worker() -> None:
            t0 = time.perf_counter()

            def _emit(ev: Dict[str, Any]) -> None:
                done = int(ev.get("done", 0))
                total = max(1, int(ev.get("total", 1)))
                with job.lock:
                    job.done = done
                    job.total = total
                    job.pct = min(100.0, (done / total) * 100.0)
                    job.stage = str(ev.get("stage", "running"))
                    job.elapsed_s = float(ev.get("elapsed_s", time.perf_counter() - t0))
                    job.eta_s = ev.get("eta_s")
                    if "report" in ev:
                        job.partial_report = ev["report"]
                self.broadcast({"type": "job_update", "job": job.public_summary(), "report": job.partial_report})

            try:
                rep = run_optimizer_sync(req, _emit, job.cancel_event)
                elapsed_s = round(time.perf_counter() - t0, 2)
                if job.cancel_event.is_set():
                    with job.lock:
                        job.status = "cancelled"
                        job.stage = "ยกเลิกโดยผู้ใช้"
                        job.elapsed_s = elapsed_s
                        job.eta_s = 0.0
                        job.partial_report = rep
                    self.broadcast({"type": "job_cancelled", "job": job.public_summary(), "report": rep})
                    return
                with job.lock:
                    job.status = "completed"
                    job.pct = 100.0
                    job.done = job.total
                    job.elapsed_s = elapsed_s
                    job.eta_s = 0.0
                    job.stage = "เสร็จสมบูรณ์"
                    job.partial_report = rep
                    job.result = {"report": rep}
                self.broadcast({"type": "job_completed", "job": job.public_summary(), "report": rep})
            except Exception as exc:
                with job.lock:
                    job.status = "failed"
                    job.error = str(exc)
                    job.stage = "เกิดข้อผิดพลาด"
                    job.elapsed_s = round(time.perf_counter() - t0, 2)
                self.broadcast({"type": "job_failed", "job": job.public_summary()})

        threading.Thread(target=_worker, daemon=True).start()
        return job.public_summary()

    def start_contingency_job(self, req: Dict[str, Any]) -> Dict[str, Any]:
        _assert_safe_text(json.dumps(req))
        case_id = str(req.get("case_id", "ne39_5sg5ibr"))
        job_id = f"cont_{uuid.uuid4().hex[:8]}"
        job = ManagedJob(
            job_id=job_id,
            kind="contingency",
            title=f"N-1 & CCT Scan · {case_id}",
            case_id=case_id,
            status="running",
            stage=f"กำลังเริ่มสแกน N-1 & CCT ขนาน ({self.cpu_count} threads)...",
            cpu_threads=self.cpu_count,
        )
        self._register(job)
        self.broadcast({"type": "job_update", "job": job.public_summary()})

        def _worker() -> None:
            t0 = time.perf_counter()

            def _emit(ev: Dict[str, Any]) -> None:
                done = int(ev.get("done", 0))
                total = max(1, int(ev.get("total", 1)))
                with job.lock:
                    job.done = done
                    job.total = total
                    job.pct = min(100.0, (done / total) * 100.0)
                    job.stage = str(ev.get("stage", "running"))
                    job.elapsed_s = float(ev.get("elapsed_s", time.perf_counter() - t0))
                    job.eta_s = ev.get("eta_s")
                    if "report" in ev:
                        job.partial_report = ev["report"]
                self.broadcast({"type": "job_update", "job": job.public_summary(), "report": job.partial_report})

            try:
                rep = run_contingency_scan_sync(req, _emit, job.cancel_event)
                elapsed_s = round(time.perf_counter() - t0, 2)
                if job.cancel_event.is_set():
                    with job.lock:
                        job.status = "cancelled"
                        job.stage = "ยกเลิกโดยผู้ใช้"
                        job.elapsed_s = elapsed_s
                        job.eta_s = 0.0
                        job.partial_report = rep
                    self.broadcast({"type": "job_cancelled", "job": job.public_summary(), "report": rep})
                    return
                with job.lock:
                    job.status = "completed"
                    job.pct = 100.0
                    job.done = job.total
                    job.elapsed_s = elapsed_s
                    job.eta_s = 0.0
                    job.stage = "เสร็จสมบูรณ์"
                    job.partial_report = rep
                    job.result = {"report": rep}
                self.broadcast({"type": "job_completed", "job": job.public_summary(), "report": rep})
            except Exception as exc:
                with job.lock:
                    job.status = "failed"
                    job.error = str(exc)
                    job.stage = "เกิดข้อผิดพลาด"
                    job.elapsed_s = round(time.perf_counter() - t0, 2)
                self.broadcast({"type": "job_failed", "job": job.public_summary()})

        threading.Thread(target=_worker, daemon=True).start()
        return job.public_summary()

    def control_job(self, job_id: str, command: str, payload: Any = None) -> Dict[str, Any]:
        with self._lock:
            job = self._jobs.get(job_id)
        if not job:
            raise KeyError(f"Job not found: {job_id}")
        if command == "cancel":
            job.cancel_event.set()
            for q in job.cmd_queues.values():
                q.put(("resume", None))
            return job.public_summary()

        # Route interactive commands to live tracks
        if command in ("pause", "resume", "step", "apply_event"):
            for q in job.cmd_queues.values():
                q.put((command, payload))
        elif command in ("switch_ibr", "close_sg", "evaluate_sssa"):
            pri_q = job.cmd_queues.get("primary")
            if pri_q is not None:
                pri_q.put((command, payload))
        else:
            raise ValueError(f"Unsupported control command: {command}")
        return job.public_summary()
