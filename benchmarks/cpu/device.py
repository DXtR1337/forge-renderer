#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recreate the nine-pose benchmark scene and optionally compare the builders on an OpenGL device."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess as sp
import sys
import time
from check import device

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "examples"))
from reel import fill

MOTION = ["--fps", "6", "--start", "25", "--exposure", "1", "--shutter", "9"]


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def measure(exe, base, scene):
    rows = []
    for case, w, h, spp in [("small", 192, 108, 9), ("study", 512, 288, 54)]:
        for index in range(-1, 6):
            for mode in (["avx2", "scalar"] if index % 2 else ["scalar", "avx2"]):
                prefix = base / f"{case}-{mode}-{index}"
                file, out, raw = (prefix.with_suffix(ext) for ext in (".json", ".png", ".f32"))
                cmd = [exe, "render", "--input", scene, *MOTION, "--spp", str(spp), "--width", str(w),
                       "--height", str(h), "--builder", mode, "--batch", "2", "--filter", "off",
                       "--out", out, "--sums", raw, "--stats-json", file, "--audit"]
                start = time.perf_counter()
                with (base / "render.log").open("ab") as log:
                    sp.run(cmd, stdout=log, stderr=log, check=True)
                ms = (time.perf_counter() - start) * 1000
                data = json.loads(file.read_bytes())
                if not data["complete"] or data["builder"] != mode or data["written"] != 1:
                    raise RuntimeError(f"Incomplete run {prefix.name}")
                rows.append(dict(case=case, builder=mode, pair=index, width=w, height=h, spp=spp,
                                 process_ms=ms, png=sha(out), hdr=sha(raw), **data["frames"][0]))
            if any(rows[-1][k] != rows[-2][k] for k in ("hdr", "png")):
                raise RuntimeError(f"Different image in {case} pair {index}")
    info = Path("/proc/cpuinfo")
    lines = info.read_text().splitlines() if info.exists() else []
    cpu = next((t.split(":")[-1].strip() for t in lines if t.startswith("model name")), "unknown")
    record = dict(cpu=cpu, exe=sha(exe), scene=sha(scene), measurements=rows)
    (base / "builder.json").write_text(json.dumps(record, indent=2, allow_nan=False) + "\n")
    device(record)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("output", type=Path, help="directory to create")
    parser.add_argument("--render", action="store_true", help="run 28 render processes after export")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    exe = args.forge.resolve(strict=True)
    scene = args.output / "capture.forge"
    cmd = [exe, "export", "--scene", "meridian", *MOTION, "--out", "-"]
    with sp.Popen(cmd, stdout=sp.PIPE) as producer:
        with scene.open("xb") as out:
            fill(producer.stdout, out, "orbit", 2., 1, 9)
        if producer.wait():
            raise RuntimeError("Scene export failed")
    print(scene.name, sha(scene), scene.stat().st_size)
    if args.render:
        measure(exe, args.output, scene)


if __name__ == "__main__":
    main()
