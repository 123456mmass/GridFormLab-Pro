"""High-level pure-NumPy Python SDK and stateful Step-API Session."""

from __future__ import annotations

import ctypes
import json
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional

import numpy as np

from gfl_hybrid import _ffi
from gfl_hybrid.method_base import ActionQueue, PythonMethod


def list_solvers() -> Dict[str, List[str]]:
    return _ffi.consume_json_ptr(_ffi.get_lib().gfl_hybrid_list_solvers_json())


def list_methods() -> List[str]:
    data = _ffi.consume_json_ptr(_ffi.get_lib().gfl_hybrid_list_methods_json())
    return list(data.get("methods", []))


def solve_pf(
    network_json_path: str | Path,
    *,
    method: str = "newton_raphson",
    tol: float = 1e-12,
    max_iters: int = 0,
    gs_accel: float = 1.25,
    exact_jacobian: bool = False,
) -> Dict[str, Any]:
    lib = _ffi.get_lib()
    pf_cfg = json.dumps(
        {
            "method": method,
            "tol": float(tol),
            "max_iters": int(max_iters),
            "gs_accel": float(gs_accel),
            "exact_jacobian": bool(exact_jacobian),
        }
    ).encode("utf-8")
    out_ptr = ctypes.c_void_p()
    rc = lib.gfl_hybrid_solve_pf_json(
        str(network_json_path).encode("utf-8"),
        pf_cfg,
        ctypes.byref(out_ptr),
    )
    res = _ffi.consume_json_ptr(out_ptr)
    if rc != 0 or res is None:
        raise _ffi.HybridFFIError(f"solve_pf failed (rc={rc}): {_ffi.last_error()}")
    res["v_mag"] = np.asarray(res["v_mag"], dtype=np.float64)
    res["v_ang_rad"] = np.asarray(res["v_ang_rad"], dtype=np.float64)
    return res


