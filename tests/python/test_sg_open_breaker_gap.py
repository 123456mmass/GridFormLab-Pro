"""An open-breaker SG must leave a NaN gap in P/Q (never a zero line); shaft speed stays."""

from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np

from backend.job_manager import LiveTrackBuffer
from backend.protocol import dumps_safe
from backend.trajectory_store import CachedRunData


def _write_run(run_dir: Path) -> None:
    run_dir.mkdir(parents=True)
    header = "t,delta_SG1,omega_SG1,P_SG1,Q_SG1,Pref_SG1,online_SG1"
    rows = [
        (0.0, 0.1, 1.000, 50.0, 10.0, 0.5, 1),
        (1.0, 0.2, 1.010, 0.0, 0.0, 0.5, 0),
        (2.0, 0.3, 1.005, 0.0, 0.0, 0.5, 0),
        (3.0, 0.4, 1.000, 48.0, 9.0, 0.5, 1),
    ]
    text = header + "\n" + "\n".join(",".join(str(v) for v in r) for r in rows) + "\n"
    (run_dir / "traj_stage2.csv").write_text(text, encoding="utf-8")
    (run_dir / "converter_rating.json").write_text(json.dumps({"system_base_MVA": 100.0}), encoding="utf-8")


def test_saved_run_masks_open_breaker_pq(tmp_path: Path) -> None:
    run_dir = tmp_path / "run"
    _write_run(run_dir)
    run = CachedRunData("run", run_dir)
    for col in ("P_SG1", "Q_SG1", "Pref_SG1", "P_SG1_pu", "Q_SG1_pu"):
        y = run.columns[col]
        assert np.isfinite(y[0]) and np.isfinite(y[3]), col
        assert np.isnan(y[1]) and np.isnan(y[2]), col
    assert run.columns["P_SG1_pu"][0] == 0.5
    # shaft speed is still recorded while open (needed for the synchrocheck)
    assert np.all(np.isfinite(run.columns["f_SG1_hz"]))
    assert math.isclose(run.columns["f_SG1_hz"][1], 60.6)


def test_live_buffer_open_breaker_is_null_not_zero() -> None:
    buf = LiveTrackBuffer()
    base = {"f_sys_hz": 60.0, "v_min_pu": 1.0, "ibrs": []}
    on = buf.append_snapshot({**base, "t_s": 0.0, "sgs": [{"id": "SG1", "online": 1, "p_sys_pu": 0.5, "q_sys_pu": 0.1, "omega_pu": 1.0}]})
    off = buf.append_snapshot({**base, "t_s": 0.1, "sgs": [{"id": "SG1", "online": 0, "p_sys_pu": 0.0, "q_sys_pu": 0.0, "omega_pu": 1.01}]})
    assert on["sgs"]["SG1"]["p"] == 0.5
    assert math.isnan(buf.sg_p["SG1"][1]) and math.isnan(buf.sg_q["SG1"][1])
    wire = json.loads(dumps_safe(off))
    assert wire["sgs"]["SG1"]["p"] is None and wire["sgs"]["SG1"]["q"] is None
    assert math.isclose(wire["sgs"]["SG1"]["f"], 60.6)
