#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""CPU-only tests for the Forge inspector. No scene assets, build or driver needed."""

import io
import json
import struct
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.dont_write_bytecode = True
from tools.inspect_scene import SceneError, inspect_scene  # noqa: E402

MAGIC = struct.pack("<I", 0x46534C41)
EMPTY = bytes(8)


def world(key=-1, fixed=EMPTY):
    material = struct.pack("<16f", *([0] * 8), key, -1, -1, -1, 0, 0, 0, 0)
    return MAGIC + struct.pack("<7I", 0, 0, 0, 0, 0, 0, 1) + material + fixed


def triangle(x=2, index=2, word=127 << 13):
    vertices = b"".join(struct.pack("<8f", x, y, z, 1, 0, 0, 0, 0) for y, z in ((1, 0), (0, 1), (0, 0)))
    return struct.pack("<2I", 3, 1) + vertices + struct.pack("<4I", 0, 1, index, word)


def pose(x=0, moving=EMPTY, lights=0):
    stage = bytearray(2304)
    struct.pack_into("<16f", stage, 0, x, -2, 1, 40, 1, 0, 0, 3, 0, 0, 1, .01, 0, 1, 0, 0)
    struct.pack_into("<f", stage, 136, lights)
    return bytes(stage) + moving


class Pipe(io.BytesIO):
    def read(self, n):
        if not 0 < n <= 65536:
            raise AssertionError(f"Unbounded read of {n} bytes")
        return super().read(min(n, 173))

    def seek(self, *args):
        raise AssertionError("stdin cannot seek")


class Inspector(unittest.TestCase):
    def invalid(self, data, **args):
        with self.assertRaises(SceneError) as error:
            inspect_scene(Pipe(data), **args)
        return error.exception.report

    def test_motion(self):
        data = world(fixed=triangle(-4)) + b"".join(pose(i, triangle(i + 1)) for i in range(6))
        report = inspect_scene(Pipe(data), 3, 2)
        self.assertEqual((report["bytes"], report["poses"], report["frames"]), (len(data), 6, 2))
        self.assertEqual(report["bounds"], dict(min=[-4, 0, 0], max=[6, 1, 1]))
        self.assertEqual(report["moving_peak"], dict(vertices=3, triangles=1))
        self.assertEqual(report["fixed"]["triangles"], 1)
        self.assertEqual(report["first_camera"]["origin"][0], 0)
        self.assertEqual(report["last_camera"]["origin"][0], 5)
        self.assertEqual(report["last_center_camera"]["origin"][0], 3)

    def test_incomplete(self):
        data = world() + pose() * 3 + pose(moving=triangle())
        for size in (1, 12, 32, 113, 121, 1600):
            report = self.invalid(data[:-size], shutter=3)
            self.assertEqual(report["offset"], len(data) - size)
            self.assertEqual((report["pose"], report["frame"], report["phase"]), (3, 1, 0))
        self.assertEqual(self.invalid(data, shutter=3)["phase"], 1)
        self.assertEqual(self.invalid(world())["pose"], 0)
        self.assertEqual(self.invalid(world() + pose(), frames=2)["pose"], 1)
        self.assertEqual(self.invalid(world() + pose() * 2, frames=1)["pose"], 1)
        self.assertEqual(self.invalid(world() + pose() + b"x")["pose"], 1)

    def test_limits(self):
        self.assertIn("Truncated", self.invalid(b"")["error"])
        self.assertIn("signature", self.invalid(bytes(4))["error"])
        for data in (MAGIC + struct.pack("<I", 1025), MAGIC + bytes(20) + struct.pack("<I", 17),
                     MAGIC + bytes(24) + struct.pack("<I", 8193), world()[:-8] + struct.pack("<I", 20_000_001),
                     world() + pose()[:-8] + struct.pack("<II", 3, 16_000_001)):
            report = self.invalid(data)
            self.assertIn("outside", report["error"])
            self.assertEqual(report["offset"], len(data) - 4)
        # A legal maximum count with no payload must not allocate 640 MB or seek past EOF.
        data = world()[:-8] + struct.pack("<II", 20_000_000, 0)
        self.assertEqual(self.invalid(data)["offset"], len(data))

    def test_records(self):
        for data in (world(0), world(.5), world(-2), world(float("inf")), world(fixed=triangle(index=3)),
                     world() + pose(moving=triangle(word=1)), world() + pose(moving=triangle(float("nan"))),
                     world() + pose(lights=33), world() + pose(lights=.5), world() + pose(float("-inf"))):
            self.assertNotIn("Missing first pose", self.invalid(data)["error"])
        for offset in (12, 16, 28, 44, 64, 2300):
            stage = bytearray(pose())
            value = 0 if offset < 44 else -1 if offset == 44 else float("nan")
            struct.pack_into("<f", stage, offset, value)
            self.assertEqual(self.invalid(world() + stage)["pose"], 0)
        parallel = bytearray(pose())
        struct.pack_into("<3f", parallel, 32, 1, 0, 0)
        self.assertIn("orthonormal", self.invalid(world() + parallel)["error"])

    def test_camera_precision(self):
        stage = bytearray(pose())
        # Equality to .01f fails the strict dot-product limit.
        struct.pack_into("<f", stage, 32, .01)
        self.assertIn("orthonormal", self.invalid(world() + stage)["error"])
        struct.pack_into("<f", stage, 32, .009999999)
        self.assertTrue(inspect_scene(Pipe(world() + stage))["ok"])
        # Squared lengths round to 1.01f, less than .01f away from 1.
        struct.pack_into("<3f", stage, 16, 1, 0, .1)
        struct.pack_into("<3f", stage, 32, -.1, 0, 1)
        self.assertTrue(inspect_scene(Pipe(world() + stage))["ok"])

    def test_textures(self):
        data = MAGIC + struct.pack("<I", 1) + bytes(65536) + world(0)[8:] + pose(lights=32)
        report = inspect_scene(Pipe(data))
        self.assertEqual(report["texture_bytes"], 65536)
        self.assertIsNone(report["bounds"])
        self.assertEqual(self.invalid(data[:64])["offset"], 64)

    def test_cli(self):
        cmd = [sys.executable, "-B", str(ROOT / "tools" / "inspect_scene.py"), "-", "--json", "--shutter", "3"]
        for n, status in ((3, 0), (2, 1)):
            p = subprocess.run(cmd, input=world() + pose() * n, capture_output=True, timeout=10)
            self.assertEqual((p.returncode, p.stderr), (status, b""))
            report = json.loads(p.stdout)
            self.assertEqual(report["ok"], status == 0)
            self.assertEqual(report["pose"] if status else report["poses"], n)


if __name__ == "__main__":
    unittest.main()
