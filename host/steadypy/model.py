"""Reference (numpy) forward pass of Steady's tremor network, identical in
arithmetic order to core/ai_model.c apart from float precision.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np

from .frontend import NORM_EPS


def load(path: str | Path) -> dict:
    m = json.loads(Path(path).read_text())
    for key in ("W1", "b1", "W2", "b2", "W3", "b3"):
        m[key] = np.asarray(m[key], dtype=np.float32)
    return m


def forward_windows(m: dict, w: np.ndarray) -> np.ndarray:
    """w: (n, 48) raw windows, oldest first. Returns (n, 8) degrees."""
    w = w.astype(np.float64)
    mean = w.mean(axis=1, keepdims=True)
    sd = (np.sqrt(((w - mean) ** 2).mean(axis=1, keepdims=True)) + m.get("norm_eps", NORM_EPS)).astype(np.float32)
    x = ((w - mean) / sd).astype(np.float32)
    h1 = np.maximum(x @ m["W1"].T + m["b1"], 0)
    h2 = np.maximum(h1 @ m["W2"].T + m["b2"], 0)
    return (h2 @ m["W3"].T + m["b3"]) * sd
