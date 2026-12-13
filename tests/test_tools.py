"""Tests of the host tools: clip format, PADS conversion, the bridge's
command allow-list, and a closed-loop regression through the C simulator.

SPDX-License-Identifier: Apache-2.0
"""
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

from steadypy.clipfmt import Clip, read_clip, write_clip

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT / "build" / "host" / "steady-hostsim"
sys.path.insert(0, str(ROOT / "host" / "bridge"))


def test_clip_round_trip(tmp_path):
    rng = np.random.default_rng(1)
    total = rng.normal(size=(1000, 2)).astype(np.float32)
    tremor = (0.5 * total).astype(np.float32)
    p = tmp_path / "x.stc"
    write_clip(p, Clip(total, tremor, "round-trip"))
    c = read_clip(p)
    assert c.label == "round-trip"
    np.testing.assert_array_equal(c.total, total)
    np.testing.assert_array_equal(c.tremor, tremor)


def test_pads_conversion_on_a_fake_recording():
    """A synthetic 10.24 s PADS-shaped recording: 100 Hz, 6 Hz tremor of
    known size on gyro X plus a slow movement. The converted clip must keep
    the tremor (size, frequency) and separate it from the movement."""
    import make_clips

    t = np.arange(1024) / 100.0
    f0, amp_deg = 6.0, 2.0
    angle = amp_deg * np.sin(2 * np.pi * f0 * t) + 10 * np.sin(2 * np.pi * 0.3 * t)
    gyro_x = np.radians(np.gradient(angle, t))
    rec = np.zeros((1024, 7))
    rec[:, 0] = t
    rec[:, 4] = gyro_x
    clip, rms, peak = make_clips.convert(rec, "fake")
    assert clip.total.shape == clip.tremor.shape and clip.total.shape[1] == 2
    assert clip.n == 5 * 1024 - make_clips.FADE
    assert abs(peak - f0) < 0.6
    assert 0.8 * amp_deg / np.sqrt(2) < rms < 1.2 * amp_deg / np.sqrt(2)
    # the tremor channel carries no slow movement
    mid = clip.tremor[1000:4000, 0]
    assert abs(mid.mean()) < 0.1 and np.abs(mid).max() < 1.3 * amp_deg


def test_bridge_allow_list():
    import bridge

    assert bridge.validate("mode", "auto") == "auto"
    assert bridge.validate("mode", "auto; reboot") is None
    assert bridge.validate("delay", "20") == "20"
    assert bridge.validate("delay", 99) is None
    assert bridge.validate("prio", "0") is None
    assert bridge.validate("prio", "101") is None   # never above the loop's own priority
    assert bridge.validate("rm", "-rf") is None
    assert bridge.validate("ai-kill", None) == ""
    # every allowed action maps to a fixed template on the target
    for a in list(bridge.ENUMS) + list(bridge.INTS) + list(bridge.NOARG):
        arg = bridge.ENUMS[a][0] if a in bridge.ENUMS else (str(bridge.INTS[a][0]) if a in bridge.INTS else "")
        cmd = bridge.remote_command(a, arg)
        assert cmd.startswith(("/data/steady/bin/", "p=$(/data/steady/bin/steady-cmd pid ", "nohup /data/steady/bin/"))


def test_bridge_relays_only_clean_telemetry():
    import bridge

    assert bridge.clean_telemetry(b"not json") is None
    assert bridge.clean_telemetry(b"{broken") is None
    assert bridge.clean_telemetry(b"[1, 2]") is None   # an object, or nothing
    assert bridge.clean_telemetry(b"{" + b" " * 20000 + b"}") is None
    out = json.loads(bridge.clean_telemetry(b'{"type": "telemetry", "src": "' + b"x" * 1000 + b'", "hist": [1, 2]}'))
    assert out["type"] == "telemetry" and len(out["src"]) == 256 and out["hist"] == [1, 2]


@pytest.mark.skipif(not SIM.exists(), reason="build the host tools first: make host")
@pytest.mark.parametrize("profile", ["hobby", "digital"])
def test_closed_loop_regression(profile):
    """The whole controller on the strong synthetic clip: cancelling must
    clearly beat doing nothing, and the AI must beat the WFLC."""
    clip = ROOT / "clips" / "00-synth-pd-strong.stc"
    res = {}
    for mode in ("none", "wflc", "auto"):
        out = subprocess.run([str(SIM), "--clip", str(clip), "--mode", mode, "--profile", profile,
                              "--seconds", "12", "--json"], check=True, capture_output=True, text=True).stdout
        res[mode] = json.loads(out.strip().splitlines()[-1])
    assert abs(res["none"]["reduction"]) < 0.02
    assert res["wflc"]["reduction"] > 0.5
    assert res["auto"]["reduction"] > res["wflc"]["reduction"] + 0.1
    assert res["auto"]["spills_steady"] < res["none"]["spills_steady"]
