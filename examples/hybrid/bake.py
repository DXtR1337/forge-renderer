#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Use Forge to precompute directional bounce lighting and a local radiance map for Meridian."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess as sp
import sys
import time

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "benchmarks" / "native"))
from scene_io import parse

LOW = (-5.35, -2.95, .09)
HIGH = (5.35, 6.85, 4.65)
CENTRE = (0., 0., 1.604)
FACES = np.vstack((np.eye(3), -np.eye(3)))


def basis(forward):
    ref = [0., 0., 1.] if abs(forward[2]) < .9 else [0., 1., 0.]
    right = np.cross(forward, ref)
    return right, np.cross(right, forward), forward


def views(origin, normal_stage, black):
    for direction in FACES:
        right, up, forward = basis(direction)
        stage = normal_stage.copy()
        stage[:4] = [[*origin, 18], [*right, 1], [*up, 0], [*forward, 0]]
        if black:
            # Remove direct environment misses. Geometry still receives the four lights.
            stage[4:7] = 0
        yield stage.astype("<f4").tobytes() + struct.pack("<II", 0, 0)


def cubature(size):
    # Midpoint solid-angle quadrature on six 90 degree faces, PFM bottom row first.
    uv = (np.arange(size) + .5) * (2 / size) - 1
    x, y = np.meshgrid(uv, uv)
    rays = np.array([f + r*x[..., None] + u*y[..., None] for r, u, f in map(basis, FACES)])
    radius = np.linalg.norm(rays, axis=-1)
    weights = radius ** -3
    return (rays / radius[..., None]).reshape(-1, 3), (weights / weights.sum()).ravel()


def sh(direction):
    # Real spherical harmonics through l=2, orthonormal under average solid angle.
    x, y, z = direction.T
    return np.column_stack((np.ones_like(x), x*math.sqrt(3), y*math.sqrt(3), z*math.sqrt(3),
                            x*y*math.sqrt(15), y*z*math.sqrt(15), x*z*math.sqrt(15),
                            (x*x-y*y)*math.sqrt(15/4), (3*z*z-1)*math.sqrt(5/4)))


def projection(size):
    rays, weight = cubature(size)
    # The clamped cosine kernel divided by pi has gains 1, 2/3 and 1/4.
    gain = np.array([1., 2/3, 2/3, 2/3, .25, .25, .25, .25, .25])
    return ((sh(rays) * gain) * weight[:, None]).T


def equirect(cube):
    """Bilinear cubemap sampling. Row zero of the result points to negative Y in Three.js."""
    w = cube.shape[1]
    lon = (np.arange(4*w) + .5) * (math.pi / (2*w)) - math.pi
    lat = (np.arange(2*w) + .5) * (math.pi / (2*w)) - math.pi/2
    phi, theta = np.meshgrid(lon, lat)
    d = np.stack((np.cos(theta)*np.cos(phi), np.sin(theta), np.cos(theta)*np.sin(phi)), axis=2)
    which = np.argmax(abs(d), axis=2)
    which += 3 * (np.take_along_axis(d, which[..., None], axis=2)[..., 0] < 0)
    rgb = np.zeros_like(d, dtype=np.float32)
    for k, (r, u, f) in enumerate(map(basis, FACES)):
        mask = which == k
        rays = d[mask]
        xy = (rays @ np.stack((r, u)).T) / (rays @ f)[:, None]
        uv = np.clip((xy + 1) * (w / 2) - .5, 0, w - 1)
        ix, iy = uv.astype(int).T
        a, b = np.minimum(ix + 1, w - 1), np.minimum(iy + 1, w - 1)
        dx, dy = (uv - uv.astype(int)).T[..., None]
        x0 = cube[k, iy, ix] * (1-dx) + cube[k, iy, a] * dx
        x1 = cube[k, b, ix] * (1-dx) + cube[k, b, a] * dx
        rgb[mask] = x0 * (1-dy) + x1 * dy
    return rgb


