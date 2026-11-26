"""WebSocket protocol dataclasses, JSON sanitization, and aligned Binary Float64 framing."""

from __future__ import annotations

import json
import math
import struct
from dataclasses import dataclass, field
from typing import Any, Dict, List

import numpy as np


def sanitize_for_json(obj: Any) -> Any:
    """Recursively convert NaN/Inf floats and NumPy types into strict RFC-8259 JSON values."""
    if obj is None or isinstance(obj, (bool, str, int)):
        return obj
    if isinstance(obj, float):
        return obj if math.isfinite(obj) else None
    if isinstance(obj, np.bool_):
        return bool(obj)
    if isinstance(obj, np.integer):
        return int(obj)
    if isinstance(obj, np.floating):
        val = float(obj)
        return val if math.isfinite(val) else None
    if isinstance(obj, np.ndarray):
        return [sanitize_for_json(v) for v in obj.tolist()]
    if isinstance(obj, (list, tuple)):
        return [sanitize_for_json(v) for v in obj]
    if isinstance(obj, dict):
        return {str(k): sanitize_for_json(v) for k, v in obj.items()}
    return str(obj)


def dumps_safe(obj: Any) -> str:
    """Serialize an object to strict JSON with allow_nan=False."""
    return json.dumps(sanitize_for_json(obj), separators=(",", ":"), allow_nan=False)


def pack_binary_frame(header: Dict[str, Any], arrays: List[np.ndarray]) -> bytes:
    """Pack a JSON header + contiguous little-endian float64 arrays with 8-byte aligned payload.

    Layout:
      [0..4)             uint32 little-endian: padded header byte length H
      [4..4+H)           UTF-8 JSON header padded with ASCII spaces so (4 + H) % 8 == 0
      [4+H .. end)       concatenated float64 (<f8) arrays matching metadata in header
    """
    hdr_bytes = dumps_safe(header).encode("utf-8")
    pad = (8 - ((4 + len(hdr_bytes)) % 8)) % 8
    hdr_padded = hdr_bytes + (b" " * pad)
    prefix = struct.pack("<I", len(hdr_padded)) + hdr_padded
    if not arrays:
        return prefix
    chunks = [prefix]
    for arr in arrays:
        chunks.append(np.ascontiguousarray(arr, dtype="<f8").tobytes())
    return b"".join(chunks)


@dataclass
class WsErrorPayload:
    req_id: str
    message: str
    code: str = "ERR_BACKEND"
    type: str = field(default="error", init=False)

    def to_json(self) -> str:
        return dumps_safe(
            {
                "type": self.type,
                "req_id": self.req_id,
                "code": self.code,
                "message": self.message,
            }
        )
