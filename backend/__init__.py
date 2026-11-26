"""GridFormLab-Hybrid Python WebSocket backend package."""

from __future__ import annotations

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
_PY_SDK = REPO_ROOT / "python"
if str(_PY_SDK) not in sys.path:
    sys.path.insert(0, str(_PY_SDK))