def run_study(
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
    rc = _ffi.get_lib().gfl_hybrid_run_study_json(
        str(net_path).encode("utf-8"),
        str(dev_path).encode("utf-8"),
        str(study_json_path).encode("utf-8"),
        str(out_dir).encode("utf-8"),
        ctypes.byref(out_ptr),
    )
    summary = _ffi.consume_json_ptr(out_ptr)
    if summary is None:
        raise _ffi.HybridFFIError(f"run_study failed (rc={rc}): {_ffi.last_error()}")
    summary["return_code"] = rc
    return summary


class HybridSession:
    """Stateful Step-API session allowing Python closed-loop controllers."""

    def __init__(
        self,
        case_dir: str | Path,
        study_json_path: str | Path,
        out_dir: str | Path = "",
    ) -> None:
        case_p = Path(case_dir)
        net_path = case_p / "network.json"
        dev_path = case_p / "devices.json"
        if out_dir:
            Path(out_dir).mkdir(parents=True, exist_ok=True)
        self._lib = _ffi.get_lib()
        self._handle = self._lib.gfl_session_create(
            str(net_path).encode("utf-8"),
            str(dev_path).encode("utf-8"),
            str(study_json_path).encode("utf-8"),
            str(out_dir).encode("utf-8"),
        )
        if not self._handle:
            raise _ffi.HybridFFIError(f"gfl_session_create failed: {_ffi.last_error()}")

    def close(self) -> None:
        if getattr(self, "_handle", None):
            self._lib.gfl_session_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "HybridSession":
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        try:
            self.finalize()
        finally:
            self.close()

    def __del__(self) -> None:
        self.close()

    @property
    def time(self) -> float:
        return float(self._lib.gfl_session_time(self._handle))

    @property
    def converged(self) -> bool:
        return bool(self._lib.gfl_session_converged(self._handle))

    @property
    def halted(self) -> bool:
        return bool(self._lib.gfl_session_halted(self._handle))

    def step(self, dt_override_s: float = 0.0) -> int:
        return int(self._lib.gfl_session_step(self._handle, float(dt_override_s)))

    def run_to(self, t_end_s: float) -> int:
        return int(self._lib.gfl_session_run_to(self._handle, float(t_end_s)))

    def finalize(self) -> int:
        if not self._handle:
            return 0
        return int(self._lib.gfl_session_finalize(self._handle))

    def apply_event(self, event: Dict[str, Any]) -> int:
        payload = json.dumps(event).encode("utf-8")
        return int(self._lib.gfl_session_apply_event_json(self._handle, payload))

    def switch_ibr(
        self,
        ibr_index: int,
        target_mode: int,
        tol: float = 1e-10,
        evidence: str = "python_step_api",
    ) -> int:
        return int(
            self._lib.gfl_session_switch_ibr(
                self._handle,
                int(ibr_index),
                int(target_mode),
                float(tol),
                evidence.encode("utf-8"),
            )
        )

    def close_sg(self, sg_index: int, p_ref_frac: float = 1.0, reason: str = "python_sg_close") -> int:
        return int(
            self._lib.gfl_session_close_sg(
                self._handle,
                int(sg_index),
                float(p_ref_frac),
                reason.encode("utf-8"),
            )
        )

    def set_ibr_ref(
        self,
        ibr_index: int,
        p_ref_pu: float,
        q_ref_pu: float,
        dw_ref_pu: float = 0.0,
    ) -> int:
        return int(
            self._lib.gfl_session_set_ibr_ref(
                self._handle,
                int(ibr_index),
                float(p_ref_pu),
                float(q_ref_pu),
                float(dw_ref_pu),
            )
        )

    def set_sg_ref(self, sg_index: int, p_ref_sys_pu: float, external_trim_sys_pu: float = 0.0) -> int:
        return int(
            self._lib.gfl_session_set_sg_ref(
                self._handle,
                int(sg_index),
                float(p_ref_sys_pu),
                float(external_trim_sys_pu),
            )
        )

    def snapshot(self) -> Dict[str, Any]:
        snap = _ffi.consume_json_ptr(self._lib.gfl_session_snapshot_json(self._handle))
        if snap is None:
            raise _ffi.HybridFFIError("gfl_session_snapshot_json returned null.")
        snap["bus_v_mag"] = np.asarray(snap["bus_v_mag"], dtype=np.float64)
        snap["bus_v_ang_rad"] = np.asarray(snap["bus_v_ang_rad"], dtype=np.float64)
        return snap

    def evaluate_sssa(
        self,
        gfm_indices: Iterable[int],
        *,
        solve_equil: bool = True,
        continuation: bool = True,
        zeta_min_target: float = 0.05,
    ) -> Dict[str, Any]:
        g_list = [int(x) for x in gfm_indices]
        arr_t = ctypes.c_int * max(1, len(g_list))
        arr = arr_t(*g_list) if g_list else None
        res = _ffi.consume_json_ptr(
            self._lib.gfl_session_evaluate_sssa_json(
                self._handle,
                arr,
                len(g_list),
                1 if solve_equil else 0,
                1 if continuation else 0,
                float(zeta_min_target),
            )
        )
        if res is None:
            raise _ffi.HybridFFIError("gfl_session_evaluate_sssa_json returned null.")
        return res

    def export_state_matrix(
        self,
        gfm_indices: Iterable[int],
        *,
        solve_equil: bool = True,
        continuation: bool = True,
    ) -> Dict[str, Any]:
        g_list = [int(x) for x in gfm_indices]
        arr_t = ctypes.c_int * max(1, len(g_list))
        arr = arr_t(*g_list) if g_list else None
        res = _ffi.consume_json_ptr(
            self._lib.gfl_session_export_state_matrix_json(
                self._handle,
                arr,
                len(g_list),
                1 if solve_equil else 0,
                1 if continuation else 0,
            )
        )
        if res is None:
            raise _ffi.HybridFFIError("gfl_session_export_state_matrix_json returned null.")
        nx = int(res.get("nx", 0))
        if res.get("valid") and nx > 0:
            res["A_ss"] = np.asarray(res.pop("ass_col_major"), dtype=np.float64).reshape((nx, nx), order="F")
        else:
            res.pop("ass_col_major", None)
            res["A_ss"] = np.empty((0, 0), dtype=np.float64)
        res["rotational_gauge"] = np.asarray(res.get("rotational_gauge", []), dtype=np.float64)
        return res

    def execute_actions(self, actions: ActionQueue) -> None:
        for mt in actions.mode_transfers:
            self.switch_ibr(mt.ibr_index, mt.target_mode, mt.tol, mt.evidence)
        for sc in actions.sg_closes:
            self.close_sg(sc.sg_index, sc.p_ref_frac, sc.reason)
        for ir in actions.ibr_refs:
            self.set_ibr_ref(ir.ibr_index, ir.p_ref_pu, ir.q_ref_pu, ir.dw_ref_pu)
        for st_upd in actions.sg_trims:
            self.set_sg_ref(st_upd.sg_index, st_upd.p_ref_sys_pu, st_upd.external_trim_sys_pu)

    def run_with_method(self, controller: PythonMethod, t_end_s: float) -> int:
        snap = self.snapshot()
        controller.on_init(snap)
        actions = ActionQueue()
        last_rc = 0
        while not self.halted and self.time < t_end_s - 1e-12:
            snap = self.snapshot()
            actions.clear()
            controller.on_step_decision(snap, actions)
            self.execute_actions(actions)
            dt_rem = t_end_s - self.time
            dt_arg = dt_rem if dt_rem < snap["dt_s"] - 1e-12 else 0.0
            last_rc = self.step(dt_arg)
            if last_rc != 0 and self.halted:
                break
        controller.on_finish(self.snapshot())
        return last_rc
