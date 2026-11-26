"""Verify permanent GFM:GFL ratio & M1/M2 dual-boundary analyzer + NE39 damping CSV parity."""

from __future__ import annotations

from pathlib import Path

from gfl_hybrid import StudyConfig
from gfl_hybrid.analysis import compare_m1_against_reference, load_ratio_csv, run_ratio_study


REPO_ROOT = Path(__file__).resolve().parents[2]


def test_ne39_gfm_gfl_ratio_sweep_and_boundary(tmp_path: Path) -> None:
    out_dir = REPO_ROOT / "runs" / "ratio_ne39_verify"
    rep = run_ratio_study(
        REPO_ROOT / "cases" / "ne39_5sg5ibr",
        REPO_ROOT / "studies" / "ne39_5sg5ibr_gfm_ratio_sweep.json",
        out_dir,
    )

    ref_m1 = [
        (0.0, -0.1565),
        (10.0, 7.3010),
        (20.0, 12.7660),
        (50.0, 12.9239),
        (100.0, 13.3394),
    ]
    ok, max_err, details = compare_m1_against_reference(rep, ref_m1, tol_pct=0.05)
    assert ok, f"NE39 M1 damping mismatch (max_err={max_err:.4f}%): {details}"

    pts_by_pct = {float(p["rho_gfm_pct"]): p for p in rep["points"]}
    # Legacy M2 result: 10% GFM loses synchronism (~740 deg > 180 deg), while 20% and 50% survive (< 45 deg)
    assert pts_by_pct[10.0]["m2_passed"] is False
    assert pts_by_pct[10.0]["dtheta_observe_deg"] > 180.0
    assert pts_by_pct[20.0]["m2_passed"] is True
    assert pts_by_pct[20.0]["dtheta_observe_deg"] < 45.0
    assert pts_by_pct[50.0]["m2_passed"] is True
    assert pts_by_pct[50.0]["dtheta_observe_deg"] < 45.0

    csv_cols = load_ratio_csv(out_dir / "gfm_gfl_ratio_summary.csv")
    assert len(csv_cols["rho_gfm_pct"]) == 5


def test_critical_scr_bracketing_smoke(tmp_path: Path) -> None:
    cfg = StudyConfig.from_json(REPO_ROOT / "studies" / "ieee9_hybrid_demo.json")
    cfg.ratio_study.mode = "continuous_uniform"
    cfg.ratio_study.shares_pct = [20.0]
    cfg.ratio_study.k_z_grid = [1.0]
    cfg.ratio_study.event_t_s = 0.2
    cfg.ratio_study.first_swing_s = 0.8
    cfg.ratio_study.observe_s = 1.5
    cfg.ratio_study.dt_s = 0.001
    cfg.ratio_study.find_critical_scr = True
    cfg.ratio_study.k_z_bracket_min = 0.5
    cfg.ratio_study.k_z_bracket_max = 4.0
    cfg.ratio_study.scr_rel_tol = 0.05
    cfg.events = [{"t_s": 0.2, "kind": "sg_trip", "device_index": 0}]
    study_p = tmp_path / "crit_scr_smoke.json"
    cfg.save_json(study_p)

    rep = run_ratio_study(REPO_ROOT / "cases" / "ieee9_hybrid", study_p, tmp_path / "crit_out")
    assert len(rep["points"]) == 1
    assert len(rep["critical_scr"]) == 1
