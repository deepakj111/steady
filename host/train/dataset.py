"""Training windows for the tremor network, built with the same front end
the C code runs (steadypy.frontend).

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import numpy as np

from steadypy import frontend as fe
from steadypy.clipfmt import Clip

SKIP_DEC = 125  # first second after start-up: integrator still settling


def clip_windows(clip: Clip, noise_dps: float, rng: np.random.Generator, stride: int = 2):
    """Return (x_norm, y_norm, sd) for both axes of one clip."""
    gyro = fe.gyro_from_angle(clip.total, noise_dps, rng)
    stamps, dec = fe.decimated_angle(gyro)
    xs, ys, sds = [], [], []
    for a in range(dec.shape[1]):
        idx, w = fe.windows(dec[:, a], stride)
        keep = idx >= SKIP_DEC
        idx, w = idx[keep], w[keep]
        xn, sd = fe.normalise(w)
        y = fe.targets(clip.tremor[:, a].astype(np.float64), stamps[idx])
        xs.append(xn)
        ys.append(y / sd)
        sds.append(sd[:, 0])
    return (np.concatenate(xs).astype(np.float32), np.concatenate(ys).astype(np.float32),
            np.concatenate(sds).astype(np.float32))


def build(clips: list[Clip], noise_dps: float, seed: int, stride: int = 2):
    rng = np.random.default_rng(seed)
    parts = [clip_windows(c, noise_dps, rng, stride) for c in clips]
    return tuple(np.concatenate([p[i] for p in parts]) for i in range(3))
