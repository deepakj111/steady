#!/usr/bin/env python3
"""Download the PADS smartwatch dataset (PhysioNet, open access).

    python3 host/data/download_pads.py                 # the tremor tasks only (~280 MB)
    python3 host/data/download_pads.py --mode zip      # everything (735 MB zip)

PADS: Varghese, J. et al., "PADS - Parkinson's Disease Smartwatch dataset",
PhysioNet, v1.0.0 (2024), https://doi.org/10.13026/m0w9-zx22
Licence: CC BY-NC-SA 4.0. The data and anything derived from it (clips,
PADS-trained weights) must NOT be committed to Steady's Apache-2.0 repo;
everything is written under host/data/raw/, which git ignores.

Files are checked against the dataset's own SHA256SUMS.txt.

SPDX-License-Identifier: Apache-2.0 (this script; not the data)
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import hashlib
import json
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

BASE = "https://physionet.org/files/parkinsons-disease-smartwatch/1.0.0/"
ZIP = "https://physionet.org/content/parkinsons-disease-smartwatch/get-zip/1.0.0/"
N_SUBJECTS = 469
DEFAULT_TASKS = ["Relaxed", "StretchHold", "HoldWeight", "DrinkGlas"]
UA = {"User-Agent": "steady-hackathon-downloader/1.0"}


def fetch(url: str, dest: Path, tries: int = 4) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    for attempt in range(tries):
        try:
            req = urllib.request.Request(url, headers=UA)
            with urllib.request.urlopen(req, timeout=60) as r, open(dest.with_suffix(".part"), "wb") as f:
                while chunk := r.read(1 << 16):
                    f.write(chunk)
            dest.with_suffix(".part").replace(dest)
            return
        except OSError as e:
            if attempt == tries - 1:
                raise RuntimeError(f"{url}: {e}") from e
            time.sleep(2 ** attempt)


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=Path(__file__).resolve().parent / "raw" / "pads")
    ap.add_argument("--mode", choices=["files", "zip"], default="files")
    ap.add_argument("--tasks", nargs="+", default=DEFAULT_TASKS)
    ap.add_argument("--both-wrists", action="store_true", help="default: dominant wrist only")
    ap.add_argument("--subjects", type=int, default=N_SUBJECTS, help="first N subjects (for a quick try)")
    ap.add_argument("--jobs", type=int, default=8)
    args = ap.parse_args()
    out: Path = args.out
    print("PADS is licensed CC BY-NC-SA 4.0. Downloaded data stays in", out, "(git-ignored).")

    if args.mode == "zip":
        z = out.parent / "pads.zip"
        if not z.exists():
            print("downloading 735 MB zip ...")
            fetch(ZIP, z)
        with zipfile.ZipFile(z) as zf:
            zf.extractall(out.parent)
        print("extracted under", out.parent)
        return 0

    sums_path = out / "SHA256SUMS.txt"
    if not sums_path.exists():
        fetch(BASE + "SHA256SUMS.txt", sums_path)
    sums = {}
    for line in sums_path.read_text().splitlines():
        parts = line.split()
        if len(parts) == 2:
            sums[parts[1].lstrip("*").lstrip("./")] = parts[0]

    def get(rel: str) -> str:
        dest = out / rel
        want = sums.get(rel)
        if dest.exists() and (want is None or sha256(dest) == want):
            return "cached"
        fetch(BASE + rel, dest)
        if want and sha256(dest) != want:
            dest.unlink()
            raise RuntimeError(f"checksum mismatch: {rel}")
        return "ok"

    subjects = [f"{i:03d}" for i in range(1, args.subjects + 1)]
    with cf.ThreadPoolExecutor(args.jobs) as ex:
        list(ex.map(get, [f"patients/patient_{s}.json" for s in subjects]))

    wanted = []
    for s in subjects:
        info = json.loads((out / f"patients/patient_{s}.json").read_text())
        dominant = "LeftWrist" if str(info.get("handedness", "right")).lower().startswith("l") else "RightWrist"
        wrists = ["LeftWrist", "RightWrist"] if args.both_wrists else [dominant]
        wanted += [f"movement/timeseries/{s}_{t}_{w}.txt" for t in args.tasks for w in wrists]

    done = failed = 0
    with cf.ThreadPoolExecutor(args.jobs) as ex:
        futures = {ex.submit(get, rel): rel for rel in wanted}
        for fut in cf.as_completed(futures):
            try:
                fut.result()
                done += 1
            except RuntimeError as e:
                failed += 1
                print("  ", e, file=sys.stderr)
            if (done + failed) % 100 == 0:
                print(f"  {done + failed}/{len(wanted)}")
    print(f"done: {done} files, {failed} failed, in {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
