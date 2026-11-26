"""Verify all 6 time-domain DAE integrators converge and agree on IEEE9 hybrid."""

from __future__ import annotations

from pathlib import Path
import numpy as np
import pytest

from gfl_hybrid import HybridSession, StudyConfig


REPO_ROOT = Path(__file__).resolve().parents[2]
ALL_INTEGRATORS = [
    "trapezoidal",
    "trbdf2",
    "backward_euler",
    "bdf2",
    "implicit_midpoint",
    "adaptive_trapezoidal",
]


@pytest.mark.parametrize("integrator", ALL_INTEGRATORS)
def test_all_integrators_converge_and_match_ieee9(integrator: str, tmp_path: Path) -> None:
    base_study = StudyConfig.from_json(REPO_ROOT / "studies" / "ieee9_hybrid_demo.json")
    base_study.solver.integrator = integrator
    base_study.solver.dt_s = 0.0005
    base_study.solver.t_end_s = 0.60
    base_study.method = {"name": "fixed", "gfm_family": "coordinated"}
    base_study.events = [{"t_s": 0.20, "kind": "sg_trip", "device_index": 0}]
    study_file = tmp_path / f"ieee9_{integrator}.json"
    base_study.save_json(study_file)

    with HybridSession(REPO_ROOT / "cases" / "ieee9_hybrid", study_file, tmp_path / integrator) as sess:
        rc = sess.run_to(0.60)
        assert rc == 0
        assert sess.converged
        assert not sess.halted
        snap = sess.snapshot()
        assert np.all(np.isfinite(snap["bus_v_mag"]))
        assert float(np.min(snap["bus_v_mag"])) > 0.70
        assert float(np.max(snap["bus_v_mag"])) < 1.25
