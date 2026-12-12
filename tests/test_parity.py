"""The C runtime (what runs on QNX) and the Python reference (what was
trained) must agree: same front end, same network, same numbers.

SPDX-License-Identifier: Apache-2.0
"""
import subprocess
from pathlib import Path

import numpy as np
import pytest

from steadypy import frontend as fe
from steadypy import model as ref
from steadypy.clipfmt import read_clip

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT / "build" / "host" / "steady-hostsim"
CLIP = ROOT / "clips" / "00-synth-pd-strong.stc"
WEIGHTS = ROOT / "core" / "model_weights.json"


@pytest.fixture(scope="module")
def dump(tmp_path_factory):
    if not SIM.exists():
        pytest.skip("build the host tools first: make host")
    out = tmp_path_factory.mktemp("parity") / "ai.csv"
    subprocess.run([str(SIM), "--clip", str(CLIP), "--dump-ai", str(out), "--seconds", "12"], check=True)
    return np.genfromtxt(out, delimiter=",", names=True)


def test_front_end_matches(dump):
    clip = read_clip(CLIP)
    stamps, dec = fe.decimated_angle(fe.gyro_from_angle(clip.total))
    n = len(dump)
    assert np.array_equal(stamps[:n], dump["k"].astype(int))
    err = np.max(np.abs(dec[:n, 0] - dump["dec0"])) + np.max(np.abs(dec[:n, 1] - dump["dec1"]))
    assert err < 1e-4, f"front end differs by {err} deg"


def test_network_matches(dump):
    if not WEIGHTS.exists():
        pytest.skip("no trained model exported")
    m = ref.load(WEIGHTS)
    clip = read_clip(CLIP)
    _, dec = fe.decimated_angle(fe.gyro_from_angle(clip.total))
    worst = 0.0
    for a in range(2):
        idx, w = fe.windows(dec[: len(dump), a])
        py = ref.forward_windows(m, w)
        c = np.stack([dump[f"p{a}_{h}"] for h in range(8)], axis=1)[idx]
        worst = max(worst, float(np.max(np.abs(py - c))))
    assert worst < 1e-3, f"C and Python predictions differ by {worst} deg"


def test_targets_are_in_the_future():
    clip = read_clip(CLIP)
    stamps = np.array([1000, 2000])
    y = fe.targets(clip.tremor[:, 0].astype(np.float64), stamps)
    # 10 ms ahead = 5 samples ahead, exactly
    assert np.allclose(y[:, 1], clip.tremor[[1005, 2005], 0], atol=1e-6)
