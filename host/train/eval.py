#!/usr/bin/env python3
"""Score every predictor on held-out clips with the C core (steady-hostsim),
so the published numbers come from the code that runs on QNX.

    python3 host/train/eval.py --clips clips                       # synthetic demo clips
    python3 host/train/eval.py --clips host/data/pads_clips --part test

Writes results/eval_<name>.csv and prints medians and the worst person.
Predictors: none (ordinary spoon), nopred (cancel what you see, no look-ahead),
wflc (forced, no gate), wflcgate (Steady with no AI at all: the WFLC behind the
same referee and do-no-harm gate), ai (forced, still guarded), auto (what
Steady ships). Comparing auto with wflcgate shows what the AI itself adds.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import csv
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
SIM = Path(os.environ.get("STEADY_HOSTSIM", ROOT / "build" / "host" / "steady-hostsim"))
MODES = ["none", "nopred", "wflc", "wflcgate", "ai", "auto"]


def run(clip: Path, mode: str, profile: str, seconds: int) -> dict:
    extra = ["--mode", "auto", "--no-ai"] if mode == "wflcgate" else ["--mode", mode]
    out = subprocess.run([str(SIM), "--clip", str(clip), *extra, "--profile", profile,
                          "--seconds", str(seconds), "--json"], check=True, capture_output=True, text=True)
    r = json.loads(out.stdout)
    r["file"] = clip.name
    r["mode"] = mode   # wflcgate runs as "auto" without an AI: keep our name
    return r


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--clips", type=Path, required=True)
    ap.add_argument("--part", default=None, help="train/val/test from split.json")
    ap.add_argument("--profiles", nargs="+", default=["hobby", "digital"])
    ap.add_argument("--seconds", type=int, default=0,
                    help="scored seconds after a 3 s warm-up; 0 (default) = one pass over each clip, "
                         "never looping it")
    ap.add_argument("--min-rms", type=float, default=0.0, help="skip clips with less tremor (deg)")
    ap.add_argument("--name", default=None)
    ap.add_argument("--modes", nargs="+", default=MODES, choices=MODES)
    ap.add_argument("--parts", nargs="+", default=None, help="several parts, e.g. train val")
    args = ap.parse_args()
    if not SIM.exists():
        print("build first: make host", file=sys.stderr)
        return 1
    parts = args.parts or ([args.part] if args.part else None)
    if parts:
        split = json.loads((args.clips / "split.json").read_text())
        files = [args.clips / f for p in parts for f in split[p]]
    else:
        files = sorted(args.clips.glob("*.stc"))
    if args.min_rms > 0 and (args.clips / "index.csv").exists():
        with open(args.clips / "index.csv", newline="") as f:
            rms = {r["file"]: float(r["tremor_rms_deg"]) for r in csv.DictReader(f)}
        files = [f for f in files if rms.get(f.name, 1e9) >= args.min_rms]
    jobs = [(f, m, p) for f in files for m in args.modes for p in args.profiles]
    with cf.ThreadPoolExecutor() as ex:
        rows = list(ex.map(lambda j: run(j[0], j[1], j[2], args.seconds), jobs))

    name = args.name or (args.clips.name + ("_" + "+".join(parts) if parts else ""))
    out = ROOT / "results" / f"eval_{name}.csv"
    out.parent.mkdir(exist_ok=True)
    with open(out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)
    print(f"{len(files)} clips -> {out}\n")
    print(f"{'profile':8s} {'predictor':9s} {'median red.':>11s} {'worst':>7s} "
          f"{'spills/min plain':>17s} {'steady':>7s}")
    for p in args.profiles:
        for m in args.modes:
            sel = [r for r in rows if r["profile"] == p and r["mode"] == m]
            red = np.array([r["reduction"] for r in sel])
            sp_p = np.mean([r["spm_plain"] for r in sel])
            sp_s = np.mean([r["spm_steady"] for r in sel])
            print(f"{p:8s} {m:9s} {100 * np.median(red):10.1f}% {100 * red.min():6.1f}% {sp_p:17.1f} {sp_s:7.1f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
