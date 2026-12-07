"""Async Python WebSocket + HTTP Bridge for GridFormLab-Hybrid GUI."""

from __future__ import annotations

import argparse
import asyncio
import json
import threading
from dataclasses import dataclass, field
from http import HTTPStatus
from pathlib import Path
from typing import Any, Dict, Optional, Set

import websockets
from websockets.asyncio.server import ServerConnection, serve
from websockets.datastructures import Headers
from websockets.http11 import Request, Response

from backend import REPO_ROOT
from backend.case_importer import get_import_templates, parse_csv_case, parse_matpower_m, save_custom_case_sync
from backend.case_parser import get_case_topology, list_cases, list_runs, list_studies
from backend.job_manager import JobManager
from backend.latex_exporter import generate_latex_table
from backend.optimizer_engine import build_autotune_request, get_param_specs
from backend.optimizer_presets import (
    delete_custom_preset,
    list_optimizer_presets,
    save_custom_config_preset,
    save_tuned_profile,
)
from backend.protocol import WsErrorPayload, dumps_safe, pack_binary_frame
from backend.session_manager import (
    LiveSessionWorker,
    run_ratio_sweep_sync,
    run_study_batch_sync,
    save_study_copy_sync,
    solve_pf_benchmark,
)
from backend.sssa_lab import run_sssa_modal_sync
from backend.trajectory_store import TrajectoryStore
from gfl_hybrid.session import list_methods, list_solvers


@dataclass(eq=False)
class ConnectionState:
    ws: ServerConnection
    store: TrajectoryStore
    loop: asyncio.AbstractEventLoop
    live_worker: Optional[LiveSessionWorker] = None
    active_job_cancel: Optional[threading.Event] = None
    send_lock: asyncio.Lock = field(default_factory=asyncio.Lock)

    async def send_json(self, payload: Dict[str, Any]) -> None:
        text = dumps_safe(payload)
        async with self.send_lock:
            await self.ws.send(text)

    async def send_bytes(self, frame: bytes) -> None:
        async with self.send_lock:
            await self.ws.send(frame)

    def emit_background(self, payload: Dict[str, Any]) -> None:
        def _schedule() -> None:
            async def _send() -> None:
                try:
                    await self.send_json(payload)
                except Exception:
                    pass

            asyncio.create_task(_send())

        self.loop.call_soon_threadsafe(_schedule)

    def stop_live(self) -> None:
        if self.active_job_cancel is not None:
            self.active_job_cancel.set()
        if self.live_worker is not None:
            self.live_worker.stop()
            self.live_worker = None


