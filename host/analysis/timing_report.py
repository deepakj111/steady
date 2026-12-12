#!/usr/bin/env python3
"""Timing report from steady-tap recordings (target/tests/timing-runs.sh).

    scp -r root@TARGET:/data/steady/rec results/rec
    python3 host/analysis/timing_report.py results/rec/A.csv results/rec/B.csv ... \
        --out results/timing

(.csv.gz works too: the committed recordings are results/target-rec/*.csv.gz.)

Writes <out>.md (a table: per run, cycles, deadline misses, wake-up delay
percentiles, compute time, sample-to-servo time) and <out>.png (wake-up
delay distribution per run, log count). Numbers are what the target
measured; nothing is estimated here.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import argparse
import csv
import gzip
import sys
from pathlib import Path

import numpy as np


def load(path: Path) -> dict[str, np.ndarray]:
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", newline="") as f:
        rows = [r for r in csv.reader(line for line in f if not line.startswith("#"))]
    head, body = rows[0], rows[1:]
    cols = {h: np.array([float(r[i]) for r in body if len(r) == len(head)]) for i, h in enumerate(head)}
    return cols


def summarise(name: str, c: dict[str, np.ndarray]) -> dict:
    n = len(c["k"])
    if n == 0:
        return {"run": name, "cycles": 0}
    us = lambda a: a / 1000.0  # noqa: E731
    gaps = np.diff(c["k"]) if n > 1 else np.array([1.0])
    return {
        "run": name,
        "cycles": n,
        "seconds": n * 0.002,
        "missed": int(n - c["deadline_met"].sum()),
        "skipped_samples": int((gaps[gaps > 1] - 1).sum()),
        "wake_p50_us": float(np.percentile(us(c["wake_ns"]), 50)),
        "wake_p99_us": float(np.percentile(us(c["wake_ns"]), 99)),
        "wake_p999_us": float(np.percentile(us(c["wake_ns"]), 99.9)),
        "wake_max_us": float(us(c["wake_ns"]).max()),
        "compute_max_us": float(us(c["compute_ns"]).max()),
        "total_p99_us": float(np.percentile(us(c["total_ns"]), 99)),
        "total_max_us": float(us(c["total_ns"]).max()),
        "ai_share": float((c["src"] == 2).mean()),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("csv", nargs="+", type=Path)
    ap.add_argument("--out", type=Path, default=Path("results/timing"))
    args = ap.parse_args()
    runs = [(p.name.split(".")[0], load(p)) for p in args.csv]
    stats = [summarise(n, c) for n, c in runs]

    keys = ["run", "cycles", "missed", "skipped_samples", "wake_p50_us", "wake_p99_us", "wake_p999_us",
            "wake_max_us", "compute_max_us", "total_p99_us", "total_max_us", "ai_share"]
    lines = ["| " + " | ".join(keys) + " |", "|" + "---|" * len(keys)]
    for s in stats:
        lines.append("| " + " | ".join(
            (f"{s[k]:.1f}" if isinstance(s.get(k), float) else str(s.get(k, ""))) for k in keys) + " |")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    md = args.out.with_suffix(".md")
    md.write_text("# Steady timing runs (measured on the target)\n\n"
                  "Deadline: servo command sent within 2 ms of the sample stamp. "
                  "Times in microseconds.\n\n" + "\n".join(lines) + "\n")
    print(md.read_text())

    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed: table only", file=sys.stderr)
        return 0
    fig, ax = plt.subplots(figsize=(8, 4), dpi=120)
    bins = np.arange(0, 2001, 20)
    for name, c in runs:
        if len(c["k"]):
            ax.hist(np.clip(c["wake_ns"] / 1000.0, 0, 2000), bins=bins, histtype="step", linewidth=2, label=name)
    ax.set_yscale("log")
    ax.set_xlabel("steady-ctl wake-up delay after the sample (µs)")
    ax.set_ylabel("cycles (log)")
    ax.spines[["top", "right"]].set_visible(False)
    ax.legend(frameon=False)
    fig.tight_layout()
    fig.savefig(args.out.with_suffix(".png"))
    print(f"wrote {md} and {args.out.with_suffix('.png')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
