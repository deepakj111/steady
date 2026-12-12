"""Read and write Steady clip files (.stc). Layout is documented in core/clip.h.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path

import numpy as np

RATE_HZ = 500
AXES = 2
FLAG_TREMOR = 1
_HDR = struct.Struct("<4s7I32s")  # magic, version, rate, n, axes, flags, reserved x2, label


@dataclass
class Clip:
    total: np.ndarray   # (n, 2) float32, degrees: true handle angle
    tremor: np.ndarray  # (n, 2) float32, degrees: true tremor component
    label: str

    @property
    def n(self) -> int:
        return int(self.total.shape[0])


def write_clip(path: str | Path, clip: Clip) -> None:
    total = np.ascontiguousarray(clip.total, dtype="<f4")
    tremor = np.ascontiguousarray(clip.tremor, dtype="<f4")
    if total.shape != tremor.shape or total.ndim != 2 or total.shape[1] != AXES:
        raise ValueError("clip arrays must both be (n, 2)")
    if not (np.isfinite(total).all() and np.isfinite(tremor).all()):
        raise ValueError("clip contains non-finite values")
    label = clip.label.encode("ascii", "replace")[:31]
    hdr = _HDR.pack(b"STC1", 1, RATE_HZ, total.shape[0], AXES, FLAG_TREMOR, 0, 0, label)
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    with open(path, "wb") as f:
        f.write(hdr)
        f.write(total.tobytes())
        f.write(tremor.tobytes())


def read_clip(path: str | Path) -> Clip:
    data = Path(path).read_bytes()
    magic, version, rate, n, axes, flags, _, _, label = _HDR.unpack_from(data, 0)
    if magic != b"STC1" or version != 1 or rate != RATE_HZ or axes != AXES:
        raise ValueError(f"{path}: not a Steady clip")
    off = _HDR.size
    total = np.frombuffer(data, "<f4", n * axes, off).reshape(n, axes)
    tremor = np.zeros_like(total)
    if flags & FLAG_TREMOR:
        tremor = np.frombuffer(data, "<f4", n * axes, off + n * axes * 4).reshape(n, axes)
    return Clip(total.copy(), tremor.copy(), label.split(b"\0")[0].decode("ascii", "replace"))


def make_loopable(x: np.ndarray, n: int, fade: int) -> np.ndarray:
    """x has n + fade samples. Crossfade the tail into the head so that
    sample n-1 flows into sample 0 without a jump; return n samples."""
    if x.shape[0] < n + fade:
        raise ValueError("need n + fade samples")
    out = x[:n].astype(np.float64).copy()
    w = 0.5 * (1 + np.cos(np.pi * np.arange(fade) / fade))  # 1 -> 0
    shape = (fade,) + (1,) * (x.ndim - 1)
    out[:fade] = w.reshape(shape) * x[n:n + fade] + (1 - w.reshape(shape)) * x[:fade]
    return out
