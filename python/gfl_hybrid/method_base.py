"""Abstract Python Step-API controller interface mirroring C++ IMethod."""

from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import dataclass, field
from typing import Any, Dict, List


@dataclass
class ModeTransferAction:
    ibr_index: int
    target_mode: int  # 0 = GFL, 1 = GFM
    tol: float = 1e-10
    evidence: str = "python_step_method"


@dataclass
class SgCloseAction:
    sg_index: int
    p_ref_frac: float = 1.0
    reason: str = "python_sg_close"


@dataclass
class IbrRefAction:
    ibr_index: int
    p_ref_pu: float
    q_ref_pu: float
    dw_ref_pu: float = 0.0


@dataclass
class SgTrimAction:
    sg_index: int
    p_ref_sys_pu: float
    external_trim_sys_pu: float = 0.0


@dataclass
class ActionQueue:
    mode_transfers: List[ModeTransferAction] = field(default_factory=list)
    sg_closes: List[SgCloseAction] = field(default_factory=list)
    ibr_refs: List[IbrRefAction] = field(default_factory=list)
    sg_trims: List[SgTrimAction] = field(default_factory=list)

    def clear(self) -> None:
        self.mode_transfers.clear()
        self.sg_closes.clear()
        self.ibr_refs.clear()
        self.sg_trims.clear()


class PythonMethod(ABC):
    """Base class for user-defined Python closed-loop step controllers."""

    name: str = "python_method"

    def on_init(self, snapshot: Dict[str, Any]) -> None:
        """Called once after session initialization before stepping."""

    @abstractmethod
    def on_step_decision(self, snapshot: Dict[str, Any], actions: ActionQueue) -> None:
        """Called before every integration step with current bus/device telemetry."""

    def on_finish(self, snapshot: Dict[str, Any]) -> None:
        """Called once when simulation completes."""
