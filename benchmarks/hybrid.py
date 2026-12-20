#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Replay or verify the four-way Meridian experiment with a precomputed light field."""
import argparse
import csv
from hashlib import sha256
import json
from math import ceil, isfinite
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess as sp
import sys

from verify import require

ROOT = Path(__file__).resolve().parent
MODES = ["forge", "webgl-1", "webgl-hybrid", "webgl-pt"]


def schedule():
    yield "warm", 1, MODES
    for i in range(len(MODES)):
        yield f"h{i+1}", 6, MODES[i:] + MODES[:i]


def check(rows, bake):
    keys = set()
    for tag, count, modes in schedule():
        for engine in modes:
            key = tag + "-" + engine
            keys.add(key)
            r = rows[key]
            require((r["width"], r["height"], r["input_frames"]) == (512, 288, count), key)
            require((r["tag"], r["engine"]) == (tag, engine), key)
            require(r["scene_sha256"] == bake["scene_sha256"], key)
            require(r["spp"] == (12 if engine in ("forge", "webgl-pt") else 1), key)
            stamps = r["finish_ms"]
            require(len(stamps) == count and stamps[0] == r["first_ms"] > 0, key)
            require(isfinite(r["total_ms"]) and r["total_ms"] >= stamps[-1], key)
            require(all(x < y for x, y in zip(stamps, stamps[1:])), key)
            require([round(b-a, 4) for a, b in zip(stamps, stamps[1:])] == r["next_ms"], key)
            require(len(r["outputs"]) == len(set(r["outputs"].values())) == count, key)
            require(all(re.fullmatch(r"[a-f0-9]{64}", digest) for digest in r["outputs"].values()), key)
            if engine == "webgl-hybrid":
                require(r["cache_sha256"] == bake["cache_sha256"], key)
            if engine == "forge":
                frames = r["internal_frames"]
                require([int(f["frame"]) for f in frames] == list(range(95, 95+count)), key)
                require(all(f["filter"] == "off" and f["path"] == "packed" for f in frames), key)
            else:
                g = r["webgl"]
                require(not re.search(r"swiftshader|llvmpipe|basic render|software", g["gpu"], re.I), key)
                require(len(g["frameMs"]) == count == len(g["projectionErrors"]), key)
                require(all(0 < ms < 1e6 for ms in g["frameMs"]), key)
                require(all(0 <= error < .001 for error in g["projectionErrors"]), key)
                require((g["count"], g["spp"]) == (count, r["spp"]), key)
                require(g["mode"] == {"webgl-hybrid": "hybrid", "webgl-pt": "path",
                                      "webgl-1": "raster"}[engine], key)
    require(set(rows) == keys, "campaign")
    require(0 < bake["total_s"] < 1e6 and
            abs(bake["total_s"] - bake["field_s"] - bake["reflection_and_pack_s"]) < 1e-6, "bake time")
    summary = {}
    for mode in MODES:
        group = [rows[f"h{k}-{mode}"] for k in range(1, 5)]
        stats = {"first": median(x["first_ms"] for x in group),
                 "next": median(dt for x in group for dt in x["next_ms"]),
                 "total": median(x["total_ms"] for x in group)}
        if mode != "forge":
            stats["draw_read"] = median(dt for x in group for dt in x["webgl"]["frameMs"][1:])
        print(mode, " ".join(f"{k} {v:.3f}" for k, v in stats.items()))
        summary[mode] = stats
    print("Estimated frames to recover the bake. Single process, median intervals, saved RGB32F.")
    hybrid = summary["webgl-hybrid"]
    for engine in MODES:
        if engine == "webgl-hybrid":
            continue
        extra = 1000*bake["total_s"] + hybrid["first"] - summary[engine]["first"]
        delta = summary[engine]["next"] - hybrid["next"]
        frames = 1 if extra <= 0 else (1 + ceil(extra/delta) if delta > 0 else "no crossover")
        print(engine, frames)
    return summary


