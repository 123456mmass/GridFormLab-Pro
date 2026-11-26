"""Low-level ctypes FFI bindings to gridform_hybrid.dll / libgridform_hybrid.so."""

from __future__ import annotations

import ctypes
import json
import os
import sys
from pathlib import Path
from typing import Any, List, Optional


class HybridFFIError(RuntimeError):
    """Raised when a native GridFormLab-Hybrid C ABI call fails."""


def _find_library_path() -> Path:
    env_path = os.environ.get("GFL_HYBRID_LIB")
    if env_path:
        p = Path(env_path)
        if p.exists():
            return p

    repo_root = Path(__file__).resolve().parents[2]
    if sys.platform.startswith("win"):
        names = ["gridform_hybrid.dll", "libgridform_hybrid.dll"]
    elif sys.platform == "darwin":
        names = ["libgridform_hybrid.dylib", "gridform_hybrid.dylib"]
    else:
        names = ["libgridform_hybrid.so", "gridform_hybrid.so"]

    candidates: List[Path] = []
    for base in (
        repo_root / "build",
        repo_root / "build" / "Release",
        repo_root / "build" / "Debug",
        Path(__file__).resolve().parent,
    ):
        for name in names:
            candidates.append(base / name)

    for c in candidates:
        if c.exists():
            return c
    raise FileNotFoundError(
        "Unable to locate gridform_hybrid shared library. Searched: "
        + ", ".join(str(p) for p in candidates)
    )


def _configure_library() -> ctypes.CDLL:
    lib_path = _find_library_path()
    if sys.platform.startswith("win") and hasattr(os, "add_dll_directory"):
        os.add_dll_directory(str(lib_path.parent))
    lib = ctypes.CDLL(str(lib_path))

    c_void_p = ctypes.c_void_p
    c_char_p = ctypes.c_char_p
    c_int = ctypes.c_int
    c_double = ctypes.c_double
    p_char_p = ctypes.POINTER(ctypes.c_void_p)
    p_cint = ctypes.POINTER(ctypes.c_int)

    lib.gfl_hybrid_last_error.argtypes = []
    lib.gfl_hybrid_last_error.restype = c_char_p

    lib.gfl_hybrid_free_string.argtypes = [c_void_p]
    lib.gfl_hybrid_free_string.restype = None

    lib.gfl_hybrid_list_solvers_json.argtypes = []
    lib.gfl_hybrid_list_solvers_json.restype = c_void_p

    lib.gfl_hybrid_list_methods_json.argtypes = []
    lib.gfl_hybrid_list_methods_json.restype = c_void_p

    lib.gfl_hybrid_solve_pf_json.argtypes = [c_char_p, c_char_p, p_char_p]
    lib.gfl_hybrid_solve_pf_json.restype = c_int

    lib.gfl_hybrid_run_study_json.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p, p_char_p]
    lib.gfl_hybrid_run_study_json.restype = c_int

    lib.gfl_hybrid_run_gfm_ratio_json.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p, p_char_p]
    lib.gfl_hybrid_run_gfm_ratio_json.restype = c_int

    lib.gfl_session_create.argtypes = [c_char_p, c_char_p, c_char_p, c_char_p]
    lib.gfl_session_create.restype = c_void_p

    lib.gfl_session_destroy.argtypes = [c_void_p]
    lib.gfl_session_destroy.restype = None

    lib.gfl_session_step.argtypes = [c_void_p, c_double]
    lib.gfl_session_step.restype = c_int

    lib.gfl_session_run_to.argtypes = [c_void_p, c_double]
    lib.gfl_session_run_to.restype = c_int

    lib.gfl_session_finalize.argtypes = [c_void_p]
    lib.gfl_session_finalize.restype = c_int

    lib.gfl_session_apply_event_json.argtypes = [c_void_p, c_char_p]
    lib.gfl_session_apply_event_json.restype = c_int

    lib.gfl_session_switch_ibr.argtypes = [c_void_p, c_int, c_int, c_double, c_char_p]
    lib.gfl_session_switch_ibr.restype = c_int

    lib.gfl_session_close_sg.argtypes = [c_void_p, c_int, c_double, c_char_p]
    lib.gfl_session_close_sg.restype = c_int

    lib.gfl_session_set_ibr_ref.argtypes = [c_void_p, c_int, c_double, c_double, c_double]
    lib.gfl_session_set_ibr_ref.restype = c_int

    lib.gfl_session_set_sg_ref.argtypes = [c_void_p, c_int, c_double, c_double]
    lib.gfl_session_set_sg_ref.restype = c_int

    lib.gfl_session_snapshot_json.argtypes = [c_void_p]
    lib.gfl_session_snapshot_json.restype = c_void_p

    lib.gfl_session_evaluate_sssa_json.argtypes = [c_void_p, p_cint, c_int, c_int, c_int, c_double]
    lib.gfl_session_evaluate_sssa_json.restype = c_void_p

    lib.gfl_session_export_state_matrix_json.argtypes = [c_void_p, p_cint, c_int, c_int, c_int]
    lib.gfl_session_export_state_matrix_json.restype = c_void_p

    lib.gfl_session_time.argtypes = [c_void_p]
    lib.gfl_session_time.restype = c_double

    lib.gfl_session_converged.argtypes = [c_void_p]
    lib.gfl_session_converged.restype = c_int

    lib.gfl_session_halted.argtypes = [c_void_p]
    lib.gfl_session_halted.restype = c_int

    return lib


_LIB: Optional[ctypes.CDLL] = None


def get_lib() -> ctypes.CDLL:
    global _LIB
    if _LIB is None:
        _LIB = _configure_library()
    return _LIB


def consume_json_ptr(ptr: Any) -> Any:
    if not ptr:
        return None
    lib = get_lib()
    raw = ctypes.cast(ptr, ctypes.c_char_p).value
    lib.gfl_hybrid_free_string(ptr)
    if raw is None:
        return None
    return json.loads(raw.decode("utf-8"))


def last_error() -> str:
    raw = get_lib().gfl_hybrid_last_error()
    return raw.decode("utf-8", errors="replace") if raw else ""
