#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Portable print tests. No OpenGL, browser or external assets required."""
import base64
import contextlib
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import lightprint as lp

try:
    import numpy as np
except ImportError:
    np = None


def example(w=11, h=67, n=5):
    counts = [2+i % 3 for i in range(n)]
    data = struct.pack("<8s8I4f2I", b"FGENEG1\n", w, h, sum(counts), n, 8, 24, 1, 2, .5, 1., 1., 0., 3, 4)
    gen = np.random.default_rng(42)
    previous = np.zeros((h, w, 3), "<f4")
    for i, count in enumerate(counts):
        data += struct.pack("<If", count, ((i+1)//2)*(-.025 if i % 2 else .025))
        band = gen.random((4, h, w, 3)).astype("<f4")
        band[1, 0, 0] = [-0., np.nextafter(np.float32(0.), np.float32(1.)), 128.]
        band[0] += band[1:].sum(axis=0) + previous
        previous = band[0]
        data += band.tobytes()
    return data+b"FGENEND\n"


def rewrite(path, records):
    with path.open("wb") as fd:
        fd.write(lp.PNG)
        for tag, data in records:
            lp.put(fd, tag, data)
        lp.put(fd, b"IEND", b"")


class Structure(unittest.TestCase):
    def test_limit(self):
        for bad in (zlib.compress(bytes(4096)), zlib.compress(b"1")[:-2], zlib.compress(b"1")+b"!"):
            with self.assertRaises((ValueError, zlib.error)):
                lp.expand(bad, 1, exact=False)
        with self.assertRaisesRegex(ValueError, "size or order"):
            list(lp.chunks(io.BytesIO(lp.PNG+struct.pack(">I4s", lp.MAX_CHUNK+1, b"IHDR"))))


@unittest.skipIf(np is None, "Install NumPy for pixel checks")
class Portable(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="tmp-lightprint-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.src, self.out = self.root/"capture.fneg", self.root/"new.fneg"
        self.png, self.edit = self.root/"print.png", self.root/"out.json"
        self.src.write_bytes(example())
        self.plate = lp.Negative(self.src)

    def pack(self, master=True, grade=None):
        with contextlib.redirect_stdout(io.StringIO()):
            lp.make(self.plate, self.png, master, grade)

    def grade(self):
        a = np.ones((5, 4, 3))
        b = a.copy()
        b[4, 0] = [3., 1., 0.]
        mask = np.arange(11*67, dtype="u1")
        return dict(format="forge-grade/1", source=self.plate.identity, gain=a.tolist(), paint=b.tolist(),
                    mask=base64.b64encode(mask).decode())

    def records(self):
        with self.png.open("rb") as f:
            return list(lp.chunks(f))

    def test_compact(self):
        for n in (5,7,9):
            self.src.write_bytes(example(n=n))
            plate = lp.Negative(self.src)
            dst = self.root / ("compact%d.png" % n)
            with contextlib.redirect_stdout(io.StringIO()):
                lp.make(plate, dst, False, small=True)
            result = lp.recover(dst)
            self.assertTrue(result["compact"])
            self.assertFalse(result["master_verified"])
            with self.assertRaises(ValueError):
                lp.recover(dst, self.out)
            with dst.open("rb") as src:
                chunks = list(lp.chunks(src))
            raw = plate.preview()
            for group, (kind, body) in enumerate(chunks[-4:]):
                self.assertEqual((kind,body[0]),(b"fgPQ",group))
                actual = lp.unpack_compact(body[1:],11,67,n)
                ref = raw[:,:,:,group]
                keys, sides = lp.compact_indices(n)
                np.testing.assert_array_equal(actual[:,:,keys],ref[:,:,keys])
                self.assertLessEqual(np.abs(actual.astype(int)-ref).max(),5)
                for i,j in zip(sides[::2],sides[1::2]):
                    self.assertLessEqual(np.abs(actual[:,:,i].astype(int)+actual[:,:,j]-
                                                ref[:,:,i]-ref[:,:,j]).max(),6)
            data = zlib.decompress(body[1:])
            with self.assertRaisesRegex(ValueError,"difference"):
                lp.unpack_compact(zlib.compress(data[:-1]+b"\xff"),11,67,n)
            bad = chunks[:-1]+[(b"fgPV", body)]
            rewrite(self.png, bad)
            with self.assertRaises(ValueError):
                lp.recover(self.png)
        for n in (1,3):
            with self.assertRaises(ValueError):
                lp.compact_indices(n)
        with self.assertRaises(ValueError):
            lp.make(plate, self.out.with_suffix(".png"), True, small=True)

    def test_difference_bound(self):
        # Exercise independent colors and channels including the entire 8-bit domain.
        samples = np.random.default_rng(42).integers(0,256,(257,73,9,3),dtype=np.uint8)
        out = lp.unpack_compact(lp.compact(samples),73,257,9)
        self.assertLessEqual(np.abs(samples.astype(int)-out).max(), 5)
        np.testing.assert_array_equal(samples[:,:,[0,4,8]],out[:,:,[0,4,8]])

    def test_convert(self):
        for master in (False, True):
            self.png = self.root / ("source%d.png" % master)
            self.pack(master, self.grade())
            out = self.root / ("compact%d.png" % master)
            grade = out.with_suffix(".json")
            original = self.png.read_bytes()
            with contextlib.redirect_stdout(io.StringIO()):
                lp.compact_print(self.png, out)
            info = lp.recover(out, recipe=grade)
            self.assertTrue(info["compact"] and not info["master_verified"])
            self.assertEqual(self.png.read_bytes(),original)
            self.assertEqual(json.loads(grade.read_bytes()), self.grade())
            with out.open("rb") as src:
                self.assertEqual(list(lp.chunks(src))[:2], self.records()[:2])
            with self.assertRaises(ValueError):
                lp.compact_print(out, self.root/"again.png")

    def test_exact(self):
        grade = self.grade()
        self.pack(True, grade)
        report = lp.recover(self.png, self.out, self.edit)
        self.assertTrue(report["master_verified"])
        self.assertEqual(self.src.read_bytes(), self.out.read_bytes())
        self.assertEqual(json.loads(self.edit.read_bytes()), grade)
        self.assertEqual(report["preview"], hashlib.sha256(self.plate.preview()).hexdigest())
        # The public RGB image is a graded print, independent from the private payload.
        public = b"".join(v for k, v in self.records() if k == b"IDAT")
        scanlines = zlib.decompress(public)
        expected = lp.print_curve(self.plate.develop(grade), self.plate.metadata)
        self.assertEqual(scanlines, b"".join(b"\0"+row.tobytes() for row in expected))
        with self.assertRaises(ValueError):
            lp.recover(self.png, self.out)
        with self.assertRaises(ValueError):
            self.pack()

    def test_live(self):
        self.pack(False)
        report = lp.recover(self.png)
        self.assertFalse(report["master_verified"] or report["grade"])
        self.assertEqual(report["preview"], hashlib.sha256(self.plate.preview()).hexdigest())
        self.assertNotIn(b"fgRX", [k for k, _ in self.records()])
        with self.assertRaisesRegex(ValueError, "Master"):
            lp.recover(self.png, self.out)
        with self.assertRaisesRegex(ValueError, "No grade"):
            lp.recover(self.png, recipe=self.edit)
        self.assertFalse(self.edit.exists() or self.out.exists())

    def test_odd_shutters(self):
        for n in (1, 3, 7, 9):
            png, out = self.root/f"{n}.png", self.root/f"{n}.fneg"
            self.src.write_bytes(example(w=3, h=2, n=n))
            with contextlib.redirect_stdout(io.StringIO()):
                lp.make(lp.Negative(self.src), png, True)
            self.assertTrue(lp.recover(png, out)["master_verified"])
            self.assertEqual(out.read_bytes(), self.src.read_bytes())

    def test_predictors(self):
        # Independent three-pixel vector. Green decorrelation precedes horizontal differences.
        group = np.array([[[[1, 3, 7]], [[5, 2, 1]], [[4, 5, 2]]]], "u1")
        packed = lp.prepare(group)
        self.assertEqual(zlib.decompress(packed), bytes((254, 3, 4, 5, 255, 251, 252, 3, 254)))
        self.assertTrue(np.array_equal(lp.unpack(packed, 3, 1, 1), group))
        bits = np.array([0, 0x80000000, 1, 0x3f800001, 0x7f7fffff, 0xff7fffff], "<u4")
        values = bits.view("<f4")
        pred = np.ones(6, "<f4")
        self.assertEqual(lp.apply_error(lp.pack_error(values, pred), pred).tobytes(), bits.tobytes())

    def test_bad_structure(self):
        self.pack()
        raw = self.png.read_bytes()
        rows = self.records()
        for bad in [raw[:-1], raw+b"junk", raw[:50]+bytes([raw[50]^1])+raw[51:]]:
            self.png.write_bytes(bad)
            with self.assertRaises(ValueError):
                lp.recover(self.png, self.out)
        for invalid in [rows[:-1], rows[:3]+rows[2:], rows[:3]+rows[4:],
                        rows[:-2]+rows[-2:][::-1], rows+[rows[-1]]]:
            rewrite(self.png, invalid)
            with self.assertRaises(ValueError):
                lp.recover(self.png, self.out)
        self.assertFalse(self.out.exists())

    def test_recomputed_crc(self):
        self.pack(True, self.grade())
        original = self.records()
        # Forge-level checks must still reject valid PNG chunks with incorrect contents.
        for pos in (8, 40, 80, 136):
            rows = original.copy()
            k, b = rows[2]
            rows[2] = (k, b[:pos]+bytes([b[pos]^1])+b[pos+1:])
            rewrite(self.png, rows)
            with self.assertRaises(ValueError):
                lp.recover(self.png, self.out, self.edit)
        for key, bad in [("mask", "YQ=="), ("source", "0"*64), ("gain", [])]:
            rows = original.copy()
            rows[7] = (b"fgED", zlib.compress(json.dumps({**self.grade(), key: bad}).encode()))
            rewrite(self.png, rows)
            with self.assertRaises(ValueError):
                lp.recover(self.png, self.out, self.edit)
        k, payload = original[-1]
        plane = bytearray(zlib.decompress(payload[16:]))
        plane[0] ^= 2
        rewrite(self.png, original[:-1]+[(k, payload[:16]+zlib.compress(plane))])
        with self.assertRaisesRegex(ValueError, "Master verification failed"):
            lp.recover(self.png, self.out, self.edit)
        self.assertFalse(self.out.exists() or self.edit.exists())


if __name__ == "__main__":
    unittest.main()
