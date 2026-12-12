#!/usr/bin/env python3
"""Train Steady's tremor predictor (PyTorch, CPU is enough).

    # Apache-clean default, no downloads (this is the committed model):
    python3 host/train/train.py --clips-synthetic --out host/train/out/synthetic
    # Real patients, after host/data/download_pads.py and make_clips.py:
    python3 host/train/train.py --clips host/data/pads_clips --out host/train/out/pads

PADS clips are split by PERSON (split.json from make_clips.py), so the
test people are never seen in training. Everything is seeded.

SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
from dataset import build  # noqa: E402

from steadypy import frontend as fe  # noqa: E402
from steadypy.clipfmt import read_clip  # noqa: E402
from steadypy.synth import random_clip  # noqa: E402


def load_split(clip_dir: Path) -> dict[str, list]:
    split = json.loads((clip_dir / "split.json").read_text())
    out = {}
    for part in ("train", "val", "test"):
        out[part] = [read_clip(clip_dir / f) for f in split[part]]
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--clips-synthetic", action="store_true")
    src.add_argument("--clips", type=Path, help="folder with .stc clips and split.json")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--n-train", type=int, default=240)
    ap.add_argument("--n-val", type=int, default=40)
    ap.add_argument("--epochs", type=int, default=30)
    ap.add_argument("--batch", type=int, default=1024)
    ap.add_argument("--lr", type=float, default=2e-3)
    ap.add_argument("--noise", type=float, default=0.5, help="gyro noise, deg/s (as imu-sim)")
    ap.add_argument("--seed", type=int, default=0)
    args = ap.parse_args()

    import torch
    from torch import nn

    torch.manual_seed(args.seed)
    np.random.seed(args.seed)
    t0 = time.time()
    if args.clips_synthetic:
        train_clips = [random_clip(1000 + i) for i in range(args.n_train)]
        val_clips = [random_clip(500000 + i) for i in range(args.n_val)]
        name = "synthetic-v1"
    else:
        parts = load_split(args.clips)
        train_clips, val_clips = parts["train"], parts["val"]
        name = f"pads-{args.clips.name}"
    xtr, ytr, _ = build(train_clips, args.noise, args.seed + 1)
    xva, yva, sva = build(val_clips, args.noise, args.seed + 2, stride=4)
    print(f"windows: train {len(xtr)}, val {len(xva)} ({time.time() - t0:.0f} s)")

    model = nn.Sequential(nn.Linear(fe.WINDOW, 64), nn.ReLU(), nn.Linear(64, 64), nn.ReLU(),
                          nn.Linear(64, len(fe.HORIZONS_MS)))
    opt = torch.optim.Adam(model.parameters(), lr=args.lr)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, args.epochs)
    xt, yt = torch.from_numpy(xtr), torch.from_numpy(ytr)
    xv, yv = torch.from_numpy(xva), torch.from_numpy(yva)
    best, best_state, log = float("inf"), None, []
    for epoch in range(args.epochs):
        model.train()
        perm = torch.randperm(len(xt))
        for i in range(0, len(xt), args.batch):
            b = perm[i:i + args.batch]
            loss = nn.functional.mse_loss(model(xt[b]), yt[b])
            opt.zero_grad()
            loss.backward()
            opt.step()
        sched.step()
        model.eval()
        with torch.no_grad():
            pv = model(xv)
            val = nn.functional.mse_loss(pv, yv).item()
            # error in degrees, relative to the tremor itself, per horizon
            err_deg = ((pv.numpy() - yva) * sva[:, None]) ** 2
            rel = np.sqrt(err_deg.mean(0) / ((yva * sva[:, None]) ** 2).mean(0))
        log.append({"epoch": epoch, "val_mse_norm": val, "rel_err_by_horizon": rel.round(4).tolist()})
        print(f"epoch {epoch:2d}  val {val:.4f}  rel err 5ms {rel[0]:.3f} 20ms {rel[3]:.3f} 40ms {rel[-1]:.3f}")
        if val < best:
            best, best_state = val, {k: v.clone() for k, v in model.state_dict().items()}

    model.load_state_dict(best_state)
    sd = model.state_dict()
    out = {
        "name": name, "in": fe.WINDOW, "h1": 64, "h2": 64, "out": len(fe.HORIZONS_MS),
        "norm_eps": fe.NORM_EPS, "horizons_ms": fe.HORIZONS_MS.tolist(),
        "decim": fe.DECIM, "rate_hz": fe.RATE_HZ, "seed": args.seed, "noise_dps": args.noise,
        "W1": sd["0.weight"].tolist(), "b1": sd["0.bias"].tolist(),
        "W2": sd["2.weight"].tolist(), "b2": sd["2.bias"].tolist(),
        "W3": sd["4.weight"].tolist(), "b3": sd["4.bias"].tolist(),
        "val_mse_norm": best,
    }
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "model.json").write_text(json.dumps(out))
    (args.out / "train_log.json").write_text(json.dumps(log, indent=1))
    print(f"saved {args.out / 'model.json'} (best val {best:.4f}, {time.time() - t0:.0f} s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
