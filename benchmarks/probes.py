#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Time the probe atlas and compare every linear RGB32F face before projection."""
import argparse
import csv
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
from statistics import median
import subprocess as sp
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "examples/hybrid/bake.py"


def require(condition, message):
    if not condition:
        raise ValueError(f"Check failed for {message}")


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def fingerprints(args):
    return dict(binary=digest(args.forge), scene=digest(args.scene), bake=digest(SCRIPT),
                shaders={p.name: digest(p) for p in sorted((ROOT / "shaders").glob("*.glsl"))})


def schedule():
    yield 0, "planes"
    yield 0, "atlas"
    for r in range(1, 5):
        for mode in (["planes", "atlas"] if r % 2 else ["atlas", "planes"]):
            yield r, mode


def pass_times(path, count, width, height, samples):
    with path.open(newline="") as src:
        rows = list(csv.DictReader(src))
    require(len(rows) == count, "probe render count")
    for i, row in enumerate(rows):
        require((int(row["width"]), int(row["height"]), int(row["spp"]), int(row["frame"])) ==
                (width, height, samples, i), "probe camera dimensions")
        require(row["path"] == "packed" and row["filter"] == "off", "probe shading")
    return dict(images=count, width=width, height=height, samples=samples,
                trace_ms=[float(r["gpu_trace_ms"]) for r in rows],
                frames_ms=[float(r["frame_ms"]) for r in rows])


