"""Synthetic tremor written from scratch for Steady (no third-party data).

Tremor is a sinusoid whose frequency and amplitude wander smoothly, with
a small second harmonic and a different phase and size on the second
axis. Intended (voluntary) motion is a sum of slow random sinusoids.
Every clip carries its exact tremor component as ground truth.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import numpy as np

from .clipfmt import RATE_HZ, Clip, make_loopable

PRESETS = {
    # name: f0 Hz, f drift Hz, amplitude deg, AM depth, voluntary deg
    "synth-pd-strong": dict(f0=4.8, df=0.4, amp=6.0, am=0.3, vol=8.0, h2=0.10),
    "synth-et-moderate": dict(f0=7.0, df=0.6, amp=3.0, am=0.4, vol=6.0, h2=0.08),
    "synth-healthy": dict(f0=9.5, df=0.8, amp=0.2, am=0.5, vol=6.0, h2=0.0),
}


def _smooth(rng: np.random.Generator, t: np.ndarray, fmin: float, fmax: float, k: int = 4) -> np.ndarray:
    """Zero-mean smooth random signal with unit peak, made of k sinusoids."""
    out = np.zeros_like(t)
    for _ in range(k):
        out += rng.uniform(0.3, 1.0) * np.sin(2 * np.pi * rng.uniform(fmin, fmax) * t + rng.uniform(0, 2 * np.pi))
    peak = np.max(np.abs(out))
    return out / peak if peak > 0 else out


def tremor_signal(rng: np.random.Generator, n: int, f0: float, df: float, amp: float, am: float,
                  vol: float, h2: float) -> tuple[np.ndarray, np.ndarray]:
    """Return (total, tremor), each (n, 2) float64 in degrees at 500 Hz."""
    t = np.arange(n) / RATE_HZ
    f = np.clip(f0 + df * _smooth(rng, t, 0.03, 0.3), 2.5, 13.0)
    phase = 2 * np.pi * np.cumsum(f) / RATE_HZ + rng.uniform(0, 2 * np.pi)
    a = amp * np.clip(1.0 + am * _smooth(rng, t, 0.05, 0.6), 0.05, None)
    tremor = np.zeros((n, 2))
    ratio, lag = rng.uniform(0.35, 1.0), rng.uniform(0.3, 2.5)
    h2_phase = rng.uniform(0, 2 * np.pi)
    tremor[:, 0] = a * (np.sin(phase) + h2 * np.sin(2 * phase + h2_phase))
    tremor[:, 1] = ratio * a * (np.sin(phase + lag) + h2 * np.sin(2 * phase + lag + h2_phase))
    voluntary = np.stack([vol * _smooth(rng, t, 0.04, 0.6, 3), 0.6 * vol * _smooth(rng, t, 0.04, 0.6, 3)], 1)
    return voluntary + tremor, tremor


def make_clip(name: str, seconds: float = 24.0, seed: int = 1, **params) -> Clip:
    p = dict(PRESETS.get(name, {}))
    p.update(params)
    n, fade = int(seconds * RATE_HZ), RATE_HZ // 2
    rng = np.random.default_rng(seed)
    total, tremor = tremor_signal(rng, n + fade, **p)
    total = make_loopable(total, n, fade)
    tremor = make_loopable(tremor, n, fade)
    return Clip(total.astype(np.float32), tremor.astype(np.float32), name)


def random_params(rng: np.random.Generator) -> dict:
    """Training distribution: wide on purpose, so the model generalises."""
    healthy = rng.random() < 0.12
    return dict(
        f0=rng.uniform(8.0, 11.5) if healthy else rng.uniform(3.5, 10.5),
        df=rng.uniform(0.0, 1.2),
        amp=float(np.exp(rng.uniform(np.log(0.05), np.log(0.4)))) if healthy
        else float(np.exp(rng.uniform(np.log(0.3), np.log(9.0)))),
        am=rng.uniform(0.0, 0.6),
        vol=rng.uniform(0.0, 15.0),
        h2=rng.uniform(0.0, 0.25),
    )


def random_clip(seed: int, seconds: float = 16.0) -> Clip:
    rng = np.random.default_rng(seed)
    p = random_params(rng)
    total, tremor = tremor_signal(rng, int(seconds * RATE_HZ), **p)
    return Clip(total.astype(np.float32), tremor.astype(np.float32), f"rand-{seed}")
