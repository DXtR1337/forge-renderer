#!/usr/bin/env python3
"""Measure Forge on the same poses. Time a separate pass from pixel verification."""

import argparse
import csv
import hashlib
import json
import math
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1048576), b""):
            h.update(chunk)
    return h.hexdigest()


def measure(values):
    samples = sorted(values)
    return {
        "median_ms": round(statistics.median(samples), 4),
        "p95_ms": round(samples[math.ceil(.95 * len(samples)) - 1], 4),
        "total_ms": round(sum(samples), 4),
    }


def launch(args, cwd):
    t = time.perf_counter()
    p = subprocess.run(list(map(str, args)), cwd=cwd, stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    seconds = time.perf_counter() - t
    text = p.stderr.decode("utf-8", errors="replace")
    if p.returncode:
        raise RuntimeError(text)
    return seconds, text


def configuration(label):
    mode, _, batch = label.partition(":")
    batch = int(batch or 1)
    local = mode.endswith("-local")
    mode = mode.removesuffix("-local")
    if mode in ("reference", "packed"):
        flags = ["--path", mode]
    elif mode in ("tiles2", "tiles4", "tiles8"):
        flags = ["--path", "tiles", "--tile", mode[-1]]
    else:
        raise ValueError(f"Unknown path {label}")
    if local:
        if mode == "reference":
            raise ValueError("Reference always uses the per-call stack")
        flags.append("--local-stack")
    return flags + ["--batch", batch]


def verify(base, flags, opts, tmp):
    # The verification pass retains float sums. A pixel with a sub-LSB error
    # will still be detected even when the displayed colors happen to match.
    # Bound temporary readbacks independently of the length of the sequence.
    # Timing still uses one continuous process for each path and repetition.
    pixels = opts.width * opts.height
    free = shutil.disk_usage(tmp).free
    stride = 20 * pixels
    budget = min(256 << 20, free // 2)
    if stride > free // 2:
        raise RuntimeError(f"Insufficient temporary storage to verify a {stride}-byte frame")
    batch = max(1, budget // stride)
    out = {"rgba": [], "f32": []}
    for first in range(0, opts.frames, batch):
        count = min(batch, opts.frames - first)
        with tempfile.TemporaryDirectory(dir=tmp, prefix="tmp-verify-") as name:
            d = Path(name)
            launch(base + flags + ["--audit", "--out", "rgb.rgba", "--sums", "sum.f32",
                                   "--frames", count, "--start", opts.start + first], d)
            for ext, size in (("rgba", 4), ("f32", 16)):
                files = list(d.glob("*." + ext))
                if len(files) != count or any(p.stat().st_size != pixels * size for p in files):
                    raise ValueError(f"Missing or incomplete {ext} readback")
                if count > 1:
                    files.sort(key=lambda p: int(p.stem.rsplit("-", 1)[1]))
                out[ext].extend(digest(file) for file in files)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--scene", choices=["meridian", "eclipse"], default="meridian")
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=360)
    parser.add_argument("--start", type=int, default=95)
    parser.add_argument("--frames", type=int, default=4)
    parser.add_argument("--warmup", type=int, default=1)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--spp", type=int, default=15)
    parser.add_argument("--shutter", type=int, choices=(1, 3, 5, 7, 9), default=3)
    parser.add_argument("--quick-edges", action="store_true", help="use only fast edge predicates for all paths")
    parser.add_argument("--modes", default="reference,packed,tiles4",
                        help="comma-separated, e.g. reference,packed-local,packed,tiles4:2")
    parser.add_argument("--json", type=Path, help="write a new JSON file with all measured samples")
    opts = parser.parse_args()
    modes = opts.modes.split(",")
    if "reference" not in modes or len(set(modes)) != len(modes):
        parser.error("Choose distinct modes and include reference")
    if min(opts.frames, opts.repeats, opts.spp, opts.width, opts.height) < 1:
        parser.error("At least one sample, frame and repeat are required")
    if not 0 <= opts.warmup <= opts.start or opts.spp % opts.shutter:
        parser.error("Require 0 <= warmup <= start and spp divisible by shutter")
    if opts.json and opts.json.exists():
        parser.error("Choose a new report filename")
    exe = opts.executable.resolve(strict=True)
    executable_hash = digest(exe)
    shader_dir = exe.parent / "shaders"
    shaders = {p.name: digest(p) for p in sorted(shader_dir.glob("*.glsl"))}
    if not shaders:
        parser.error("Missing shaders next to the executable")
    for mode in modes:
        try:
            flags = configuration(mode)
            if not 1 <= flags[-1] <= 16:
                parser.error("Batch size must be from 1 to 16")
        except ValueError as exc:
            parser.error(str(exc))
    base = [exe, "render", "--shaders", shader_dir, "--scene", opts.scene, "--width", opts.width, "--height", opts.height,
            "--spp", opts.spp, "--shutter", opts.shutter, "--filter", "guided", "--rows", 0]
    if opts.quick_edges:
        base.append("--quick-edges")
    meta = {k: v for k, v in vars(opts).items() if k not in ("executable", "json")}
    with tempfile.TemporaryDirectory(prefix="tmp-forge-bench-") as tmp:
        _, adapter = launch([exe, "info"], tmp)
        print(adapter.strip(), flush=True)
        checks, runs = {}, []
        for mode in modes:
            checks[mode] = verify(base, configuration(mode), opts, tmp)
            print("Checked", mode, opts.frames, "frames", flush=True)
        mismatch = [label for label in modes if checks[label] != checks["reference"]]
        samples = {label: [] for label in modes}
        for rep in range(opts.repeats):
            offset = rep % len(modes)
            for label in modes[offset:] + modes[:offset]:
                csv_file = Path(tmp) / f"timing-{len(runs)}.csv"
                args = base + configuration(label) + ["--discard", "--stats", csv_file,
                        "--start", opts.start - opts.warmup, "--frames", opts.frames + opts.warmup]
                seconds, _ = launch(args, tmp)
                with csv_file.open(newline="") as stream:
                    rows = list(csv.DictReader(stream))[opts.warmup:]
                if [int(r["frame"]) for r in rows] != list(range(opts.start, opts.start + opts.frames)):
                    raise RuntimeError("Missing or out-of-order frames")
                data = [{k: float(r[k]) for k in ("cpu_pose_ms", "gpu_trace_ms", "gpu_post_ms", "frame_ms")}
                        for r in rows]
                samples[label].extend(data)
                runs.append(dict(mode=label, repeat=rep + 1, seconds=round(seconds, 6), data=data))
                print(f"Pass {rep+1} {label:12} {seconds:.3f}s including warmup and startup", flush=True)
        if digest(exe) != executable_hash:
            raise RuntimeError("Renderer binary changed during this run")
        if shaders != {p.name: digest(p) for p in sorted(shader_dir.glob("*.glsl"))}:
            raise RuntimeError("Shader sources changed during this run")
    report = {}
    for label, rows in samples.items():
        report[label] = {k: measure([row[k] for row in rows]) for k in rows[0]}
        report[label]["process_total_s"] = round(sum(v["seconds"] for v in runs if v["mode"] == label), 6)
    ref = report["reference"]["frame_ms"]["total_ms"]
    for label in modes:
        stats = report[label]["frame_ms"]
        ratio = ref / max(.0001, stats["total_ms"])
        passed = label not in mismatch
        report[label].update(exact=passed, speedup=round(ratio, 5) if passed else None)
        verdict = f"{ratio:.3f}x" if passed else "FAIL (different pixels)"
        print(f"{label:13} median {stats['median_ms']:8.3f} ms  p95 {stats['p95_ms']:8.3f} ms  {verdict}")
    if opts.json:
        with opts.json.open("x", encoding="utf-8") as file:
            json.dump(dict(adapter=[line for line in adapter.splitlines() if line.strip()], parameters=meta, executable=executable_hash,
                           shaders=shaders, checks=checks, measurements=report, runs=runs),
                      file, indent=2, allow_nan=False)
            file.write("\n")
    return int(bool(mismatch))


if __name__ == "__main__":
    sys.exit(main())