def encode_hdr(rgb):
    if not np.isfinite(rgb).all() or rgb.min() < 0:
        raise ValueError("Invalid probe radiance")
    _, exponent = np.frexp(np.max(rgb, axis=-1))
    exponent = np.clip(exponent, -127, 126)
    out = np.empty((*rgb.shape[:2], 4), dtype=np.uint8)
    out[:, :, :3] = np.rint(np.ldexp(rgb, -exponent[..., None]) * 255).astype(np.uint8)
    out[:, :, 3] = exponent + 128
    return out


def read_pfm(file, w, h=None):
    h = w if h is None else h
    with file.open("rb") as f:
        if f.read(3) != b"PF\n" or f.readline().strip() != f"{w} {h}".encode() or f.readline() != b"-1.0\n":
            raise ValueError("Expected little-endian RGB PFM")
        img = np.fromfile(f, dtype="<f4").reshape(h, w, 3)
    if not np.isfinite(img).all():
        raise ValueError("Nonfinite radiance")
    return img


def capture(exe, header, stage, positions, root, size, samples, black):
    root.mkdir()
    with (root / "cameras.forge").open("xb") as out:
        out.write(header)
        for pos in positions:
            out.writelines(views(pos, stage, black))
    cmd = [exe, "render", "--input", "cameras.forge", "--discard", "--pfm", "cube.pfm", "--audit",
           "--filter", "off", "--path", "packed", "--width", size, "--height", size,
           "--spp", samples, "--frames", len(positions) * 6, "--stats", "passes.csv"]
    with (root / "render.log").open("xb") as log:
        sp.run(list(map(str, cmd)), cwd=root, stdout=log, stderr=sp.STDOUT, check=True)
    for i in range(len(positions)):
        yield np.stack([read_pfm(root / f"cube-{i*6+k:06d}.pfm", size) for k in range(6)])


ATLAS_COLS = 27


