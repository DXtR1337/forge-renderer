#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recreate the exact benchmark sources from a full checkout; optionally build on x86-64 Linux."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess as sp

HERE = Path(__file__).resolve().parent
BASE = "8f308c7a7d7adb6e61ea8fd4214d930f59d02556"
DEPS = {
    "core": "", "os": ",core", "access": ",core,os",
    "heap": ",core,os,access", "global": ",core", "alloc": ",core,global",
    "std": ",core,os,access,heap,global,alloc",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--compile", action="store_true", help="build the two C++ variants")
    parser.add_argument("--rattle", type=Path, help="compiler for the two optional Rattle variants")
    parser.add_argument("--src", type=Path, help="path to Rattle's directory containing library/")
    args = parser.parse_args()
    if bool(args.rattle) != bool(args.src):
        parser.error("--rattle and --src go together")
    output = args.directory.resolve()
    output.mkdir(parents=True)
    for name in ("bvh.cpp", "bvh.hpp", "stream.cpp", "scene.hpp"):
        data = sp.check_output(["git", "show", f"{BASE}:src/{name}"], cwd=HERE)
        (output / name).write_bytes(data)
    for name in ("native.cpp", "port.rt"):
        (output / name).write_bytes((HERE / name).read_text(encoding="utf-8").encode())
    changes = json.loads((HERE / "changes.json").read_bytes())
    for name, origin in [("simmask.rt", "port.rt"), ("occ.cpp", "bvh.cpp")]:
        rows = (output / origin).read_text(encoding="utf-8").splitlines(True)
        for start, end, text in reversed(changes[name]["edits"]):
            rows[start:end] = [text]
        source = "".join(rows).encode()
        if hashlib.sha256(source).hexdigest() != changes[name]["sha256"]:
            raise ValueError(f"{name} reconstruction failed")
        (output / name).write_bytes(source)
    if args.compile:
        for name, path in [("native", "bvh.cpp"), ("occ", "occ.cpp")]:
            sp.run(["g++", "-std=c++17", "-O3", "-march=x86-64-v3", "-ffp-contract=off",
                    "-fno-fast-math", "native.cpp", path, "stream.cpp", "-o", name], cwd=output, check=True)
    if args.rattle:
        library = args.src.resolve() / "library"
        libs = [f"{k}={library/k/'src/lib.rt'}{deps}" for k, deps in DEPS.items()]
        for name in ("port", "simmask"):
            sp.run([args.rattle.resolve(), "build", "--unproved", "--crate-name", name, "--output", name,
                    "-O3", "--whole-program", "--threads", "1", "--library-crates", ",".join(DEPS),
                    *libs, f"{name}={name}.rt,core,std"], cwd=output, check=True)
    print("Prepared", output)


if __name__ == "__main__":
    main()
