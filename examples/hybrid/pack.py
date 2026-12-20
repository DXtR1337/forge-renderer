#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build a self-contained Meridian WebGL example from the measured scene and Forge light cache."""
import argparse
import base64
import gzip
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess as sp
import sys
import time

os.environ["OPENBLAS_NUM_THREADS"] = "1"
import numpy as np
from bake import ROOT, parse

HERE = Path(__file__).resolve().parent
SAMPLES = 128
PERIOD = 8


def motion(exe, vertices, faces):
    """Fit the eight-second loop in 3D. Reserve every other pose for validation."""
    raw = sp.check_output([exe, "export", "--scene", "meridian", "--fps", str(SAMPLES // PERIOD),
                           "--start", "0", "--frames", str(SAMPLES), "--shutter", "1", "--out", "-"])
    pos = 32 + 64 * struct.unpack_from("<I", raw, 28)[0]
    nv, nf = struct.unpack_from("<II", raw, pos)
    pos += 8 + 32*nv + 16*nf
    points = np.empty((SAMPLES, len(vertices), 6), dtype=np.float32)
    expected_faces = faces.tobytes()
    for i in range(SAMPLES):
        pos += 2304
        a, b = struct.unpack_from("<II", raw, pos)
        pos += 8
        if a != len(vertices) or b != len(faces):
            raise ValueError("Topology changed")
        points[i] = np.frombuffer(raw, "<f4", count=a*8, offset=pos).reshape(a, 8)[:, :6]
        pos += 32*a
        if raw[pos:pos + 16*b] != expected_faces:
            raise ValueError("Triangle order changed")
        pos += 16*b
    if len(raw) != pos:
        raise ValueError("Unexpected trailing data")
    del raw
    positions = points.reshape(SAMPLES, -1)
    training = positions[::2]
    base = training.mean(axis=0, dtype=np.float64).astype("<f4")
    phase = (2 * np.pi / SAMPLES) * np.arange(SAMPLES)
    # A sine/cosine coefficient moves each position and normal component, independent of the camera.
    prediction = np.tile(base, (SAMPLES, 1))
    records = []
    for k in range(1, SAMPLES // 4):
        for wave in (np.cos(phase*k), np.sin(phase*k)):
            coeff = (wave[::2] @ training) * (2 / len(training))
            scale = np.float32(max(np.max(np.abs(coeff)), 1e-8) / 32767)
            q = np.rint(coeff / scale).astype("<i2")
            q[np.abs(coeff) < 1e-6] = 0
            prediction += wave.astype("<f4")[:, None] * (q * scale)
            records.extend([struct.pack("<f", scale), q.tobytes()])
        error = np.abs(prediction[1::2] - positions[1::2]).reshape(-1, 6)
        xyz = float(error[:, :3].max())
        nrm = float(error[:, 3:].max())
        if xyz < .00015 and nrm < .0005:
            break
    if not (xyz < .0005 and nrm < .002):
        raise ValueError(f"Check animation continuity, component error {xyz:.6f}, normal {nrm:.6f}")
    print("Harmonics", k, "held-out max position and normal errors", xyz, nrm, flush=True)
    return struct.pack("<4I", 0x464d4f31, len(vertices), k, PERIOD) + base.tobytes() + b"".join(records)


def asset(data):
    return base64.b64encode(gzip.compress(data, compresslevel=6, mtime=0)).decode("ascii")


def pack(args):
    started = time.perf_counter()
    if args.output.exists() or args.output.suffix.lower() != ".html":
        raise ValueError("Choose a new .html file")
    raw, mats, fixed, poses = parse(args.source)
    data = (args.cache / "light.bin").read_bytes()
    info = json.loads((args.cache / "bake.json").read_text(encoding="utf-8"))
    if (hashlib.sha256(raw).hexdigest() != info["scene_sha256"] or
            hashlib.sha256(data).hexdigest() != info["cache_sha256"]):
        raise ValueError("The scene or its baked lighting changed")
    v, f = poses[0][1]
    end = 32 + mats.nbytes + 16 + sum(x.nbytes for x in fixed) + 2304 + v.nbytes + f.nbytes
    clip = motion(args.forge.resolve(strict=True), v, f)
    bundle = args.bundle.read_text(encoding="utf-8")
    license_text = args.three_license.read_text(encoding="utf-8")
    if "three.js authors" not in license_text or "Permission is hereby granted" not in license_text:
        raise ValueError("Supply the Three.js MIT notice")
    license_text = (ROOT / "LICENSE").read_text(encoding="utf-8") + "\n\n" + license_text
    page = (HERE / "viewer.html").read_text(encoding="utf-8")
    from html import escape
    for target, content in {"SCENE": asset(raw[:end]), "CACHE": asset(data), "MOTION": asset(clip),
                            "NOTICE": escape(license_text), "APP": bundle.replace("</script", "<\\/script")}.items():
        marker = "__FORGE_" + target + "__"
        if page.count(marker) != 1:
            raise ValueError("Wrong HTML template")
        page = page.replace(marker, content)
    with args.output.open("x", encoding="utf-8", newline="\n") as out:
        out.write(page)
    print("Pack seconds", round(time.perf_counter() - started, 3), "file bytes", args.output.stat().st_size)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("cache", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--bundle", type=Path, default=ROOT / "benchmarks/three/build/viewer.js")
    parser.add_argument("--three-license", type=Path, default=ROOT / "benchmarks/three/node_modules/three/LICENSE")
    pack(parser.parse_args())
