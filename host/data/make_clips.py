#!/usr/bin/env python3
"""Turn PADS wrist recordings into Steady clips, split by person.

    python3 host/data/make_clips.py                  # raw/pads -> pads_clips/

For each subject's dominant wrist and each task:
  gyro X -> pitch, gyro Y -> roll (rad/s -> deg/s)       [approximation: a
      wrist-worn watch sees forearm rotation, not the hand about the wrist]
  integrate at 100 Hz; zero-phase filters (offline, so no phase error):
      tremor    = band-pass 3-12 Hz (4th-order Butterworth, filtfilt)
      voluntary = low-pass 2 Hz
      total     = voluntary + tremor          (drift and 2-3 Hz gap removed)
  resample 100 -> 500 Hz (adds no information above 50 Hz, far above tremor)
  crossfade 0.5 s so the clip loops without a jump.

Writes pads_clips/*.stc, index.csv (condition, tremor size, peak frequency)
and split.json: 70/15/15 of PEOPLE, from a hash of the subject id, so the
split is reproducible and no person is in two sets.

Output is derived from CC BY-NC-SA 4.0 data: it is git-ignored.

SPDX-License-Identifier: Apache-2.0 (this script; not the data)
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import sys
from pathlib import Path

import numpy as np
from scipy.signal import butter, filtfilt, resample_poly, welch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from steadypy.clipfmt import Clip, make_loopable, write_clip  # noqa: E402

FS_IN = 100
UP = 5
FADE = 250  # 0.5 s at 500 Hz
HERE = Path(__file__).resolve().parent


def split_of(subject: str, salt: str = "steady-v1") -> str:
    h = int(hashlib.sha1(f"{salt}:{subject}".encode()).hexdigest()[:8], 16) / 0xFFFFFFFF
    return "train" if h < 0.70 else ("val" if h < 0.85 else "test")


def convert(rec: np.ndarray, label: str) -> tuple[Clip, float, float]:
    """rec: (n, 7) PADS rows: time s, acc xyz g, gyro xyz rad/s."""
    gyro = np.degrees(rec[:, [4, 5]])            # X -> pitch, Y -> roll
    angle = np.cumsum(gyro, axis=0) / FS_IN
    angle -= angle.mean(axis=0)
    b, a = butter(4, [3.0, 12.0], btype="band", fs=FS_IN)
    tremor = filtfilt(b, a, angle, axis=0)
    b, a = butter(4, 2.0, btype="low", fs=FS_IN)
    voluntary = filtfilt(b, a, angle, axis=0)
    voluntary -= voluntary.mean(axis=0)
    total = voluntary + tremor
    total5 = resample_poly(total, UP, 1, axis=0)
    tremor5 = resample_poly(tremor, UP, 1, axis=0)
    n = total5.shape[0] - FADE
    clip = Clip(make_loopable(total5, n, FADE).astype(np.float32),
                make_loopable(tremor5, n, FADE).astype(np.float32), label)
    rms = float(np.sqrt((tremor ** 2).sum(axis=1).mean()))
    f, p = welch(tremor[:, 0] + tremor[:, 1], fs=FS_IN, nperseg=min(256, len(tremor)))
    band = (f >= 3) & (f <= 12)
    peak = float(f[band][np.argmax(p[band])]) if band.any() else 0.0
    return clip, rms, peak


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--raw", type=Path, default=HERE / "raw" / "pads")
    ap.add_argument("--out", type=Path, default=HERE / "pads_clips")
    args = ap.parse_args()
    ts_dir = args.raw / "movement" / "timeseries"
    files = sorted(ts_dir.glob("*_*_*Wrist.txt"))
    if not files:
        print(f"no recordings under {ts_dir}; run download_pads.py first", file=sys.stderr)
        return 1
    args.out.mkdir(parents=True, exist_ok=True)
    split = {"train": [], "val": [], "test": []}
    rows = []
    for path in files:
        subject, task, wrist = path.stem.split("_")
        info_path = args.raw / "patients" / f"patient_{subject}.json"
        info = json.loads(info_path.read_text()) if info_path.exists() else {}
        condition = str(info.get("condition", "unknown"))
        rec = np.loadtxt(path, delimiter=",")
        if rec.ndim != 2 or rec.shape[1] != 7 or rec.shape[0] < 500 or not np.isfinite(rec).all():
            print("skip", path.name)
            continue
        short = {"Parkinson's": "PD", "Healthy": "HC", "Essential Tremor": "ET"}.get(condition, "DD")
        clip, rms, peak = convert(rec, f"{subject} {task} {short}")
        name = f"{subject}_{task}_{wrist}.stc"
        write_clip(args.out / name, clip)
        part = split_of(subject)
        split[part].append(name)
        rows.append(dict(file=name, subject=subject, task=task, wrist=wrist, condition=condition,
                         split=part, tremor_rms_deg=round(rms, 4), peak_hz=round(peak, 2),
                         seconds=round(clip.n / 500, 2)))
    (args.out / "split.json").write_text(json.dumps(split, indent=1))
    with open(args.out / "index.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)
    people = {p: len({r["subject"] for r in rows if r["split"] == p}) for p in split}
    print(f"{len(rows)} clips from {len({r['subject'] for r in rows})} people -> {args.out}")
    print("people per split:", people)
    test = sorted((r for r in rows if r["split"] == "test"), key=lambda r: -r["tremor_rms_deg"])
    print("strongest tremor among TEST people (demo candidates):")
    for r in test[:8]:
        print(f"  {r['file']:34s} {r['condition']:24s} rms {r['tremor_rms_deg']:.2f} deg  peak {r['peak_hz']} Hz")
    return 0


if __name__ == "__main__":
    sys.exit(main())