def archived(root):
    data = json.loads((root / "timing.json").read_text(encoding="utf-8"))
    rows = data["runs"]
    bake = json.loads((root / "bake.json").read_text(encoding="utf-8"))
    require(data["bake"] == bake, "cache")
    check(rows, bake)
    trace, frames = 0., 0
    for name in ("field", "gloss"):
        file = root / (name + ".csv")
        require(sha256(file.read_bytes()).hexdigest() == data["files"][file.name], name)
        with file.open(newline="") as src:
            passes = list(csv.DictReader(src))
        n = 6 if name == "gloss" else 6*bake["grid"][0]*bake["grid"][1]*bake["grid"][2]
        prefix = "reflection" if name == "gloss" else "diffuse"
        face = bake[prefix + "_face"]
        require([int(p["frame"]) for p in passes] == list(range(n)), name)
        for p in passes:
            require(int(p["width"]) == int(p["height"]) == face, name)
            require(int(p["spp"]) == bake[prefix + "_spp"], name)
            ms = float(p["gpu_trace_ms"])
            require(0 < ms < 1e6, name)
            trace += ms
        frames += n
    for mode in MODES:
        view = data["views"][mode]
        require(view["source_sha256"] == rows["h1-"+mode]["outputs"]["rgb-000095.pfm"], mode)
        require(sha256((root / (mode+".png")).read_bytes()).hexdigest() == view["png_sha256"], mode)
    print(f"{frames} cameras, {trace/1000:.3f} s trace, {bake['total_s']:.3f} s overall")
    print(len(rows), "jobs,", sum(r["input_frames"] for r in rows.values()), "saved frame records")


def run(args):
    required = ("forge", "scene", "cache", "chrome", "output")
    if any(not getattr(args, key) for key in required):
        raise ValueError("Supply the renderer, shared scene, cache, Chrome and a fresh output directory")
    args.output.mkdir(parents=True, exist_ok=False)
    if shutil.disk_usage(args.output).free < 1_000_000_000:
        raise ValueError("Allow 1 GB for the browser profile and measurements")
    bake = json.loads(args.cache.with_name("bake.json").read_text(encoding="utf-8"))
    require(sha256(args.scene.read_bytes()).hexdigest() == bake["scene_sha256"], "scene")
    require(sha256(args.cache.read_bytes()).hexdigest() == bake["cache_sha256"], "cache")
    rows = {}
    for tag, count, modes in schedule():
        for engine in modes:
            if engine == "forge":
                cmd = [ROOT / "native/run.py", tag, engine, "--forge", args.forge]
            else:
                cmd = [ROOT / "three/run.py", tag, engine, "--chrome", args.chrome,
                       "--cache", args.cache, "--require-gpu", args.require_gpu]
                if args.angle:
                    cmd += ["--angle", args.angle]
                if args.isolated_root:
                    cmd += ["--isolated-root"]
            cmd += ["--scene", args.scene, "--spp", 12, "--frames", count, "--output", args.output]
            sp.run([sys.executable, "-B", *map(str, cmd)], check=True)
            key = f"{tag}-{engine}"
            directory = args.output / key
            row = json.loads((directory / "times.json").read_text(encoding="utf-8"))
            for name, digest in row["outputs"].items():
                require(re.fullmatch(r"rgb(-\d{6})?\.pfm", name), key)
                require(sha256((directory / name).read_bytes()).hexdigest() == digest, key)
            rows[key] = row
    summary = check(rows, bake)
    result = {"runs": rows, "bake": bake, "medians_ms": summary}
    (args.output / "summary.json").write_text(json.dumps(result, indent=2, allow_nan=False)+"\n",
                                               encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="Run the experiment with hardware rendering")
    parser.add_argument("--forge", type=Path)
    parser.add_argument("--scene", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--angle", choices=("d3d11", "gl", "metal", "vulkan"))
    parser.add_argument("--require-gpu", default="")
    parser.add_argument("--isolated-root", action="store_true",
                        help="Trusted local test in a disposable Linux VM running as root")
    parser.add_argument("--output", type=Path)
    options = parser.parse_args()
    if options.run:
        run(options)
    else:
        archived(ROOT / "results" / "t4")
