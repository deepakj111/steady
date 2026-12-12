"""Numpy replica of core/frontend.c and the IMU model in core/clip.c.

Used to build training windows, so the network is trained on exactly the
signal steady-ai will see on QNX. tests/test_parity.py checks it against
the C code sample by sample.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import numpy as np
from scipy.signal import lfilter

RATE_HZ = 500
DT = 1.0 / RATE_HZ
DECIM = 4
SENSOR_DELAY = 1
LEAK_HZ = 0.2
WINDOW = 48
HORIZONS_MS = np.arange(5.0, 41.0, 5.0)
NORM_EPS = 0.05


def gyro_from_angle(total: np.ndarray, noise_dps: float = 0.0, rng: np.random.Generator | None = None) -> np.ndarray:
    """gyro[k] = (theta[k-D] - theta[k-D-1]) / T, clip wraps; float32 like the C code."""
    t32 = total.astype(np.float32)
    a = np.roll(t32, SENSOR_DELAY, axis=0)
    b = np.roll(t32, SENSOR_DELAY + 1, axis=0)
    g = (a - b) / np.float32(DT)
    if noise_dps > 0:
        rng = rng or np.random.default_rng(0)
        g = g + rng.normal(0.0, 0.3, size=(1, g.shape[1])).astype(np.float32)   # bias
        g = g + rng.normal(0.0, noise_dps, size=g.shape).astype(np.float32)
    return g.astype(np.float32)


def decimated_angle(gyro: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Leaky integration then average of 4. Returns (stamps k, dec (m, 2))."""
    alpha = 2 * np.pi * LEAK_HZ * DT
    theta = lfilter([DT], [1.0, -(1.0 - alpha)], gyro.astype(np.float64), axis=0)
    m = theta.shape[0] // DECIM
    dec = theta[: m * DECIM].reshape(m, DECIM, -1).mean(axis=1)
    stamps = np.arange(m) * DECIM + (DECIM - 1)
    return stamps, dec


def windows(dec: np.ndarray, stride: int = 1) -> tuple[np.ndarray, np.ndarray]:
    """All length-48 windows of one axis. Returns (index of last sample, windows)."""
    idx = np.arange(WINDOW - 1, dec.shape[0], stride)
    w = np.lib.stride_tricks.sliding_window_view(dec, WINDOW)[idx - (WINDOW - 1)]
    return idx, w


def normalise(w: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    mean = w.mean(axis=1, keepdims=True)
    sd = w.std(axis=1, keepdims=True) + NORM_EPS
    return (w - mean) / sd, sd


def targets(tremor_axis: np.ndarray, stamps: np.ndarray) -> np.ndarray:
    """True tremor at stamp + h for each horizon (linear interpolation, wraps)."""
    n = tremor_axis.shape[0]
    pos = stamps[:, None] + HORIZONS_MS[None, :] / (1000.0 * DT)
    k0 = np.floor(pos).astype(np.int64)
    f = pos - k0
    a = tremor_axis[k0 % n]
    b = tremor_axis[(k0 + 1) % n]
    return a + f * (b - a)
