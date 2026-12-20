#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Independent, tiny three-phase exposure with known analytic grades. No OpenGL."""
import base64
import math
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import negative

try:
    import numpy as np
except ImportError:
    np = None


def example():
    data = struct.pack("<8s8I4f2I", b"FGENEG1\n", 2, 1, 7, 3, 5, 24, 1, 2, .5, 1., 1., 0., 3, 4)
    for count, clock, x, a in [(3, 0., 6., 1.), (2, -.5, 14., 2.), (2, .5, 23., 3.)]:
        data += struct.pack("<If", count, clock)
        for value in (x, a, 2., 1.):
            data += struct.pack("<6f", *(value,)*6)
    return data+b"FGENEND\n"


class Film(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "one.fneg"
        self.path.write_bytes(example())

    def test_header(self):
        n = negative.Negative(self.path)
        self.assertEqual(n.spp, 7)
        self.assertEqual([p["index"] for p in n.phases], [1, 0, 2])
        self.assertEqual([p["time"] for p in n.phases], [-.5, 0., .5])
        self.assertEqual(n.metadata["lamps"], ["00000001", "00000002"])

    def test_reject(self):
        blob = example()
        for bad in (blob[:34], blob[:-1], blob+b"x", blob[:-1]+b"!", b"X"+blob[1:],
                    blob[:64]+struct.pack("<I", 1)+blob[68:],
                    blob[:68]+struct.pack("<f", math.nan)+blob[72:],
                    blob[:36]+struct.pack("<I", 1)+blob[40:]):
            self.path.write_bytes(bad)
            with self.assertRaises(ValueError):
                negative.Negative(self.path)

    @unittest.skipIf(np is None, "Install NumPy for pixel checks")
    def test_replay(self):
        n = negative.Negative(self.path)
        a = np.ones((3, 4, 3))
        recipe = dict(format="forge-grade/1", source=n.identity, gain=a.copy(), paint=a.copy(), mask=None)
        original = n.develop(None)
        self.assertEqual(original.tobytes(), struct.pack("<6f", *(23./7,)*6))
        self.assertEqual(original.tobytes(), n.develop(recipe).tobytes())
        # Leave lamp A out of the background and paint just the last phase's lamp A on the right.
        recipe["gain"][:, 0] = 0.
        recipe["paint"][:] = 0.
        recipe["paint"][2, 0] = 7/2
        recipe["mask"] = base64.b64encode(b"\0\xff").decode()
        edited = n.develop(recipe)
        self.assertEqual(edited.tobytes(), struct.pack("<6f", *(17./7,)*3, *(1.5,)*3))
        for key, bad in [("gain", [[]]), ("paint", a*-1), ("source", "elsewhere"), ("mask", "YWJj")]:
            with self.assertRaises(ValueError):
                n.develop({**recipe, key: bad})
        self.assertEqual(n.preview().shape, (1, 2, 3, 4, 3))

    @unittest.skipIf(np is None, "Install NumPy for pixel checks")
    def test_nonfinite(self):
        blob = bytearray(example())
        struct.pack_into("<f", blob, 72, math.inf)
        self.path.write_bytes(blob)
        with self.assertRaises(ValueError):
            negative.Negative(self.path).develop(None)


if __name__ == "__main__":
    unittest.main()
