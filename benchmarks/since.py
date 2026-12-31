#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Ask whether the comparison with Blender and Three.js still describes this code.

  python benchmarks/since.py OLD_FORGE NEW_FORGE meridian.forge

Repeats the Forge job of docs/comparison.md with two builds in turns, on the same card and the same scene,
and compares the time between saved frames and every byte of the linear images. The scene file is in the
v0.1.0 release, and benchmarks/README.md shows how to make it. Close everything else that uses the card.
"""
import argparse
import hashlib
import json
import platform
import re
import statistics
import subprocess as sp
import tempfile
import time
from pathlib import Path

from film_look import busy, program

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT / "docs" / "benchmarks" / "packed-since-0.1.0.json"
FIXTURE = "5f5ab4b6726a1abc232214612d742eb6b619f84313ad39ff936eed056e9725c8"
JOB = ("--width 512 --height 288 --spp 12 --frames 6 --start 95 --shutter 1 --fps 24 --filter off --rows 0 "
       "--path packed --batch 1 --discard").split()
ROUNDS = 6  # the first one warms up


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(exe, scene):
    with tempfile.TemporaryDirectory(prefix="tmp-forge-since-") as d:
        start, saved, card = time.perf_counter(), [], {}
        args = [exe, "render", "--input", scene, *JOB, "--stats", Path(d) / "stats.csv", "--pfm", Path(d) / "rgb.pfm"]
        with sp.Popen(args, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT, text=True) as p:
            for line in p.stdout:
                if re.match(r"Frame [0-9]+ [|]", line):
                    saved.append(time.perf_counter() - start)
                if line.startswith("Forge | "):
                    card = dict(renderer=line.strip())
        if p.returncode or len(saved) != 6:
            raise SystemExit(f"{exe} stopped with code {p.returncode} after {len(saved)} frames")
        return dict(total_s=round(time.perf_counter() - start, 3), first_ms=round(1000 * saved[0], 1),
                    between_ms=[round(1000 * (b - a), 1) for a, b in zip(saved, saved[1:])],
                    images=[digest(f) for f in sorted(Path(d).glob("*.pfm"))], **card)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("old", type=Path)
    parser.add_argument("new", type=Path)
    parser.add_argument("scene", type=Path)
    parser.add_argument("--force", action="store_true", help="measure although the card is busy")
    args = parser.parse_args()
    if digest(args.scene) != FIXTURE:
        raise SystemExit("This is not the scene of the comparison")
    exe = dict(old=program(args.old), new=program(args.new))
    load = busy()
    if (load or 0) > 10 and not args.force:
        raise SystemExit(f"The graphics card is {load}% busy. Times would be wrong.")
    runs = []
    for i in range(ROUNDS):
        for name in ("old", "new") if i % 2 else ("new", "old"):
            r = run(exe[name], args.scene)
            if i:
                runs.append(dict(build=name, **r))
    median = {n: round(statistics.median(v for r in runs if r["build"] == n for v in r["between_ms"]), 1) for n in exe}
    images = {n: {tuple(r["images"]) for r in runs if r["build"] == n} for n in exe}
    same = images["old"] == images["new"] and len(images["old"]) == 1
    report = dict(schema="forge-since/1", measured=time.strftime("%Y-%m-%d"), system=platform.platform(),
                  executables={n: digest(e) for n, e in exe.items()}, scene=FIXTURE, job=JOB,
                  median_between_ms=median, same_images=same, runs=runs)
    REPORT.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(f"Between saved frames: old {median['old']} ms, new {median['new']} ms. Same images: {same}")


if __name__ == "__main__":
    main()
