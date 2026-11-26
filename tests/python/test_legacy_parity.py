"""End-to-end 250 s legacy parity gate against read-only GridFormLab-GFM runs."""

from __future__ import annotations

import json
from pathlib import Path

from gfl_hybrid import run_study
from gfl_hybrid.parity import compare_mode_events, load_csv_columns


REPO_ROOT = Path(__file__).resolve().parents[2]
LEGACY_RUNS = REPO_ROOT.parent / "GridFormLab-GFM" / "runs"


def test_ieee14_adaptive_250s_exact_parity() -> None:
    out_dir = REPO_ROOT / "runs" / "legacy_parity" / "ieee14_adaptive"
    res = run_study(
        REPO_ROOT / "cases" / "ieee14_1sg4ibr",
        REPO_ROOT / "studies" / "ieee14_adaptive_250s.json",
        out_dir,
    )
    assert res["return_code"] == 0
    assert res["converged"] is True
    assert not res["halted"]

    par = compare_mode_events(
        out_dir / "mode_events.json",
        LEGACY_RUNS / "k6_sev_ieee14_250_trace_r02" / "mode_events.json",
        t_tol_s=0.0005,
    )
    assert par.matched, f"IEEE14 mode event mismatch: {par.mismatches}"
    assert par.n_expected == 8 and par.n_actual == 8


def test_ne39_5sg5ibr_adaptive_250s_exact_parity() -> None:
    out_dir = REPO_ROOT / "runs" / "legacy_parity" / "ne39_adaptive"
    res = run_study(
        REPO_ROOT / "cases" / "ne39_5sg5ibr",
        REPO_ROOT / "studies" / "ne39_5sg5ibr_adaptive_250s.json",
        out_dir,
    )
    assert res["return_code"] == 0
    assert res["converged"] is True
    assert not res["halted"]

    par = compare_mode_events(
        out_dir / "mode_events.json",
        LEGACY_RUNS / "k6_sev_ne39_250_trace_r01" / "mode_events.json",
        t_tol_s=0.0005,
    )
    assert par.matched, f"NE39 mode event mismatch: {par.mismatches}"
    assert par.n_expected == 4 and par.n_actual == 4


def test_ne39_5sg5ibr_fixed_gfl_halts_no_padding() -> None:
    out_dir = REPO_ROOT / "runs" / "legacy_parity" / "ne39_fixed_gfl"
    res = run_study(
        REPO_ROOT / "cases" / "ne39_5sg5ibr",
        REPO_ROOT / "studies" / "ne39_5sg5ibr_fixed_gfl_250s.json",
        out_dir,
    )
    assert res["converged"] is False
    assert res["halted"] is True

    fail_meta = json.loads((out_dir / "solver_failure.json").read_text(encoding="utf-8"))
    last_t = float(fail_meta["last_accepted_t_s"])
    assert abs(last_t - 246.4305) <= 0.001, f"Expected halt near 246.4305 s, got {last_t}"

    header, data = load_csv_columns(out_dir / "traj_stage2.csv")
    t_col = header.index("t_s") if "t_s" in header else 0
    assert float(data[-1, t_col]) <= last_t + 1e-9
