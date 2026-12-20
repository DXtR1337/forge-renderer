#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Paired, same-device Forge experiments. Default action just prints the plan."""
import argparse
import copy
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess as sp
import sys
import tempfile
import time

from candidates import ROOT, SHADERS, TRIALS, generate


# Individual changes and named combinations.
FLAGS = {
    "base": [],
    "separate": ["--split-attributes"],
    "ring": ["--upload", "ring"],
    "phase": ["--flush", "phase"],
    "auto": ["--batch", "auto"],
    "batched": ["--batch", "auto", "--flush", "phase"],
    "buffered": ["--batch", "auto", "--flush", "phase", "--upload", "ring"],
    "refit": ["--refit"],
    "refit-phase": ["--refit", "--flush", "phase"],
    "refit-auto": ["--refit", "--flush", "phase", "--batch", "auto"],
    "refit-ring": ["--refit", "--flush", "phase", "--upload", "ring"],
    "refit-group": ["--refit", "--flush", "phase", "--upload", "ring", "--batch", "auto"],
    "full": [],
    "refit-full": ["--refit"],
    "hub": ["--static-hub"],
    "refit-hub": ["--refit", "--static-hub"],
    "all": ["--refit", "--static-hub", "--batch", "auto", "--flush", "phase", "--upload", "ring"],
    "batch4": ["--batch", "4"],
    "batch16": ["--batch", "16"],
    "latin": ["--batch", "4", "--sequence"],
}
MOTION = ["base", "ring", "phase", "auto", "batched", "buffered", "refit", "hub", "refit-hub", "all"]
SUBMIT = ["base", "ring", "phase", "auto", "batched", "buffered", "batch4", "batch16"]
SHUTTER = ["base", "phase", "refit-phase", "refit-auto", "refit-ring", "refit-group", "full", "refit-full"]
CUTS = {"orbit": (250, 120, "meridian", "none"), "horizon": (480, 360, "eclipse", "horizon")}
PROCEDURAL = {"motion", "paired", "geometry-motion"}
# The geometry branch has a different native interface. Share only its report reader.
LAYOUT_REPORTS = {
    "geometry": (512, 288, 12, 1, 288, "base", ["base", "separate"]),
    "geometry64": (512, 288, 64, 1, 288, "base", ["base", "separate"]),
    "geometry-motion": (320, 180, 25, 5, 48, "base", ["base", "separate"]),
}
SWEEPS = {
    # width, height, samples, phases, strip height, baseline, alternatives
    **LAYOUT_REPORTS,
    "paired": (320, 180, 25, 5, 48, "base", SHUTTER),
    "orbit": (512, 288, 60, 5, 72, "base", SHUTTER),
    "horizon": (512, 288, 60, 5, 72, "base", SHUTTER),
    "motion": (320, 180, 25, 5, 48, "base", MOTION),
    "submit": (512, 288, 12, 1, 64, "base", SUBMIT),
    "shader": (512, 288, 12, 1, 288, "base", ["base", "branch", "early", "static", "split", "old-mask"]),
    "seed": (384, 216, 16, 1, 216, "batch4", ["batch4", "rotation"]),
    "sequence": (384, 216, 16, 1, 216, "latin", ["latin", "rotation"]),
    "heavy": (512, 288, 64, 1, 288, "base", ["base", "branch", "old-mask", "ring", "auto"]),
    "high": (512, 288, 256, 1, 288, "base", ["base", "branch", "old-mask"]),
}
TIMES = ("frame_ms", "cpu_pose_ms", "cpu_build_ms", "upload_ms", "fence_wait_ms", "gpu_trace_ms",
         "gpu_post_ms", "readback_ms", "write_ms")
COUNTS = ("batch", "rows", "dispatches", "flushes", "refits", "pose_triangles", "pose_nodes",
          "pose_bytes", "buffer_bytes", "waits")
SOFTWARE = re.compile("software|swiftshader|llvmpipe|softpipe|basic render", re.I)


