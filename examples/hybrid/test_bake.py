# SPDX-License-Identifier: MIT
"""CPU checks for the projection and encoding used by the interactive example."""
import unittest
import numpy as np
from bake import FACES, basis, cubature, projection, sh, equirect, encode_hdr, views


class Probes(unittest.TestCase):
    def test_pinhole_axes(self):
        for face in FACES:
            r, u, f = basis(face)
            np.testing.assert_array_equal(np.cross(r, u), -f)
            np.testing.assert_array_equal(np.stack([r, u, f]) @ np.stack([r, u, f]).T, np.eye(3))

    def test_black_environment_has_no_moving_geometry(self):
        stage = np.ones((144, 4), dtype="<f4")
        records = list(views((3, 5, 7), stage, True))
        self.assertEqual(len(records), 6)
        for data in records:
            self.assertEqual(len(data), 2312)
            self.assertEqual(data[-8:], bytes(8))
            rows = np.frombuffer(data[:2304], "<f4").reshape(-1, 4)
            np.testing.assert_array_equal(rows[0], [3, 5, 7, 18])
            np.testing.assert_array_equal(rows[4:7], np.zeros((3, 4)))
            np.testing.assert_array_equal(rows[16:], stage[16:])

    def test_uniform_and_directional_fields(self):
        d, w = cubature(24)
        self.assertAlmostEqual(float(w.sum()), 1)
        p = projection(24)
        normals = np.vstack((FACES, [[.6, .8, 0]]))
        # A constant sky stays constant. A linear field is attenuated by 2/3.
        result = sh(normals) @ p @ (d + 1.)
        np.testing.assert_allclose(result, 1 + normals * (2/3), rtol=0, atol=1e-10)

    def test_hdr_quantization(self):
        x = np.array([[[0., 0., 0.], [.002, .008, .015], [.2, 1., 5.], [27., 12., 1.]]])
        raw = encode_hdr(x)
        decoded = np.ldexp(raw[..., :3].astype(float)/255., raw[..., 3:].astype(int)-128)
        self.assertTrue(np.all(abs(x-decoded) <= np.max(x, axis=2, keepdims=True)/255. + 1e-8))
        with self.assertRaises(ValueError):
            encode_hdr(-x)

    def test_panorama_orientation(self):
        n = 48
        rays, _ = cubature(n)
        env = equirect(rays.reshape(6, n, n, 3))
        for y, x, direction in [(n, 2*n, [1, 0, 0]), (n, 3*n, [0, 0, 1]),
                                (n, n, [0, 0, -1]), (0, n, [0, -1, 0]), (-1, n, [0, 1, 0])]:
            np.testing.assert_allclose(env[y, x], direction, rtol=0, atol=.02)


if __name__ == "__main__":
    unittest.main()