def inspect(path, mode, small, refs):
    # Defer NumPy until a render is requested. Verification only needs the standard library.
    import numpy as np
    sys.path.insert(0, str(SCRIPT.parent))
    from bake import read_pfm, unpack_atlas
    meta = json.loads((path / "bake.json").read_text())
    require(meta["cache_sha256"] == digest(path / "light.bin"), "cache fingerprint")
    atlas = mode == "atlas"
    require(meta["atlas"] == atlas, "atlas mode")
    n, size, gloss = (18, 8, 64) if small else (405, 24, 256)
    total = n * 6
    count = (1 if small else 5) if atlas else total
    images = []
    w, h = (27 * size, total // (27 * count) * size) if atlas else (size, size)
    for k in range(count):
        name = "cube.pfm" if count == 1 else f"cube-{k:06d}.pfm"
        data = read_pfm(path / "field" / name, w, h)
        if atlas:
            images.extend(unpack_atlas(data, size).reshape(-1, size, size, 3))
        else:
            images.append(data)
    other = [read_pfm(path / "gloss" / f"cube-{k:06d}.pfm", gloss) for k in range(6)]
    for key, group in (("field", images), ("gloss", other)):
        pixels = np.stack(group)
        ref = refs.setdefault((small, key), pixels)
        require(len(pixels) == (total if key == "field" else 6), "camera count")
        diff = np.any(pixels.view("<u4") != ref.view("<u4"), axis=3)
        info = pass_times(path / key / "passes.csv", count if key == "field" else 6,
                          w if key == "field" else gloss, h if key == "field" else gloss,
                          meta["diffuse_spp" if key == "field" else "reflection_spp"])
        info.update(rgb32f=sha256(pixels.tobytes()).hexdigest(), different_pixels=int(diff.sum()),
                    max_abs_error=float(abs(pixels-ref).max()), views=len(pixels))
        meta[key] = info
    return meta


def measure(args):
    require(not args.output.exists(), "new output file")
    device = sp.run([args.forge, "info"], check=True, capture_output=True, timeout=60).stderr.decode()
    match = re.search(r"^Forge \| (.+?) \| OpenGL ([^\r\n]+)", device, re.M)
    require(match and not re.search("software|swiftshader|llvmpipe|softpipe", match[1], re.I), "GPU")
    data = dict(format=1, device=list(match.groups()), files=fingerprints(args), jobs=[])
    refs = {}
    env = dict(os.environ, OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="1")
    for trial, mode in schedule():
        with tempfile.TemporaryDirectory(prefix="tmp-probes-", dir=args.output.parent) as tmp:
            out = Path(tmp) / "shot"
            cmd = [sys.executable, "-B", SCRIPT, args.forge, args.scene, out]
            if mode == "atlas":
                cmd.append("--atlas")
            if not trial:
                cmd.append("--small")
            try:
                sp.run(cmd, check=True, timeout=900, env=env)
                meta = inspect(out, mode, not trial, refs)
            except Exception:
                for file in out.glob("*/render.log"):
                    print(file.read_text(errors="replace")[-1800:], file=sys.stderr)
                raise
            print(trial, mode, meta["field"]["different_pixels"], "field pixels changed", flush=True)
            data["jobs"].append(dict(round=trial, mode=mode, **meta))
    require(fingerprints(args) == data["files"], "unchanged inputs")
    with args.output.open("x", encoding="utf-8") as file:
        json.dump(data, file, allow_nan=False, separators=(",", ":"))
        file.write("\n")
    return data


def verify(data):
    require(data["format"] == 1 and len(data["device"]) == 2, "format")
    require(len(data["jobs"]) == len(list(schedule())), "complete paired jobs")
    ref = {}
    for job, (trial, mode) in zip(data["jobs"], schedule()):
        atlas = mode == "atlas"
        require((job["round"], job["mode"], job["atlas"]) == (trial, mode, atlas), "order")
        require(job["scene_sha256"] == data["files"]["scene"], "input")
        require(math.isclose(job["field_s"] + job["reflection_and_pack_s"], job["total_s"]), "duration")
        for key in ("field_s", "reflection_and_pack_s", "total_s"):
            require(math.isfinite(job[key]) and job[key] > 0, "wall time")
        n, size, gloss = (405, 24, 256) if trial else (18, 8, 64)
        require(math.prod(job["grid"]) == n and job["coefficients"] == 9, "probe volume")
        require(job["bytes"] == 56 + 9 * n * 8 + gloss**2 * 32, "cache bytes")
        require(job["diffuse_images"] == ((5 if trial else 1) if atlas else n*6), "diffuse images")
        for key, count, views, side, spp in (("field", job["diffuse_images"], n*6, size, 16 if trial else 2),
                                              ("gloss", 6, 6, gloss, 64 if trial else 3)):
            info = job[key]
            require(info["samples"] == spp and info["images"] == count and info["views"] == views, key)
            require(count * info["width"] * info["height"] == side**2 * views, "ray grid")
            for k in ("trace_ms", "frames_ms"):
                require(len(info[k]) == count and all(math.isfinite(x) and x >= 0 for x in info[k]), k)
            original = ref.setdefault((not trial, key), info["rgb32f"])
            require(re.fullmatch(r"[a-f0-9]{64}", info["rgb32f"]), "RGB32F fingerprint")
            require((original == info["rgb32f"]) == (info["different_pixels"] == 0), "digest and count")
            require(info["different_pixels"] == 0 and info["max_abs_error"] == 0, "bitwise radiance")
        cache = ref.setdefault((not trial, "cache"), job["cache_sha256"])
        require(re.fullmatch(r"[a-f0-9]{64}", cache) and job["cache_sha256"] == cache, "packed cache")
    print(*data["device"], "all RGB32F faces and final caches matched")
    for mode in ("planes", "atlas"):
        jobs = [j for j in data["jobs"] if j["mode"] == mode and j["round"]]
        durations = [j["total_s"] for j in jobs]
        print(mode, "field, trace only, entire bake (seconds)",
              round(median(j["field_s"] for j in jobs), 4),
              round(median(sum(j["field"]["trace_ms"]) / 1000 for j in jobs), 4),
              round(median(durations), 4), "range", round(min(durations), 4), round(max(durations), 4))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="run both methods on the active GPU")
    parser.add_argument("--forge", type=Path, default=Path("build/forge"))
    parser.add_argument("--scene", type=Path, default=Path("meridian.forge"))
    parser.add_argument("--output", type=Path, default=Path("probes.json"))
    args = parser.parse_args()
    args.forge, args.scene, args.output = [p.resolve() for p in (args.forge, args.scene, args.output)]
    verify(measure(args) if args.run else json.loads(args.output.read_text(encoding="utf-8")))


if __name__ == "__main__":
    main()
