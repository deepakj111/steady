#!/usr/bin/env python3
"""Write the synthetic demo clips (Apache-2.0 clean; no third-party data).

    python3 host/data/synth.py --out clips

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from steadypy.clipfmt import write_clip  # noqa: E402
from steadypy.synth import PRESETS, make_clip  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default="clips")
    ap.add_argument("--seconds", type=float, default=24.0)
    args = ap.parse_args()
    for i, name in enumerate(PRESETS):
        clip = make_clip(name, seconds=args.seconds, seed=100 + i)
        path = Path(args.out) / f"{i:02d}-{name}.stc"
        write_clip(path, clip)
        rms = float(((clip.tremor ** 2).sum(axis=1).mean()) ** 0.5)
        print(f"{path}: {clip.n} samples, tremor rms {rms:.2f} deg")
    return 0


if __name__ == "__main__":
    sys.exit(main())
