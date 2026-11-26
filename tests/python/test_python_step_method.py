"""Verify custom PythonMethod closed-loop controller over Step-API HybridSession."""

from __future__ import annotations

from pathlib import Path
from typing import Any, Dict

from gfl_hybrid import ActionQueue, HybridSession, ModeTransferAction, PythonMethod, StudyConfig


REPO_ROOT = Path(__file__).resolve().parents[2]


class FrequencyTripGfmController(PythonMethod):
    name = "py_freq_trip_gfm"

    def __init__(self) -> None:
        self.init_called = False
        self.finish_called = False
        self.switched = False

    def on_init(self, snapshot: Dict[str, Any]) -> None:
        self.init_called = True
        assert snapshot["sgs"][0]["online"] == 1
        assert snapshot["ibrs"][0]["mode"] == 0

    def on_step_decision(self, snapshot: Dict[str, Any], actions: ActionQueue) -> None:
        if not self.switched and snapshot["gra"] >= 1 and snapshot["sgs"][0]["online"] == 0:
            actions.mode_transfers.append(
                ModeTransferAction(ibr_index=0, target_mode=1, tol=1e-10, evidence="py_sg_trip_assist")
            )
            self.switched = True

    def on_finish(self, snapshot: Dict[str, Any]) -> None:
        self.finish_called = True


def test_python_method_step_api(tmp_path: Path) -> None:
    cfg = StudyConfig.from_json(REPO_ROOT / "studies" / "ieee9_hybrid_demo.json")
    cfg.solver.dt_s = 0.001
    cfg.solver.t_end_s = 0.50
    cfg.method = {"name": "external", "gfm_family": "coordinated"}
    cfg.events = [{"t_s": 0.15, "kind": "sg_trip", "device_index": 0}]
    study_path = tmp_path / "py_step_study.json"
    cfg.save_json(study_path)

    ctrl = FrequencyTripGfmController()
    with HybridSession(REPO_ROOT / "cases" / "ieee9_hybrid", study_path, tmp_path / "out") as sess:
        rc = sess.run_with_method(ctrl, 0.50)
        assert rc == 0
        assert sess.converged
        final_snap = sess.snapshot()
        assert final_snap["ibrs"][0]["mode"] == 1
    assert ctrl.init_called and ctrl.switched and ctrl.finish_called
