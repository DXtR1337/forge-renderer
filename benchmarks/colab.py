#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compile and test in a fresh Linux notebook. No background service or system driver changes."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import re
import subprocess as sp
import sys
import urllib.request
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
DEB = ("https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/"
       "libnvidia-gl-580_580.82.07-0ubuntu1_amd64.deb")
DEB_SHA = "57357a4fe940462aa14866a282d5085976f313637fd240baca8b99956b9cd627"
FIXTURE = "https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/meridian.forge"
FIXTURE_SHA = "5f5ab4b6726a1abc232214612d742eb6b619f84313ad39ff936eed056e9725c8"


def fetch(url, dest, expected):
    digest = sha256()
    with urllib.request.urlopen(url, timeout=90) as stream, dest.open("xb") as out:
        while buf := stream.read(1024 * 1024):
            digest.update(buf)
            out.write(buf)
    if digest.hexdigest() != expected:
        raise RuntimeError(f"Unexpected digest for {dest.name}")


def invoke(*command, capture=False, **kwargs):
    proc = sp.run(list(map(str, command)), check=True, stdout=sp.PIPE if capture else None,
                  stderr=sp.STDOUT, text=True, **kwargs)
    return proc.stdout


def setup(directory, allow_stage):
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise RuntimeError("This runner expects a Linux x86-64 compute instance")
    gpu = invoke("nvidia-smi", "--query-gpu=name,driver_version", "--format=csv,noheader",
                 capture=True).strip().splitlines()
    if len(gpu) != 1:
        raise RuntimeError("Choose one visible GPU for a paired comparison")
    print(gpu[0], flush=True)
    name, version = [s.strip() for s in gpu[0].rsplit(",", 1)]
    env = dict(os.environ, OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="2", PYTHONDONTWRITEBYTECODE="1")
    if "libEGL_nvidia.so.0" not in invoke("ldconfig", "-p", capture=True) and not env.get(
            "__EGL_VENDOR_LIBRARY_FILENAMES"):
        if not allow_stage or version != "580.82.07":
            raise RuntimeError(f"Need matching NVIDIA EGL user libraries for driver {version}. "
                               "Only 580.82.07 supports optional --stage-egl here.")
        deb = directory / "gl.deb"
        fetch(DEB, deb, DEB_SHA)
        target = directory / "vendor"
        invoke("dpkg-deb", "-x", deb, target)
        libs = target / "usr/lib/x86_64-linux-gnu"
        json_file = target / "usr/share/glvnd/egl_vendor.d/10_nvidia.json"
        if not json_file.is_file() or not (libs / "libEGL_nvidia.so.0").is_file():
            raise RuntimeError("Missing EGL provider in the staged package")
        env["__EGL_VENDOR_LIBRARY_FILENAMES"] = str(json_file)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, (str(libs), env.get("LD_LIBRARY_PATH"))))
    return env, name


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="opt in to build, test and time on a remote GPU")
    parser.add_argument("--stage-egl", action="store_true", help="stage pinned NVIDIA EGL files only if missing")
    parser.add_argument("--oidn-lib", type=Path, help="trusted OIDN 2 library for orbit and horizon")
    parser.add_argument("--work", type=Path, default=ROOT / "tmp-colab", help="path to a new directory")
    parser.add_argument("--build-only", action="store_true", help="stop after the GL preflight and tests")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--fixture", type=Path, help="existing six-pose Meridian benchmark input")
    source.add_argument("--fetch-fixture", action="store_true", help="use the published, hash-checked scene")
    parser.add_argument("--rounds", type=int, default=4, choices=range(2, 13, 2))
    parser.add_argument("--frames", type=int, default=4, choices=range(2, 7))
    parser.add_argument("--sweeps", nargs="+", default=["motion", "submit", "shader"])
    args = parser.parse_args()
    base = args.work.resolve()
    build = base / "build"
    reports = base / "results"
    exe, rays = build / "forge", build / "forge_rays"
    python = [sys.executable, "-B", "-u"]
    task = [*python, ROOT / "benchmarks/tune.py", "--rounds", args.rounds, "--frames", args.frames,
            "--sweeps", *args.sweeps]
    if args.oidn_lib:
        task.extend(["--oidn-lib", args.oidn_lib.absolute()])
    invoke(*task)
    if args.run and not args.build_only and any(k in ("orbit", "horizon") for k in args.sweeps):
        if not args.oidn_lib or not args.oidn_lib.is_file():
            raise ValueError("Supply --oidn-lib with a trusted CUDA-capable OIDN 2 library")
    if not args.run:
        print("Plan only. Use --run inside the GPU runtime to start.")
        return

    base.mkdir(parents=True, exist_ok=False)
    env, name = setup(base, args.stage_egl)
    invoke("cmake", "-S", ROOT, "-B", build, "-DCMAKE_BUILD_TYPE=Release", "-DFORGE_GPU_TESTS=ON", env=env)
    invoke("cmake", "--build", build, "--parallel", "2", env=env)
    line = invoke(exe, "info", capture=True, env=env)
    print(line.strip(), flush=True)
    if name.lower().removeprefix("nvidia ") not in line.lower() or re.search(
            "llvmpipe|swiftshader|software|softpipe", line, re.I):
        raise RuntimeError("Hardware GL renderer did not match nvidia-smi")
    invoke("ctest", "--test-dir", build, "--output-on-failure", env=env)
    if args.build_only:
        return
    fixture = args.fixture.resolve() if args.fixture else base / "meridian.forge"
    if any(s not in ("motion", "paired", "orbit", "horizon") for s in args.sweeps):
        if args.fetch_fixture:
            fetch(FIXTURE, fixture, FIXTURE_SHA)
        elif not args.fixture:
            invoke(exe, "export", "--scene", "meridian", "--start", 95, "--frames", 6,
                   "--shutter", 1, "--out", base / "original.forge", env=env)
            invoke(*python, ROOT / "benchmarks/native/scene_io.py", base / "original.forge", fixture, env=env)
        print("Scene SHA-256", sha256(fixture.read_bytes()).hexdigest(), flush=True)
    invoke(*task, "--run", "--forge", exe, "--rays", rays, "--fixture", fixture, "--output", reports, env=env)
    files = sorted(reports.glob("*.json"))
    invoke(*python, ROOT / "benchmarks/tune.py", "--verify", *files, env=env)
    html = base / "Forge-Lab.html"
    invoke(*python, ROOT / "benchmarks/lab.py", "--input", reports, "--output", html, env=env)
    with ZipFile(base / "forge-results.zip", "x", ZIP_DEFLATED) as archive:
        archive.write(html, html.name)
        for path in files:
            meta = json.loads(path.read_text(encoding="utf-8"))
            if path.stem != meta["sweep"] or path.stem not in args.sweeps:
                raise RuntimeError("Unexpected report")
            archive.write(path, path.name)
    print("Verified", len(files), "reports in", base / "forge-results.zip")


if __name__ == "__main__":
    main()
