"""Verify declarative IEEE9 hybrid case runs cleanly with zero code changes."""

from __future__ import annotations

import json
from pathlib import Path

from gfl_hybrid import run_study


REPO_ROOT = Path(__file__).resolve().parents[2]


def test_ieee9_hybrid_end_to_end(tmp_path: Path) -> None:
    out_dir = tmp_path / "ieee9_demo_out"
    res = run_study(
        REPO_ROOT / "cases" / "ieee9_hybrid",
        REPO_ROOT / "studies" / "ieee9_hybrid_demo.json",
        out_dir,
    )
    assert res["return_code"] == 0
    assert res["converged"] is True
    assert not res["halted"]
    assert res["n_mode_events"] >= 1
    assert (out_dir / "traj_stage2.csv").exists()
    assert (out_dir / "mode_events.json").exists()
    guard = json.loads((out_dir / "guard_stage2.json").read_text(encoding="utf-8"))
    assert "any_reclosed" in guard