def require(ok, label):
    if not ok:
        raise ValueError(f"Check failed for {label}")


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def sources():
    files = [Path(__file__), ROOT / "benchmarks/candidates.py", ROOT / "tests/rays.glsl",
             ROOT / "tests/rays.cpp", ROOT / "CMakeLists.txt"]
    for folder in (ROOT / "src", SHADERS):
        files.extend(p for p in sorted(folder.iterdir()) if p.is_file() and p.suffix in (".hpp", ".cpp", ".glsl"))
    return {p.relative_to(ROOT).as_posix(): digest(p) for p in files}


def schedule(sweep, rounds, frames):
    modes = SWEEPS[sweep][-1]
    for name in modes:
        yield 0, name, 1
    # Pair rotations with their reverse so drift is not always in one direction.
    for index in range(rounds):
        offset = ((index // 2) * max(1, (len(modes) - 1) // 2)) % len(modes)
        order = modes[offset:] + modes[:offset]
        for name in (order[::-1] if index % 2 else order):
            yield index + 1, name, frames


def shader(name):
    return name if name in TRIALS else "base"


def flags(sweep, name):
    return FLAGS[SWEEPS[sweep][-2] if name in TRIALS else name]


def tests(sweep):
    return sorted({shader(n) for n in SWEEPS[sweep][-1]})


def first_frame(sweep):
    return CUTS[sweep][0] if sweep in CUTS else 95


def study_input(exe, sweep, frames, dest):
    """Use the original per-phase camera editor. No FFmpeg process or video output."""
    sys.path.insert(0, str(ROOT / "examples"))
    from reel import fill
    start, cut, scene, _ = CUTS[sweep]
    index = start if scene == "meridian" else start - cut
    offset = cut / 60 if scene == "meridian" else 0
    source = dest.with_name("source.forge")
    sp.run([exe, "export", "--scene", scene, "--start", str(index), "--fps", "60", "--shutter", "5",
            "--frames", str(frames), "--out", source], capture_output=True, check=True, timeout=120)
    with source.open("rb") as src, dest.open("xb") as out:
        fill(src, out, sweep, offset, frames, 5)


def settings(sweep, name, frames):
    w, h, samples, phases, strip, _, _ = SWEEPS[sweep]
    if name in ("full", "refit-full"):
        strip = h
    opts = flags(sweep, name)
    size = int(opts[opts.index("--batch")+1]) if "--batch" in opts and "auto" not in opts else 1
    if "auto" in opts:
        size = min(8, max(1, 2097152 // (w*strip)))
    size = min(size, samples // phases)
    launches = phases * math.ceil(h/strip) * math.ceil(samples/phases/size)
    flushes = phases if "phase" in opts else (launches if strip < h else 0) + (phases if phases > 1 else 0)
    config = dict(width=w, height=h, spp=samples, shutter=phases, requested=frames, start=first_frame(sweep),
                  path="packed", tile=0, filter="guided" if sweep in PROCEDURAL else "cuda" if sweep in CUTS else "off",
                  upload="ring" if "ring" in opts else "driver", flush="phase" if "phase" in opts else "default",
                  refit="--refit" in opts, static_hub="--static-hub" in opts)
    expected = dict(batch=size, rows=strip, dispatches=launches, flushes=flushes,
                    refits=phases-1 if config["refit"] else 0)
    return config, expected


def dispatch_rows(rows):
    # The CLI accepts workgroup multiples. The renderer reports the clamped height.
    return (rows + 7) // 8 * 8


def checked_report(info, config, device):
    require(info["format"] == 1 and info["complete"] is True and info["written"] == config["requested"],
            "completed frame list")
    require(all(info[k] == v for k, v in config.items()), "runtime settings")
    rows = info["frames"]
    require(len(rows) == config["requested"] and all(
        r["renderer"] == device[0] and r["driver"] == device[1] for r in rows), "stable device")
    return [{k: row[k] for k in ("frame", *TIMES, *COUNTS)} for row in rows]


def compare(path, prior, bpp, size):
    b = path.read_bytes()
    require(len(b) == size * bpp, "raw byte count")
    if prior is None:
        return b, sha256(b).hexdigest(), 0
    if prior == b:
        return b, sha256(b).hexdigest(), 0
    a = memoryview(prior)
    v = memoryview(b)
    errors = sum(a[i:i+bpp] != v[i:i+bpp] for i in range(0, len(b), bpp))
    return b, sha256(b).hexdigest(), errors


def measure(args, sweep, label, n, trial, folder, references, device):
    config, counts = settings(sweep, label, n)
    w, h = config["width"], config["height"]
    with tempfile.TemporaryDirectory(prefix="tmp-shot-", dir=folder) as temp:
        dest = Path(temp)
        scene = ["--scene", "meridian"] if sweep in PROCEDURAL else ["--input", args.fixture]
        if sweep in CUTS:
            scene += ["--fps", "60", "--effect", CUTS[sweep][3], "--oidn-lib", args.oidn_lib]
        command = [args.forge, "render", "--shaders", folder / shader(label) / "shaders", *scene,
                   "--start", config["start"], "--frames", n, "--width", w, "--height", h, "--spp", config["spp"],
                   "--shutter", config["shutter"], "--rows", dispatch_rows(counts["rows"]), "--path", "packed",
                   "--filter", config["filter"], "--out", "out.rgba", "--sums", "out.f32", "--audit",
                   "--stats-json", "info.json", *flags(sweep, label)]
        begin = time.perf_counter()
        proc = sp.run(list(map(str, command)), cwd=dest, capture_output=True, timeout=900)
        wall = round(1000 * (time.perf_counter() - begin), 6)
        if proc.returncode:
            raise RuntimeError(proc.stderr.decode(errors="replace")[-2000:])
        info = json.loads((dest / "info.json").read_text(encoding="utf-8"))
        rows = checked_report(info, config, device)
        for row in rows:
            frame = row["frame"]
            stem = "out" if n == 1 else f"out-{frame:06d}"
            for suffix, stride in (("rgba", 4), ("f32", 16)):
                key = (frame, suffix)
                prior = references.get(key)
                require(prior is not None or label == SWEEPS[sweep][-2], "baseline precedes alternatives")
                raw, sha, count = compare(dest / (stem + "." + suffix), prior, stride, w*h)
                if prior is None:
                    references[key] = raw
                row[suffix] = sha
                row[suffix+"_diff"] = count
        return dict(round=trial, name=label, flags=flags(sweep, label), process_ms=wall, frames=rows)


def hashes(directory, keys):
    return {key: {p.name: digest(p) for p in sorted((directory / key / "shaders").glob("*.glsl"))}
            for key in keys}


def run(args, sweep, output):
    require(not output.exists(), f"fresh destination {output}")
    require(shutil.disk_usage(output.parent).free > (64 << 20) + args.frames * 512 * 288 * 20,
            "workspace space")
    info = sp.run([args.forge, "info"], capture_output=True, check=True, timeout=60)
    match = re.search(r"^Forge \| (.+?) \| OpenGL ([^\r\n]+)", info.stderr.decode(errors="replace"), re.M)
    require(match and not SOFTWARE.search(match[1]), "hardware OpenGL")
    device = list(match.groups())
    if args.device:
        require(args.device.lower() in device[0].lower(), "requested adapter")
    keys = tests(sweep)
    args = copy.copy(args)
    with tempfile.TemporaryDirectory(prefix="tmp-forge-tune-", dir=output.parent) as temp:
        folder = Path(temp).resolve()
        generate(folder, keys)
        if sweep in CUTS:
            args.fixture = folder / "cameras.forge"
            study_input(args.forge, sweep, args.frames, args.fixture)

        def fingerprint():
            return dict(exe=digest(args.forge), rays=digest(args.rays), source=sources(),
                        fixture=digest(args.fixture) if sweep not in PROCEDURAL else None,
                        camera=digest(ROOT / "examples/reel.py") if sweep in CUTS else None,
                        oidn=digest(args.oidn_lib) if sweep in CUTS else None,
                        shaders=hashes(folder, keys))

        before = fingerprint()
        data = dict(format=1, sweep=sweep, device=device, rounds=args.rounds, frames=args.frames,
                    files=before, rays={}, jobs=[])
        for key in keys:
            proc = sp.run([args.rays, folder / key], capture_output=True, timeout=240)
            passed = proc.returncode == 0
            # This control deliberately retains a redundant visit for a far, parallel box.
            if not passed and (key != "old-mask" or b"Incorrect hit or shadow" not in proc.stderr):
                raise ValueError(proc.stderr.decode(errors="replace")[-2000:])
            data["rays"][key] = passed
            print(f"{sweep} {key} ray checks {passed}", flush=True)
        references = {}
        for trial, name, n in schedule(sweep, args.rounds, args.frames):
            job = measure(args, sweep, name, n, trial, folder, references, device)
            data["jobs"].append(job)
            frames = job["frames"]
            print(f"{sweep} {trial:2} {name:10} {job['process_ms']:9.2f} ms  "
                  f"{sum(x['f32_diff'] for x in frames)} HDR pixels differ", flush=True)
        require(fingerprint() == before, "unchanged inputs")
        verify(data)
        with output.open("x", encoding="utf-8") as f:
            json.dump(data, f, allow_nan=False, separators=(",", ":"))
            f.write("\n")


def valid_sha(s):
    return isinstance(s, str) and bool(re.fullmatch(r"[a-f0-9]{64}", s))


def verify(data):
    sweep = data["sweep"]
    rounds, frames = data["rounds"], data["frames"]
    require(data["format"] == 1 and sweep in SWEEPS, "experiment version")
    require(2 <= rounds <= 12 and rounds % 2 == 0 and 2 <= frames <= 6, "sample plan")
    require(len(data["device"]) == 2 and not SOFTWARE.search(data["device"][0]), "adapter")
    files = data["files"]
    require(valid_sha(files["exe"]) and valid_sha(files["rays"]), "binary IDs")
    require(all(valid_sha(x) for x in files["source"].values()), "source IDs")
    require(files["fixture"] is None if sweep in PROCEDURAL else valid_sha(files["fixture"]), "scene ID")
    if sweep in CUTS:
        require(valid_sha(files["camera"]) and valid_sha(files["oidn"]), "camera and filter IDs")
    keys = tests(sweep)
    require(set(data["rays"]) == set(files["shaders"]) == set(keys), "trial set")
    for key in keys:
        require(data["rays"][key] is True or (key == "old-mask" and data["rays"][key] is False), "ray checks")
        modules = files["shaders"][key]
        require(set(modules) == set(files["shaders"]["base"]) and "trace.glsl" in modules
                and all(valid_sha(x) for x in modules.values()), "shader IDs")
        if key == "base":
            require(all(files["source"]["shaders/" + k] == v for k, v in modules.items()), "original shaders")
        else:
            require(modules != files["shaders"]["base"], "trial changed shader")
    planned = list(schedule(sweep, rounds, frames))
    require(len(data["jobs"]) == len(planned), "full schedule")
    references, unique, totals = {}, {}, {}
    for job, (trial, label, n) in zip(data["jobs"], planned):
        require((job["round"], job["name"], len(job["frames"])) == (trial, label, n), "job order")
        require(job["flags"] == flags(sweep, label), "arguments")
        require(math.isfinite(job["process_ms"]) and job["process_ms"] > 0, "wall time")
        cfg, counts = settings(sweep, label, n)
        for pos, row in enumerate(job["frames"]):
            frame = first_frame(sweep) + pos
            require(row["frame"] == frame and all(row[k] == v for k, v in counts.items()), "frame counters")
            require(all(math.isfinite(row[t]) and row[t] >= 0 for t in TIMES), "timings")
            require(row["cpu_pose_ms"] >= row["cpu_build_ms"] and row["upload_ms"] >= row["fence_wait_ms"],
                    "nested timings")
            require(row["frame_ms"] > 0 and row["gpu_trace_ms"] > 0, "active device timers")
            require(all(isinstance(row[k], int) and row[k] >= 0 for k in COUNTS), "nonnegative counters")
            expected = 80 * row["pose_triangles"] + 32 * row["pose_nodes"] + 2304 * cfg["shutter"]
            require(row["pose_bytes"] == expected and row["buffer_bytes"] > 0, "pose sizes")
            require(row["waits"] <= (cfg["shutter"] if cfg["upload"] == "ring" else 0), "slot wait count")
            for suffix in ("rgba", "f32"):
                key = frame, suffix
                value, count = row[suffix], row[suffix+"_diff"]
                require(valid_sha(value), "buffer digest")
                if key not in references:
                    require(label == SWEEPS[sweep][-2], "first observation")
                    references[key] = value
                require(isinstance(count, int) and 0 <= count <= cfg["width"] * cfg["height"], "pixel count")
                require((value == references[key]) == (count == 0), "digest and pixel agreement")
                unique.setdefault((label, key), set()).add(value)
        if trial:
            bucket = totals.setdefault(label, dict(process=[], rows=[]))
            bucket["process"].append(job["process_ms"])
            bucket["rows"].extend(job["frames"][1:])
    require(len(references) == frames * 2, "reference coverage")
    print(sweep, *data["device"], "medians after frame 1 in ms")
    print("path           frame    trace    build   upload    wait    process    RGBA   HDR  stable  rays")
    for label, bucket in totals.items():
        rows = bucket["rows"]
        stable = all(len(x) == 1 for (name, _), x in unique.items() if name == label)
        diffs = [sum(r[k+"_diff"] for r in rows) for k in ("rgba", "f32")]
        times = [median(r[k] for r in rows) for k in
                 ("frame_ms", "gpu_trace_ms", "cpu_build_ms", "upload_ms", "fence_wait_ms")]
        print(f"{label:12}", " ".join(f"{x:8.3f}" for x in times), f"{median(bucket['process']):9.2f}",
              *diffs, stable, data["rays"][shader(label)])
    return totals


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--run", action="store_true", help="actually launch hardware tests")
    action.add_argument("--verify", nargs="+", type=Path, help="check saved JSON without opening GL")
    parser.add_argument("--sweeps", choices=[s for s in SWEEPS if s not in LAYOUT_REPORTS], nargs="+", default=["motion", "submit", "shader"])
    parser.add_argument("--forge", type=Path, default=Path("build/forge"))
    parser.add_argument("--rays", type=Path, default=Path("build/forge_rays"))
    parser.add_argument("--fixture", type=Path, default=Path("benchmarks/native/meridian.forge"))
    parser.add_argument("--oidn-lib", type=Path, help="trusted OIDN 2 library for orbit and horizon")
    parser.add_argument("--device", help="require a substring of GL_RENDERER")
    parser.add_argument("--output", type=Path, default=ROOT / "benchmarks/tmp-tuning")
    parser.add_argument("--rounds", type=int, choices=range(2, 13, 2), default=4)
    parser.add_argument("--frames", type=int, choices=range(2, 7), default=4)
    args = parser.parse_args()
    if args.verify:
        for path in args.verify:
            verify(json.loads(path.read_text(encoding="utf-8")))
        return
    require(len(set(args.sweeps)) == len(args.sweeps), "unique sweep names")
    if args.run:
        args.forge, args.rays, args.fixture = (x.resolve() for x in (args.forge, args.rays, args.fixture))
        require(args.forge.is_file() and args.rays.is_file(), "build with FORGE_GPU_TESTS=ON")
        if any(s in CUTS for s in args.sweeps):
            require(args.oidn_lib and args.oidn_lib.is_file(), "supply an OIDN library for CUDA")
            args.oidn_lib = args.oidn_lib.absolute()
        if any(s not in PROCEDURAL and s not in CUTS for s in args.sweeps):
            require(args.fixture.is_file(), "provide the six-pose Meridian input")
        args.output.mkdir(exist_ok=True, parents=True)
        require(all(not (args.output / (s + ".json")).exists() for s in args.sweeps), "new reports")
    for name in args.sweeps:
        plan = list(schedule(name, args.rounds, args.frames))
        print(name, len(plan), "processes,", sum(n for _, _, n in plan), "frames", *SWEEPS[name][-1])
        if args.run:
            run(args, name, args.output.resolve() / (name + ".json"))


if __name__ == "__main__":
    main()
