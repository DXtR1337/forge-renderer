#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check one Forge scene on the CPU. Reads a file or '-' (stdin) through EOF.

The stream does not store fps, shutter or frame count. Supply --shutter to group
poses and --frames to detect loss of whole frames. All indices are zero-based.
Bounds cover all vertex positions, including unused vertices and shutter phases.
"""

import argparse
import json
import struct
import sys
from contextlib import nullcontext

BLOCK = 65536
SHUTTERS = tuple(range(1, 16, 2))
_F32 = struct.Struct("<f")


def _f32(x):
    return _F32.unpack(_F32.pack(x))[0]


def _dot32(a, b):
    # Match the renderer's binary32 products and sums at the strict .01f limit.
    xy = _f32(a[0] * b[0]) + _f32(a[1] * b[1])
    return _f32(_f32(xy) + _f32(a[2] * b[2]))


class SceneError(ValueError):
    def __init__(self, message, offset, pose, shutter):
        super().__init__(message)
        self.report = dict(ok=False, error=message, offset=offset)
        if pose is not None:
            self.report.update(pose=pose, frame=pose // shutter, phase=pose % shutter)


def inspect_scene(source, shutter=1, frames=None):
    """Return a JSON-compatible summary or raise SceneError at the first bad record."""
    if shutter not in SHUTTERS or (frames is not None and frames < 1):
        raise ValueError("Expected an odd shutter from 1 to 15 and a positive frame count")
    offset, pose = 0, None

    def check(condition, message, at=None):
        if not condition:
            raise SceneError(message, offset if at is None else at, pose, shutter)

    def read(size, label, eof=False):
        nonlocal offset
        data = source.read(size)
        if eof and not data:
            return None
        if len(data) < size:
            data = bytearray(data)
            while len(data) < size:
                part = source.read(size - len(data))
                check(part, "Truncated " + label, offset + len(data))
                data.extend(part)
        offset += size
        return data

    def count(label, maximum, minimum=0):
        n, = struct.unpack("<I", read(4, label))
        check(minimum <= n <= maximum, f"{label} {n} outside {minimum}..{maximum}", offset - 4)
        return n

    def records(fmt, n, label):
        # Never allocate a mesh, texture bank or pose list based on an input count.
        layout = struct.Struct(fmt)
        while n:
            size = min(n, BLOCK // layout.size)
            at = offset
            for record in layout.iter_unpack(read(size * layout.size, label)):
                yield at, record
                at += layout.size
            n -= size

    check(read(4, "signature") == struct.pack("<I", 0x46534C41), "Bad Forge signature", 0)
    layers, texture_bytes = [], 0
    for bank in range(6):
        stride = 4 * (128 << bank) ** 2
        n = count(f"Texture bank {bank} layers", min(1024, ((1 << 30) - texture_bytes) // stride))
        layers.append(n)
        texture_bytes += n * stride
        for start in range(0, n * stride, BLOCK):
            read(min(BLOCK, n * stride - start), "texture data")

    materials = count("Materials", 8192, 1)
    for at, row in records("<16f", materials, "materials"):
        check(all(abs(x) <= 1e7 for x in row), "Invalid material", at)
        for channel, key in enumerate(row[8:12]):
            if key != -1:
                field = at + 32 + 4 * channel
                check(key.is_integer() and 0 <= key < 6 * 4096, "Invalid map key", field)
                bank, layer = divmod(int(key), 4096)
                check(layer < layers[bank], "Missing texture layer", field)

    low, high = [float("inf")] * 3, [float("-inf")] * 3

    def mesh():
        nv = count("Vertices", 20_000_000)
        nf = count("Triangles", 16_000_000)
        check(not nf or nv >= 3, "Faces require at least three vertices", offset - 8)
        for at, vertex in records("<8f", nv, "vertices"):
            check(all(abs(x) <= 1e7 for x in vertex), "Invalid vertex", at)
            for k in range(3):
                if vertex[k] < low[k]:
                    low[k] = vertex[k]
                if vertex[k] > high[k]:
                    high[k] = vertex[k]
        for at, (a, b, c, word) in records("<4I", nf, "triangles"):
            check(max(a, b, c) < nv, "Missing vertex", at)
            check((word & 8191) < materials, "Missing material", at + 12)
        return {"vertices": nv, "triangles": nf}

    fixed = mesh()
    peak = {"vertices": 0, "triangles": 0}
    pose = 0
    while True:
        at = offset
        block = read(2304, "stage", eof=True)
        if block is None:
            break
        check(frames is None or pose < frames * shutter, "Extra pose after expected frames", at)
        rows = list(struct.iter_unpack("<4f", block))
        for i, row in enumerate(rows):
            check(all(abs(x) <= 1e7 for x in row), "Invalid stage row", at + 16 * i)
        lights = rows[8][2]
        check(lights.is_integer() and 0 <= lights <= 32, "Invalid light count", at + 136)
        check(rows[0][3] > 0 and rows[1][3] > 0 and rows[2][3] >= 0 and rows[4][3] >= 0,
              "Invalid camera or mist", at)
        for i in range(1, 4):
            for j in range(1, i + 1):
                dot = _dot32(rows[i], rows[j])
                expected = 1.0 if i == j else 0.0
                check(abs(_f32(dot - expected)) < _f32(.01),
                      "Camera axes must be orthonormal", at + 16 * i)
        camera = dict(pose=pose, time_s=rows[8][0], origin=rows[0][:3], focal_mm=rows[0][3],
                      right=rows[1][:3], up=rows[2][:3], forward=rows[3][:3],
                      focus=rows[1][3], aperture=rows[2][3], lights=int(lights))
        if pose == 0:
            first = camera
        if pose % shutter == 0:
            center = camera
        moving = mesh()
        for key in peak:
            peak[key] = max(peak[key], moving[key])
        pose += 1
    check(pose > 0, "Missing first pose")
    check(pose % shutter == 0, "Incomplete shutter group")
    check(frames is None or pose == frames * shutter, f"Expected {frames} frames, found {pose // shutter}")
    return dict(ok=True, bytes=offset, frames=pose // shutter, poses=pose, shutter=shutter,
                materials=materials, texture_layers=layers, texture_bytes=texture_bytes,
                fixed=fixed, moving_peak=peak, bounds=dict(min=low, max=high) if low[0] <= high[0] else None,
                first_camera=first, last_camera=camera, last_center_camera=center)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", help="path to a Forge stream or - for stdin")
    parser.add_argument("--shutter", type=int, choices=SHUTTERS, default=1, help="poses per frame (default 1)")
    parser.add_argument("--frames", type=int, help="require exactly this many complete frames")
    parser.add_argument("--json", action="store_true", help="write one JSON object to stdout, even on bad data")
    args = parser.parse_args()
    if args.frames is not None and args.frames < 1:
        parser.error("--frames must be positive")
    try:
        with (nullcontext(sys.stdin.buffer) if args.scene == "-" else open(args.scene, "rb")) as source:
            result = inspect_scene(source, args.shutter, args.frames)
    except SceneError as exc:
        result = exc.report
    except OSError as exc:
        result = dict(ok=False, error=exc.strerror or "Cannot read scene")
    if args.json:
        print(json.dumps(result, allow_nan=False))
    elif not result["ok"]:
        where = f" at byte {result['offset']}" if "offset" in result else ""
        if "pose" in result:
            where += " (pose {pose}, frame {frame}, phase {phase})".format(**result)
        print(f"Forge scene{where}: {result['error']}", file=sys.stderr)
    else:
        print("{frames} frames, {poses} poses, shutter {shutter}, {bytes} bytes".format(**result))
        print("{materials} materials, texture layers {texture_layers}, {texture_bytes} bytes".format(**result))
        print("Fixed {fixed}, moving peak {moving_peak}, bounds {bounds}".format(**result))
        for name in ("first_camera", "last_center_camera", "last_camera"):
            if name != "last_center_camera" or args.shutter > 1:
                print(name, result[name])
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