def atlas_record(positions, stage):
    """Pack six orientations and up to 81 probe origins after four lights in the unused stage rows."""
    n = len(positions)
    if n < 1 or n > 81 or (n * 6) % ATLAS_COLS or stage[8, 2] != 4:
        raise ValueError("Expected 1 to 9 complete rows of nine probes and four studio lights")
    cameras = np.array([np.frombuffer(v[:64], "<f4").reshape(4, 4)
                        for v in views(positions[0], stage, True)])
    dest = np.array(stage, dtype="<f4", copy=True)
    dest[:4] = cameras[0]
    dest[4:7] = 0
    dest[32:56] = cameras.reshape(-1, 4)
    dest[56:] = 0
    for i, pos in enumerate(positions):
        offset = 56 + 4*(i//4)
        dest[offset:offset+3, i % 4] = pos
    return dest.tobytes() + struct.pack("<II", 0, 0)


def unpack_atlas(image, size):
    h, w, channels = image.shape
    if w != ATLAS_COLS * size or h % size or channels != 3 or (h // size) % 2:
        raise ValueError("Expected complete cubemaps in 27 columns")
    # PFM is bottom-up. Reverse tile rows only, preserving each tile's pixel order.
    tiles = image.reshape(h // size, size, ATLAS_COLS, size, 3)[::-1]
    return tiles.transpose(0, 2, 1, 3, 4).reshape(-1, 6, size, size, 3)


def capture_atlas(exe, header, stage, positions, root, size, samples):
    count = 81 if len(positions) == 405 else 18
    batches, extra = divmod(len(positions), count)
    if not batches or extra or size not in (8, 24):
        raise ValueError("Unsupported probe grid")
    root.mkdir()
    with (root / "cameras.forge").open("xb") as out:
        out.write(header)
        for k in range(batches):
            out.write(atlas_record(positions[k*count:(k+1)*count], stage))
    shaders = root / "shaders"
    shaders.mkdir()
    for module in (ROOT / "shaders").glob("*.glsl"):
        prefix = b"#define FORGE_PROBE_ATLAS 1\n" if module.name == "trace.glsl" else b""
        if prefix and b"#ifdef FORGE_PROBE_ATLAS" not in module.read_bytes():
            raise ValueError("This shader version does not support probe atlases")
        (shaders / module.name).write_bytes(prefix + module.read_bytes())
    w, h = ATLAS_COLS * size, (count * 6 // ATLAS_COLS) * size
    cmd = [exe, "render", "--shaders", "shaders", "--input", "cameras.forge", "--discard",
           "--pfm", "cube.pfm", "--audit", "--filter", "off", "--path", "packed", "--width", w,
           "--height", h, "--spp", samples, "--frames", batches, "--stats", "passes.csv"]
    with (root / "render.log").open("xb") as log:
        sp.run(list(map(str, cmd)), cwd=root, stdout=log, stderr=sp.STDOUT, check=True)
    for k in range(batches):
        name = "cube.pfm" if batches == 1 else f"cube-{k:06d}.pfm"
        yield from unpack_atlas(read_pfm(root / name, w, h), size)


def bake(exe, source, output, small=False, atlas=False):
    started = time.perf_counter()
    output.mkdir(parents=True, exist_ok=False)
    raw, materials, fixed, poses = parse(source)
    if len(poses) != 6 or len(materials) != 14 or len(fixed[1]) != 81216:
        raise ValueError("Use the six-pose Meridian benchmark fixture")
    stage = poses[0][0]
    if stage[8, 2] != 4 or any(not np.array_equal(a[16:], stage[16:]) for a, _ in poses):
        raise ValueError("The four studio lights must stay fixed")
    header = raw[:32 + materials.nbytes + 8 + fixed[0].nbytes + fixed[1].nbytes]
    shape = (3, 3, 2) if small else (9, 9, 5)
    size, samples = (8, 2) if small else (24, 16)
    env_size, env_samples = (64, 3) if small else (256, 64)
    xs, ys, zs = [np.linspace(a, b, n) for a, b, n in zip(LOW, HIGH, shape)]
    positions = [(x, y, z) for z in zs for y in ys for x in xs]
    print(f"Tracing {len(positions)} probes, {size} pixels per side, {samples} samples", flush=True)
    transform = projection(size)
    field = np.zeros((9, len(positions), 4), dtype="<f2")
    args = (exe, header, stage, positions, output / "field", size, samples)
    cubes = capture_atlas(*args) if atlas else capture(*args, True)
    for i, cube in enumerate(cubes):
        field[:, i, :3] = transform @ cube.reshape(-1, 3)
    if not np.isfinite(field).all() or np.max(field) <= 0:
        raise ValueError("Invalid SH field")
    field_time = time.perf_counter() - started
    print(f"Field {field_time:.3f} s, tracing reflection probe", flush=True)
    env = next(capture(exe, header, stage, [CENTRE], output / "gloss", env_size, env_samples, False))
    eq = encode_hdr(equirect(env))
    # A compact little-endian transport. See unpackCache() in the browser example.
    metadata = struct.pack("<8I6f", 0x46474931, *shape, eq.shape[1], eq.shape[0], size, samples, *LOW, *HIGH)
    payload = metadata + field.tobytes() + eq.tobytes()
    (output / "light.bin").write_bytes(payload)
    elapsed = time.perf_counter() - started
    info = dict(scene_sha256=hashlib.sha256(raw).hexdigest(), cache_sha256=hashlib.sha256(payload).hexdigest(),
                bytes=len(payload), grid=shape, coefficients=9, diffuse_face=size, diffuse_spp=samples,
                atlas=atlas, diffuse_images=(5 if not small else 1) if atlas else len(positions)*6,
                reflection_face=env_size, reflection_spp=env_samples, field_s=field_time,
                reflection_and_pack_s=elapsed-field_time, total_s=elapsed)
    (output / "bake.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    print(f"Cache ready in {elapsed:.3f} s, {len(payload)} bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path, help="New directory for maps, timings and intermediate PFMs")
    parser.add_argument("--small", action="store_true", help="Short pipeline check")
    parser.add_argument("--atlas", action="store_true", help="Trace adjacent views in a shared dispatch")
    args = parser.parse_args()
    bake(args.forge.resolve(strict=True), args.source, args.output, args.small, args.atlas)


if __name__ == "__main__":
    main()
