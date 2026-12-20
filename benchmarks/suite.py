#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the Meridian comparison in separate processes, one GPU job at a time."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys

ROOT = Path(__file__).resolve().parent
RASTER = "webgl-1"
ENGINES = ["forge", "webgl-aa", "cycles", RASTER, "eevee", "webgl-pt"]
MAIN = ["r1", "r2", "r3"]
SWEEP = {32: "m32", 64: "m64", 128: "m128", 256: "hq"}


def schedule():
    yield "warm", 12, 1, ENGINES
    for i, tag in enumerate(MAIN):
        k = 2 * i
        yield tag, 12, 6, ENGINES[k:] + ENGINES[:k]
    active = [name for name in ENGINES if name != RASTER]
    for k, (spp, tag) in enumerate(SWEEP.items(), 1):
        yield tag, spp, 6, active[k:] + active[:k]


def repeats():
    active = [name for name in ENGINES if name != RASTER]
    for suffix in ["b", "c"]:
        plan = list(SWEEP.items())
        if suffix == "b":
            plan.reverse()
        for spp, tag in plan:
            k = (list(SWEEP).index(spp) + (3 if suffix == "b" else 0)) % len(active)
            order = active[k:] + active[:k]
            yield tag + suffix, spp, 6, order


def sha(p):
    return sha256(p.read_bytes()).hexdigest()


def fingerprints(args):
    shaders = args.forge.parent / "shaders"
    paths = sorted(shaders.glob("*.glsl"))
    if not paths or not (args.build / "render.js").is_file():
        raise ValueError("Check shaders beside the Forge binary and build the Three.js example")
    files = [args.forge, args.chrome, args.blender, args.scene, *paths,
             *sorted(args.build.glob("*.js")), ROOT / "three" / "render.js",
             ROOT / "three" / "package-lock.json", ROOT / "three" / "scene.js",
             ROOT.parent / "examples" / "hybrid" / "lighting.js"]
    return {("build/" if p.parent == args.build else "") + p.name: sha(p) for p in files}


def run(args):
    args.output.mkdir(exist_ok=False, parents=True)
    if shutil.disk_usage(args.output).free < 1_500_000_000:
        raise RuntimeError("Allow 1.5 GB per block for RGB frames, the profile and logs")
    spec = dict(files=fingerprints(args), order=list(repeats() if args.extra else schedule()),
                python=sys.version.split()[0])
    env = dict(os.environ, FORGE_CUDA_NAME=args.cuda_name, PYTHONDONTWRITEBYTECODE="1")
    (args.output / "settings.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
    for tag, spp, frames, engines in spec["order"]:
        for engine in engines:
            if engine.startswith("webgl"):
                cmd = [ROOT / "three" / "run.py", tag, engine, "--chrome", args.chrome,
                       "--require-gpu", args.cuda_name, "--build", args.build]
                if args.angle:
                    cmd += ["--angle", args.angle]
            else:
                cmd = [ROOT / "native" / "run.py", tag, engine, "--forge", args.forge,
                       "--blender", args.blender, "--device", args.vulkan_id]
            cmd += ["--spp", spp, "--frames", frames, "--scene", args.scene, "--output", args.output]
            sp.run([sys.executable, "-B", *map(str, cmd)], check=True, env=env)
    if fingerprints(args) != spec["files"]:
        raise RuntimeError("One of the renderers, input files or shaders changed during the test")
    print("Completed", args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="Execute the plan on the local GPU")
    parser.add_argument("--extra", action="store_true", help="Run two more rotations from 32 to 256 samples")
    parser.add_argument("--forge", type=Path)
    parser.add_argument("--blender", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--scene", type=Path, default=ROOT / "native" / "meridian.forge")
    parser.add_argument("--build", type=Path, default=ROOT / "three" / "build")
    parser.add_argument("--output", type=Path, default=None)
    parser.add_argument("--cuda-name", default="GTX 1080", help="Unique GPU substring for CUDA and WebGL")
    parser.add_argument("--vulkan-id", default="10de/1b80/0", help="Blender Vulkan device identifier")
    parser.add_argument("--angle", choices=["d3d11", "gl", "metal", "vulkan"])
    args = parser.parse_args()
    if not args.run:
        for tag, spp, frames, engines in (repeats() if args.extra else schedule()):
            print(f"{tag:5} {spp:3} samples, {frames} frames", " ".join(engines))
        return
    for key in ["forge", "blender", "chrome", "scene", "build"]:
        val = getattr(args, key)
        if val is None or not val.exists():
            parser.error("Provide an existing --" + key)
        setattr(args, key, val.resolve())
    args.output = (args.output or ROOT / ("tmp-extra" if args.extra else "tmp-suite")).resolve()
    run(args)


if __name__ == "__main__":
    main()
