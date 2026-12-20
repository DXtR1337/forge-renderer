#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Embedded scene tests with synthetic and native geometry. No GPU."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import lightprint as lp
import stage
from inspect_scene import inspect_scene

try:
    import numpy as np
except ImportError:
    np = None

EXE = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else None


def source(times):
    header = struct.pack("<8I", 0x46534c41, *([0]*6), 1)
    material = struct.pack("<16f", *([.25]*8 + [-1.]*4 + [0.]*4))

    def mesh(x):
        vertices = b"".join(struct.pack("<8f", x+i, -0., 0., 0., 0., 1., 0., .125) for i in range(128))
        faces = struct.pack("<4I", 0, 1, 2, 0) * 128
        return struct.pack("<II", 128, 128)+vertices+faces

    def phase(t):
        camera = struct.pack("<16f", 0, -4, 1, 36, 1, 0, 0, 4, 0, 0, 1, 0, 0, 1, 0, 0)
        return camera + bytes(64) + struct.pack("<f", t) + bytes(2172) + mesh(t)

    return header + material + mesh(.75) + b"".join(phase(t) for t in times)


@unittest.skipIf(np is None, "Install NumPy for scene tests")
class Scene(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="tmp-stage-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.negative = self.root / "source.fneg"
        self.scene = self.root / "source.forge"
        self.png = self.root / "stage.png"
        self.times = [1., .875, 1.125, .75, 1.25]
        self.scene.write_bytes(source(self.times))
        header = struct.pack("<8s8I4f2I", b"FGENEG1\n", 9, 3, 10, 5, 1, 1, 1, 2, .5, 1., 1., 0., 3, 4)
        self.negative.write_bytes(header + b"".join(struct.pack("<If", 2, t)+bytes(9*3*48)
                                                  for t in self.times) + b"FGENEND\n")

    def pack(self, master=False):
        with contextlib.redirect_stdout(io.StringIO()):
            lp.make(lp.Negative(self.negative), self.png, master, scene=self.scene)

    def invoke(self, *args, good=True):
        p = subprocess.run([EXE, "export", "--input", self.png, "--out", "-", *args],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
        self.assertEqual(p.returncode == 0, good, p.stderr)
        if not good:
            self.assertFalse(p.stdout)
        return p.stdout

    def rewrite(self, records):
        with self.png.open("wb") as fd:
            fd.write(lp.PNG)
            for tag, data in records:
                lp.put(fd, tag, data)
            lp.put(fd, b"IEND", b"")

    @unittest.skipUnless(EXE, "native CLI")
    def test_cache_uses_the_verified_scene(self):
        for master in (False, True):
            self.png = self.root / f"{master}.png"
            self.pack(master)
        def plan():
            shots = [{"scene":f"{key}.png","frames":3} for key in (False,self.png.stem)]
            task = subprocess.run([EXE, "plan", "-"], cwd=self.root, timeout=15,
                                  capture_output=True, input=json.dumps({"shots":shots}).encode())
            self.assertEqual(task.returncode, 0, task.stderr)
            return json.loads(task.stdout)["new"]
        self.assertEqual(plan(), 3)
        # Keep timing identical, change the central camera position.
        data = bytearray(self.scene.read_bytes())
        struct.pack_into("<f", data, 32+64+8+128*48, .625)
        self.scene.write_bytes(data)
        self.png = self.root / "moved.png"
        self.pack(True)
        self.assertEqual(plan(), 6)

    def test_compact(self):
        with contextlib.redirect_stdout(io.StringIO()):
            lp.make(lp.Negative(self.negative), self.png, False, scene=self.scene, small=True)
        self.assertTrue(lp.recover(self.png)["compact"])
        if EXE:
            self.assertEqual(self.invoke(), self.scene.read_bytes())
            with self.png.open("rb") as src:
                records = list(lp.chunks(src))
            self.rewrite([(b"fgPV" if k == b"fgPQ" else k, v) for k,v in records])
            self.invoke(good=False)

    def test_roundtrip(self):
        for master in (False, True):
            self.png = self.root / f"{master}.png"
            self.pack(master)
            output = self.root / f"{master}.forge"
            report = lp.recover(self.png, scene=output)
            self.assertEqual(report["master_verified"], master)
            self.assertEqual(output.read_bytes(), self.scene.read_bytes())
            self.assertEqual(report["scene"], hashlib.sha256(self.scene.read_bytes()).hexdigest())
            if EXE:
                self.assertEqual(self.invoke(), self.scene.read_bytes())
                for bad in (["--shutter", "3"], ["--frames", "2"], ["--orbit", "inf"], ["--distance", "0"]):
                    self.invoke(*bad, good=False)
                changed = self.invoke("--orbit", "90", "--distance", ".5")
                meta = inspect_scene(io.BytesIO(changed), 5, 1)
                self.assertTrue(np.allclose(meta["first_camera"]["origin"], [2, 0, 1], atol=1e-5))
                self.assertEqual(meta["first_camera"]["focus"], 2.)
                for t in self.times:
                    self.assertIn(struct.pack("<f", t), changed)

    @unittest.skipUnless(EXE, "native CLI")
    def test_motion_glb(self):
        self.pack()
        path = self.root / "moving.glb"
        cmd = [EXE, "export", "--input", self.png, "--out", path]
        subprocess.run(cmd, check=True, timeout=15)
        buf = path.read_bytes()
        self.assertEqual(struct.unpack_from("<4sII", buf), (b"glTF", 2, len(buf)))
        size, tag = struct.unpack_from("<I4s", buf, 12)
        self.assertEqual(tag, b"JSON")
        self.assertEqual(size % 4, 0)
        doc = json.loads(buf[20:20+size])
        blen, tag = struct.unpack_from("<I4s", buf, 20+size)
        self.assertEqual(tag, b"BIN\0")
        binary = buf[28+size:]
        self.assertEqual(len(binary), blen)
        self.assertEqual(blen, doc["buffers"][0]["byteLength"])

        def rows(idx):
            a = doc["accessors"][idx]
            v = doc["bufferViews"][a["bufferView"]]
            start = v["byteOffset"]+a.get("byteOffset", 0)
            n = {"SCALAR":1, "VEC3":3}[a["type"]]
            return np.ndarray((a["count"], n), dtype="<f4", buffer=binary, offset=start,
                              strides=(v.get("byteStride",n*4),4))

        nodes = {a["name"]: a for a in doc["nodes"]}
        self.assertEqual(nodes["Camera"]["translation"], [0,1,4])
        self.assertEqual(nodes["Camera"]["rotation"], [0,0,0,1])
        anim = doc["animations"][0]
        ch = next(c for c in anim["channels"] if c["target"]["path"]=="weights")
        sampler = anim["samplers"][ch["sampler"]]
        self.assertEqual(rows(sampler["input"]).flatten().tolist(), [0,.125,.25,.375,.5])
        weights = rows(sampler["output"]).reshape(5,4)
        prim = doc["meshes"][nodes["Action"]["mesh"]]["primitives"][0]
        base = rows(prim["attributes"]["POSITION"])[0]
        delta = np.stack([rows(t["POSITION"])[0] for t in prim["targets"]])
        self.assertTrue(np.allclose((base+weights@delta)[:,0], sorted(self.times)))
        self.assertTrue(np.allclose(weights[2], 0))
        duplicate = subprocess.run(cmd, capture_output=True, timeout=15)
        self.assertEqual(duplicate.returncode, 1)
        self.assertEqual(buf, path.read_bytes())
        rejected = self.root / "too-long.glb"
        bad = subprocess.run([EXE, "export", "--frames", "122", "--out", rejected], capture_output=True)
        self.assertEqual(bad.returncode, 1)
        self.assertFalse(rejected.exists())

    def test_scene_integrity(self):
        data = self.scene.read_bytes()
        encoded = stage.encode(data, self.times)
        self.assertLess(len(encoded), len(data))
        self.assertEqual(stage.decode(encoded, self.times), data)
        with self.assertRaisesRegex(ValueError, "differ"):
            stage.encode(data, self.times[::-1])
        for bad in [encoded[:-1], encoded+b"!", encoded[:4]+b"\xff"*4+encoded[8:],
                    encoded[:8]+bytes(4)+encoded[12:], encoded[:48]+bytes(16)+encoded[64:]]:
            with self.assertRaises(ValueError):
                stage.decode(bad, self.times)

    def test_metadata_and_order(self):
        self.pack()
        with self.png.open("rb") as f:
            records = list(lp.chunks(f))
        pos = [k for k, _ in records].index(b"fgHD")
        insert = [(b"tEXt", b"purpose\0camera")]
        self.rewrite(records[:pos]+insert+records[pos:])
        self.assertTrue(lp.recover(self.png)["scene"])
        if EXE:
            self.assertEqual(self.invoke(), self.scene.read_bytes())
        scene = records[-1][1]
        bad = scene[:8]+bytes(4)+scene[12:]
        # Recompute the PNG checksum but damage only the stored SHA-256.
        wrong_hash = scene[:16]+bytes([scene[16]^1])+scene[17:]
        for case in (records[:pos]+[(b"a2Cd", b"")]+records[pos:],
                     records[:pos]+[(b"abcd", b"")]+records[pos:],
                     records[:-1]+[(b"fgSC", wrong_hash)],
                     records[:pos]+insert+[(b"IDAT", zlib.compress(b""))]+records[pos:],
                     records[:-1], records+records[-1:], records[:-1]+[(b"fgSC", bad)],
                     records[:pos]+records[-1:]+records[pos:]):
            self.rewrite(case)
            with self.assertRaises(ValueError):
                lp.recover(self.png)
            if EXE:
                self.invoke(good=False)

    def test_maximum_grid(self):
        times = [1., .98, 1.02, .96, 1.04, .94, 1.06, .92, 1.08]
        times = list(map(float, np.asarray(times,dtype="<f4")))
        data = source(times)
        packed = stage.encode(data,times)
        self.assertEqual(stage.HEADER.unpack_from(packed)[3],stage.MAX_SPANS)
        self.assertEqual(stage.decode(packed,times),data)


if __name__ == "__main__":
    unittest.main()
