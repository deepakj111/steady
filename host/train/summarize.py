#!/usr/bin/env python3
"""Summarise an evaluation CSV from eval.py: the figures the README quotes.

    python3 host/train/summarize.py results/eval_pads60_all.csv host/data/pads_clips/index.csv

The evaluation CSVs of real recordings stay on your machine (they are derived
from PADS, CC BY-NC-SA 4.0, and are not committed); this script only reads
them. "Worse" means more than 5% more motion than an ordinary spoon; "acted"
means the loop cancelled for at least 1% of the recording.
SPDX-License-Identifier: Apache-2.0
"""

import argparse
import csv
import random
import statistics as st
from collections import defaultdict

ACTED = 0.01   # share of the recording the loop spent cancelling
WORSE = -0.05  # more than 5% worse than an ordinary spoon


def load(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def pct(x):
    return f"{100 * x:5.1f}%"


def line(label, rows, idx):
    if not rows:
        print(f"  {label:34s} (none)")
        return
    red = [float(r["reduction"]) for r in rows]
    acted = [r for r in rows if float(r["share_ai"]) + float(r["share_wflc"]) >= ACTED]
    worse = [r for r in rows if float(r["reduction"]) < WORSE]
    added = max(float(r["rms_residual"]) - float(r["rms_tremor"]) for r in rows)
    people = len({idx[r["file"]]["subject"] for r in rows})
    sp, ss = (sum(int(r[k]) for r in rows) for k in ("spills_plain", "spills_steady"))
    print(f"  {label:34s} n {len(rows):3d} ({people:2d} people)  mean {pct(st.mean(red))}  "
          f"median {pct(st.median(red))}  worst {pct(min(red))}  worse {len(worse):2d}  "
          f"acted {len(acted):2d}  most added {max(added, 0):.3f} deg  spills {sp}->{ss}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("csv", help="output of eval.py")
    ap.add_argument("index", help="index.csv of the clips")
    ap.add_argument("--profile", default="hobby")
    args = ap.parse_args()
    idx = {r["file"]: r for r in load(args.index)}
    rows = [r for r in load(args.csv) if r["profile"] == args.profile and r["file"] in idx]
    by_mode = defaultdict(list)
    for r in rows:
        by_mode[r["mode"]].append(r)
    def trem(r):
        return float(idx[r["file"]]["tremor_rms_deg"])

    for mode, rs in by_mode.items():
        print(f"{mode} ({args.profile} servo)")
        line("all recordings", rs, idx)
        incl = [r for r in rs if trem(r) >= 0.3]
        line(">= 0.3 deg in the tremor band", incl, idx)
        line("  of which >= 1 deg", [r for r in incl if trem(r) >= 1.0], idx)
        line("  of which held out from tuning", [r for r in incl if idx[r["file"]]["split"] == "test"], idx)
        line("  of which healthy controls", [r for r in incl if idx[r["file"]]["condition"] == "Healthy"], idx)
        line("  of which drinking task", [r for r in incl if idx[r["file"]]["task"] == "DrinkGlas"], idx)
        line("  of which not drinking", [r for r in incl if idx[r["file"]]["task"] != "DrinkGlas"], idx)
        line("healthy controls, all recordings", [r for r in rs if idx[r["file"]]["condition"] == "Healthy"], idx)
    if "auto" in by_mode and "wflcgate" in by_mode:
        ai_gain(by_mode, idx, trem)


def ai_gain(by_mode, idx, trem, reps=10000):
    """What the AI adds on the >= 1 deg recordings: Steady minus the classic
    filter behind the same referee and gate, averaged per person, with a 95%
    interval from resampling people (not recordings)."""
    w = {r["file"]: float(r["reduction"]) for r in by_mode["wflcgate"]}
    per = defaultdict(list)
    for r in by_mode["auto"]:
        if trem(r) >= 1.0 and r["file"] in w:
            per[idx[r["file"]]["subject"]].append(float(r["reduction"]) - w[r["file"]])
    people = [st.mean(v) for v in per.values()]
    if len(people) < 2:
        return
    rng = random.Random(1)
    boot = sorted(st.mean(rng.choices(people, k=len(people))) for _ in range(reps))
    lo, hi = boot[int(0.025 * reps)], boot[int(0.975 * reps) - 1]
    print(f"AI's gain on >= 1 deg, per person ({len(people)} people): {100 * st.mean(people):+.1f} points, "
          f"95% interval {100 * lo:+.1f} to {100 * hi:+.1f}")


if __name__ == "__main__":
    main()
