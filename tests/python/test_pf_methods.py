"""Verify all 6 power-flow solvers across IEEE9, IEEE14, and NE39 cases."""

from __future__ import annotations

from pathlib import Path
import numpy as np
import pytest

from gfl_hybrid import solve_pf


REPO_ROOT = Path(__file__).resolve().parents[2]
AC_METHODS = [
    "newton_raphson",
    "damped_newton",
    "gauss_seidel",
    "fast_decoupled_xb",
    "fast_decoupled_bx",
]


@pytest.mark.parametrize("case_name", ["ieee9_hybrid", "ieee14_1sg4ibr", "ne39_5sg5ibr"])
def test_all_pf_methods_converge_and_agree(case_name: str) -> None:
    net_path = REPO_ROOT / "cases" / case_name / "network.json"
    ref = solve_pf(net_path, method="newton_raphson", tol=1e-12)
    assert ref["converged"] is True
    assert ref["max_mismatch"] < 1e-10

    for m in AC_METHODS[1:]:
        res = solve_pf(net_path, method=m, tol=1e-10)
        assert res["converged"] is True, f"{case_name} PF {m} failed"
        assert float(np.max(np.abs(res["v_mag"] - ref["v_mag"]))) < 1e-7
        assert float(np.max(np.abs(res["v_ang_rad"] - ref["v_ang_rad"]))) < 1e-7

    dc = solve_pf(net_path, method="dc_power_flow")
    assert dc["converged"] is True
    assert len(dc["v_ang_rad"]) == len(ref["v_ang_rad"])
