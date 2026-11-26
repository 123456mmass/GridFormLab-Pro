"""Declarative dataclass schemas for GridFormLab-Hybrid configuration files."""

from __future__ import annotations

import json
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Dict, List


@dataclass
class PfConfig:
    method: str = "newton_raphson"
    tol: float = 1e-12
    max_iters: int = 0
    gs_accel: float = 1.25
    enforce_q_limits: bool = False
    exact_jacobian: bool = False
    max_backtrack: int = 12
    lm_fallback: bool = True
    v_base_kv_default: float = 230.0


@dataclass
class SolverConfig:
    t_end_s: float = 10.0
    dt_s: float = 0.001
    integrator: str = "trapezoidal"
    newton_tol: float = 1e-8
    newton_rtol: float = 0.0
    newton_max_iters: int = 50
    jacobian_coloring: bool = False
    jacobian_verify: bool = True
    jacobian_verify_every: int = 200
    jacobian_reuse: bool = False
    jacobian_max_reuse: int = 50
    warm_start: bool = False
    robust: bool = False
    max_backtrack: int = 7
    max_substeps: int = 8
    kcl_project: bool = False
    branch_fd_safe: bool = False
    refresh_f0: bool = False
    stop_on_failure: bool = True
    phase_rebase: bool = False
    adaptive_atol: float = 1e-6
    adaptive_rtol: float = 1e-4
    adaptive_dt_min_s: float = 1e-5
    adaptive_dt_max_s: float = 0.01
    save_every_k_steps: int = 1
    device_trace: bool = True
    severity_trace: bool = False
    numerical_trace: bool = False
    omp_threads: int = 1


@dataclass
class ProtectionConfig:
    uv_pu: float = -1.0
    uv_t_s: float = 0.10
    oc_pu: float = -1.0
    oc_delay_s: float = 0.05
    oc_isolate: bool = False
    us_pu: float = -1.0
    us_t_s: float = 0.20
    os_pu: float = -1.0
    os_t_s: float = 0.20
    fault_iso_v_pu: float = -1.0
    fault_iso_delay_s: float = 0.10


@dataclass
class RatioStudyConfig:
    mode: str = "continuous_uniform"
    shares_pct: List[float] = field(default_factory=lambda: [0.0, 10.0, 20.0, 50.0, 100.0])
    k_z_grid: List[float] = field(default_factory=lambda: [1.0])
    event_t_s: float = 1.0
    first_swing_s: float = 3.0
    observe_s: float = 20.0
    dt_s: float = 0.0005
    zeta_target_pct: float = 5.0
    angle_limit_deg: float = 180.0
    service_coverage_min: float = 0.95
    find_critical_scr: bool = False
    k_z_bracket_min: float = 0.4
    k_z_bracket_max: float = 2.2
    scr_rel_tol: float = 0.01


@dataclass
class StudyConfig:
    schema_version: int = 1
    study_id: str = "custom_study"
    case_dir: str = ""
    pf: PfConfig = field(default_factory=PfConfig)
    solver: SolverConfig = field(default_factory=SolverConfig)
    protection: ProtectionConfig = field(default_factory=ProtectionConfig)
    method: Dict[str, Any] = field(default_factory=lambda: {"name": "adaptive_restoration"})
    events: List[Dict[str, Any]] = field(default_factory=list)
    ratio_study: RatioStudyConfig = field(default_factory=RatioStudyConfig)

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    def save_json(self, path: str | Path) -> Path:
        p = Path(path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(self.to_dict(), indent=2), encoding="utf-8")
        return p

    @classmethod
    def from_json(cls, path: str | Path) -> "StudyConfig":
        raw = json.loads(Path(path).read_text(encoding="utf-8"))
        obj = cls(
            schema_version=raw.get("schema_version", 1),
            study_id=raw.get("study_id", Path(path).stem),
            case_dir=raw.get("case_dir", ""),
            pf=PfConfig(**{k: v for k, v in raw.get("pf", {}).items() if k in PfConfig.__dataclass_fields__}),
            solver=SolverConfig(**{k: v for k, v in raw.get("solver", {}).items() if k in SolverConfig.__dataclass_fields__}),
            protection=ProtectionConfig(
                **{k: v for k, v in raw.get("protection", {}).items() if k in ProtectionConfig.__dataclass_fields__}
            ),
            method=raw.get("method", {"name": "adaptive_restoration"}),
            events=list(raw.get("events", [])),
            ratio_study=RatioStudyConfig(
                **{k: v for k, v in raw.get("ratio_study", {}).items() if k in RatioStudyConfig.__dataclass_fields__}
            ),
        )
        return obj
