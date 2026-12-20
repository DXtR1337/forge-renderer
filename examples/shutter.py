#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reproduce the Meridian exposure used by Forge Darkroom in a new directory."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess as sp
import sys
import tempfile

from reel import fill

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--small", action="store_true", help="use 256 × 144 with 8 paths per phase")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    exe = args.forge.resolve(strict=True)
    w, h, spp = (256, 144, 72) if args.small else (960, 540, 1728)
    motion = ["--fps", "6", "--start", "25", "--exposure", "1", "--shutter", "9"]
    plate = args.output / "Meridian.fneg"
    reference = args.output / "original.pfm"
    reader = [sys.executable, "-B", ROOT / "tools/negative.py", plate]
    with tempfile.TemporaryDirectory(prefix="tmp-lens-", dir=args.output) as directory:
        tmp = Path(directory)
        scene = tmp / "long.forge"
        command = [exe, "export", "--scene", "meridian", *motion, "--out", "-"]
        with sp.Popen(command, stdout=sp.PIPE) as producer:
            with scene.open("xb") as out:
                fill(producer.stdout, out, "orbit", 2., 1, 9)
            if producer.wait():
                raise RuntimeError("Scene export failed")
        sp.run([exe, "render", "--input", scene, *motion, "--width", str(w), "--height", str(h),
                "--spp", str(spp), "--batch", "2", "--filter", "off", "--audit", "--negative", plate,
                "--pfm", reference, "--out", args.output / "print.png", "--stats-json", args.output / "timings.json"],
               check=True)
        proof = tmp / "neutral.pfm"
        sp.run([*reader, "--out", proof, "--html", args.output / "Forge-Darkroom.html"], check=True)
        if proof.read_bytes() != reference.read_bytes():
            raise RuntimeError("Neutral replay differs from the original PFM")
    print("Neutral replay matched", sha256(reference.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