class HybridWsApp:
    """Stateful WebSocket dispatcher sharing an LRU trajectory store and persistent JobManager across clients."""

    def __init__(self) -> None:
        self.store = TrajectoryStore(max_cached=8)
        self._clients: Set[ConnectionState] = set()
        self._clients_lock = threading.Lock()
        self.jobs = JobManager(
            store=self.store,
            broadcast=self.broadcast_json,
            build_catalog=self.build_catalog,
        )

    def broadcast_json(self, payload: Dict[str, Any]) -> None:
        with self._clients_lock:
            targets = list(self._clients)
        for client in targets:
            client.emit_background(payload)

    def build_catalog(self) -> Dict[str, Any]:
        return {
            "solvers": list_solvers(),
            "methods": list_methods(),
            "cases": list_cases(),
            "studies": list_studies(),
            "runs": list_runs(),
        }

    def process_http_request(self, _connection: ServerConnection, request: Request) -> Optional[Response]:
        """Serve HTTP /health and accept WebSocket upgrades on /ws or /."""
        if request.path == "/health":
            body = dumps_safe(
                {
                    "status": "ok",
                    "service": "gridformlab-pro-ws",
                    "websockets_version": websockets.__version__,
                    "repo_root": str(REPO_ROOT),
                }
            ).encode("utf-8")
            headers = Headers(
                [
                    ("Content-Type", "application/json; charset=utf-8"),
                    ("Access-Control-Allow-Origin", "*"),
                    ("Cache-Control", "no-store"),
                ]
            )
            return Response(HTTPStatus.OK, "OK", headers, body)
        return None

    async def handle_connection(self, ws: ServerConnection) -> None:
        loop = asyncio.get_running_loop()
        state = ConnectionState(ws=ws, store=self.store, loop=loop)
        with self._clients_lock:
            self._clients.add(state)
        try:
            async for raw_msg in ws:
                if isinstance(raw_msg, bytes):
                    continue
                req_id = ""
                try:
                    msg = json.loads(raw_msg)
                    req_id = str(msg.get("req_id", ""))
                    mtype = str(msg.get("type", ""))

                    if mtype == "ping":
                        await state.send_json({"type": "pong", "req_id": req_id, "ts": msg.get("ts")})
                    elif mtype == "get_catalog":
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "catalog", "req_id": req_id, **cat})
                    elif mtype == "get_topology":
                        case_id = str(msg["case_id"])
                        topo = await asyncio.to_thread(get_case_topology, case_id)
                        await state.send_json({"type": "topology", "req_id": req_id, "topology": topo})
                    elif mtype == "solve_pf":
                        case_id = str(msg["case_id"])
                        methods = msg.get("methods")
                        tol = float(msg.get("tol", 1e-12))
                        gs_accel = float(msg.get("gs_accel", 1.25))
                        flat_start = bool(msg.get("flat_start", True))
                        load_scale = float(msg.get("load_scale", 1.0))

                        def _emit_pf_prog(ev: Dict[str, Any]) -> None:
                            state.emit_background({"type": "pf_progress", "req_id": req_id, **ev})

                        res = await asyncio.to_thread(
                            solve_pf_benchmark,
                            case_id,
                            methods,
                            tol,
                            gs_accel,
                            flat_start,
                            load_scale,
                            _emit_pf_prog,
                        )
                        await state.send_json({"type": "pf_result", "req_id": req_id, **res})
                    elif mtype == "load_run":
                        run_id = str(msg["run_id"])
                        run_obj = await asyncio.to_thread(self.store.get, run_id)
                        ratio_p = REPO_ROOT / "runs" / Path(run_id) / "gfm_gfl_ratio_results.json"
                        if ratio_p.exists() and not run_obj.columns:
                            ratio_data = json.loads(ratio_p.read_text(encoding="utf-8"))
                            study_cfg_p = REPO_ROOT / "runs" / Path(run_id) / "study_config.json"
                            study_cfg = (
                                json.loads(study_cfg_p.read_text(encoding="utf-8")) if study_cfg_p.exists() else None
                            )
                            await state.send_json(
                                {
                                    "type": "ratio_metadata",
                                    "req_id": req_id,
                                    "run_id": run_id,
                                    "report": ratio_data,
                                    "study_config": study_cfg,
                                }
                            )
                        else:
                            await state.send_json(
                                {
                                    "type": "run_metadata",
                                    "req_id": req_id,
                                    "metadata": run_obj.metadata(),
                                }
                            )
                    elif mtype == "query_trajectory":
                        run_id = str(msg["run_id"])
                        columns = [str(c) for c in msg.get("columns", [])]
                        t_min = msg.get("t_min")
                        t_max = msg.get("t_max")
                        max_points = int(msg.get("max_points", 1200))
                        hdr, arrays = await asyncio.to_thread(
                            self.store.query_columns,
                            run_id,
                            columns,
                            float(t_min) if t_min is not None else None,
                            float(t_max) if t_max is not None else None,
                            max_points,
                        )
                        hdr["type"] = "trajectory_binary"
                        hdr["req_id"] = req_id
                        hdr["slot"] = str(msg.get("slot", "primary"))
                        await state.send_bytes(pack_binary_frame(hdr, arrays))
                    elif mtype == "cancel_job":
                        if state.active_job_cancel is not None:
                            state.active_job_cancel.set()
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "run_study_batch":
                        study_cfg = dict(msg["study_config"])
                        cancel_evt = threading.Event()
                        state.active_job_cancel = cancel_evt

                        def _emit_job_prog(ev: Dict[str, Any]) -> None:
                            state.emit_background({"type": "job_progress", "req_id": req_id, **ev})

                        try:
                            res = await asyncio.to_thread(
                                run_study_batch_sync, study_cfg, self.store, _emit_job_prog, cancel_evt
                            )
                        finally:
                            state.active_job_cancel = None
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "job_complete", "req_id": req_id, **res, "runs": cat["runs"]})
                    elif mtype == "run_ratio_sweep":
                        ratio_req = dict(msg["ratio_request"])
                        cancel_evt = threading.Event()
                        state.active_job_cancel = cancel_evt

                        def _emit_ratio_prog(ev: Dict[str, Any]) -> None:
                            state.emit_background({"type": "ratio_progress", "req_id": req_id, **ev})

                        try:
                            res = await asyncio.to_thread(run_ratio_sweep_sync, ratio_req, _emit_ratio_prog, cancel_evt)
                        finally:
                            state.active_job_cancel = None
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "ratio_complete", "req_id": req_id, **res, "runs": cat["runs"]})
                    elif mtype == "save_study_copy":
                        res = await asyncio.to_thread(
                            save_study_copy_sync,
                            str(msg["filename_stem"]),
                            dict(msg["study_config"]),
                        )
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "study_saved", "req_id": req_id, **res, "studies": cat["studies"]})
                    elif mtype == "get_import_templates":
                        tmpls = await asyncio.to_thread(get_import_templates)
                        await state.send_json({"type": "import_templates", "req_id": req_id, **tmpls})
                    elif mtype == "parse_case_import":
                        fmt = str(msg.get("format", "matpower")).lower()
                        if fmt == "matpower":
                            prev = await asyncio.to_thread(
                                parse_matpower_m, str(msg.get("text", "")), str(msg.get("case_id", ""))
                            )
                        elif fmt == "csv":
                            prev = await asyncio.to_thread(
                                parse_csv_case,
                                str(msg.get("buses_csv", "")),
                                str(msg.get("branches_csv", "")),
                                str(msg.get("devices_csv", "")),
                                case_id=str(msg.get("case_id", "custom_csv_case")) or "custom_csv_case",
                                base_mva=float(msg.get("base_mva", 100.0)),
                                f_base_hz=float(msg.get("f_base_hz", 60.0)),
                            )
                        else:
                            raise ValueError(f"Unsupported import format: {fmt}")
                        await state.send_json({"type": "case_import_preview", "req_id": req_id, "preview": prev})
                    elif mtype == "save_custom_case":
                        res = await asyncio.to_thread(
                            save_custom_case_sync,
                            dict(msg["case_spec"]),
                            bool(msg.get("allow_update_custom", False)),
                        )
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "custom_case_saved", "req_id": req_id, **res, "cases": cat["cases"]})
                    elif mtype == "start_live_session":
                        state.stop_live()
                        case_id = str(msg["case_id"])
                        study_cfg = dict(msg["study_config"])
                        worker = LiveSessionWorker(
                            case_id=case_id,
                            study_config=study_cfg,
                            loop=loop,
                            emit=state.emit_background,
                            store=self.store,
                        )
                        state.live_worker = worker
                        worker.start()
                        await state.send_json({"type": "live_started", "req_id": req_id, "case_id": case_id})
                    elif mtype == "session_pause":
                        if state.live_worker:
                            state.live_worker.send_cmd("pause")
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_resume":
                        if state.live_worker:
                            state.live_worker.send_cmd("play")
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_step":
                        if state.live_worker:
                            state.live_worker.send_cmd("step", int(msg.get("n_steps", 10)))
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_apply_event":
                        if state.live_worker:
                            state.live_worker.send_cmd("apply_event", msg.get("event"))
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_switch_ibr":
                        if state.live_worker:
                            state.live_worker.send_cmd(
                                "switch_ibr",
                                {
                                    "ibr_index": int(msg["ibr_index"]),
                                    "target_mode": int(msg["target_mode"]),
                                    "evidence": str(msg.get("evidence", "gui_live_override")),
                                },
                            )
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_evaluate_sssa":
                        if state.live_worker:
                            state.live_worker.send_cmd("evaluate_sssa")
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "session_close_sg":
                        if state.live_worker:
                            state.live_worker.send_cmd("close_sg", {"sg_index": int(msg["sg_index"])})
                        await state.send_json({"type": "ok", "req_id": req_id})
                    elif mtype == "list_jobs":
                        await state.send_json(
                            {
                                "type": "jobs_snapshot",
                                "req_id": req_id,
                                "jobs": self.jobs.list_jobs(),
                                "cpu_count": self.jobs.cpu_count,
                            }
                        )
                    elif mtype == "get_job_detail":
                        detail = await asyncio.to_thread(self.jobs.get_job_detail, str(msg["job_id"]))
                        await state.send_json({"type": "job_detail", "req_id": req_id, **detail})
                    elif mtype == "start_simulation_job":
                        job = await asyncio.to_thread(
                            self.jobs.start_simulation_job,
                            dict(msg["study_config"]),
                            compare_fixed=bool(msg.get("compare_fixed", True)),
                            fast_mode=bool(msg.get("fast_mode", True)),
                            start_paused=bool(msg.get("start_paused", False)),
                        )
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job})
                    elif mtype == "start_ratio_job":
                        job = await asyncio.to_thread(self.jobs.start_ratio_job, dict(msg["ratio_request"]))
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job})
                    elif mtype == "run_sssa_modal":
                        res = await asyncio.to_thread(
                            run_sssa_modal_sync,
                            str(msg.get("case_id", "ne39_5sg5ibr")),
                            gfm_indices=msg.get("gfm_indices"),
                            k_z=float(msg.get("k_z", 1.0)),
                            trip_sg_index=msg.get("trip_sg_index"),
                            solve_equil=bool(msg.get("solve_equil", True)),
                            zeta_target_pct=float(msg.get("zeta_target_pct", 5.0)),
                        )
                        await state.send_json({"type": "sssa_modal_result", "req_id": req_id, "report": res})
                    elif mtype == "start_sssa_sweep_job":
                        job = await asyncio.to_thread(self.jobs.start_sssa_sweep_job, dict(msg.get("sssa_request") or msg))
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job})
                    elif mtype == "get_optimizer_param_specs":
                        await state.send_json({"type": "optimizer_param_specs", "req_id": req_id, "specs": get_param_specs()})
                    elif mtype == "list_optimizer_presets":
                        presets = await asyncio.to_thread(list_optimizer_presets)
                        await state.send_json({"type": "optimizer_presets", "req_id": req_id, **presets})
                    elif mtype == "save_optimizer_preset":
                        item = await asyncio.to_thread(
                            save_custom_config_preset,
                            str(msg.get("name", "")),
                            str(msg.get("description", "")),
                            dict(msg.get("config") or {}),
                        )
                        presets = await asyncio.to_thread(list_optimizer_presets)
                        await state.send_json({"type": "optimizer_preset_saved", "req_id": req_id, "item": item, **presets})
                    elif mtype == "delete_optimizer_preset":
                        res = await asyncio.to_thread(
                            delete_custom_preset,
                            str(msg.get("preset_id", "")),
                            str(msg.get("bucket", "custom_configs")),
                        )
                        presets = await asyncio.to_thread(list_optimizer_presets)
                        await state.send_json({"type": "optimizer_preset_deleted", "req_id": req_id, **res, **presets})
                    elif mtype == "save_tuned_profile":
                        prof = await asyncio.to_thread(
                            save_tuned_profile,
                            str(msg.get("name", "")),
                            str(msg.get("case_id", "")),
                            str(msg.get("algorithm", "")),
                            dict(msg.get("trial") or {}),
                            msg.get("baseline"),
                            export_study_copy=bool(msg.get("export_study_copy", False)),
                        )
                        presets = await asyncio.to_thread(list_optimizer_presets)
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json(
                            {
                                "type": "tuned_profile_saved",
                                "req_id": req_id,
                                "profile": prof,
                                **presets,
                                "studies": cat["studies"],
                            }
                        )
                    elif mtype == "start_autotune_preset_job":
                        case_id = str(msg.get("case_id", "ne39_5sg5ibr"))
                        preset_id = str(msg.get("preset_id", "auto_fast"))
                        # Support both built-in 1-click presets and user-saved custom config presets
                        all_p = await asyncio.to_thread(list_optimizer_presets)
                        custom_match = next(
                            (c for c in all_p.get("custom_configs", []) if c.get("id") == preset_id), None
                        )
                        if custom_match is not None:
                            opt_req = dict(custom_match.get("config") or {})
                            opt_req["case_id"] = case_id
                            opt_req["preset_id"] = preset_id
                            opt_req["preset_name"] = custom_match.get("name", preset_id)
                        else:
                            opt_req = await asyncio.to_thread(build_autotune_request, case_id, preset_id)
                        job = await asyncio.to_thread(self.jobs.start_optimizer_job, opt_req)
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job, "resolved_request": opt_req})
                    elif mtype == "start_optimizer_job":
                        job = await asyncio.to_thread(self.jobs.start_optimizer_job, dict(msg.get("optimizer_request") or msg))
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job})
                    elif mtype == "start_contingency_job":
                        job = await asyncio.to_thread(self.jobs.start_contingency_job, dict(msg.get("contingency_request") or msg))
                        await state.send_json({"type": "job_started", "req_id": req_id, "job": job})
                    elif mtype == "export_latex_table":
                        tex = await asyncio.to_thread(
                            generate_latex_table,
                            str(msg.get("kind", "simulation")),
                            dict(msg.get("payload") or {}),
                        )
                        await state.send_json({"type": "latex_export", "req_id": req_id, "tex": tex})
                    elif mtype == "control_job":
                        job = await asyncio.to_thread(
                            self.jobs.control_job,
                            str(msg["job_id"]),
                            str(msg["command"]),
                            msg.get("payload"),
                        )
                        await state.send_json({"type": "job_controlled", "req_id": req_id, "job": job})
                    elif mtype == "session_stop":
                        state.stop_live()
                        cat = await asyncio.to_thread(self.build_catalog)
                        await state.send_json({"type": "live_stopped", "req_id": req_id, "runs": cat["runs"]})
                    else:
                        await state.send_json(
                            {"type": "error", "req_id": req_id, "code": "ERR_UNKNOWN_MSG", "message": f"Unknown message type: {mtype}"}
                        )
                except Exception as exc:
                    await state.ws.send(WsErrorPayload(req_id=req_id, message=str(exc)).to_json())
        finally:
            with self._clients_lock:
                self._clients.discard(state)
            state.stop_live()


async def run_server(host: str = "127.0.0.1", port: int = 8765) -> Any:
    app = HybridWsApp()
    server = await serve(
        app.handle_connection,
        host,
        port,
        process_request=app.process_http_request,
        max_size=16 * 1024 * 1024,
        ping_interval=20,
        ping_timeout=60,
    )
    return server


def main() -> None:
    parser = argparse.ArgumentParser(description="GridFormLab-Pro Python WebSocket Server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()

    async def _runner() -> None:
        server = await run_server(args.host, args.port)
        sockets = server.sockets
        actual_port = sockets[0].getsockname()[1] if sockets else args.port
        print(
            f"GridFormLab-Pro WebSocket listening on ws://{args.host}:{actual_port}/ws (health: http://{args.host}:{actual_port}/health)",
            flush=True,
        )
        await server.serve_forever()

    try:
        asyncio.run(_runner())
    except KeyboardInterrupt:
        print("\nServer stopped.", flush=True)


if __name__ == "__main__":
    main()
