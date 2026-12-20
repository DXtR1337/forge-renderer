# SPDX-License-Identifier: MIT
"""CPU checks for the projection and encoding used by the interactive example."""
import unittest
import numpy as np
from bake import atlas_record, unpack_atlas, FACES, basis, cubature, projection, sh, equirect, encode_hdr, views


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

    def test_packed_views(self):
        for count in (18, 81):
            stage = np.zeros((144, 4), dtype="<f4")
            stage[8, 2] = 4
            stage[16:32] = 9
            p = (np.arange(count*3).reshape(-1, 3) - 5) * .17
            blob = atlas_record(p, stage)
            self.assertEqual(len(blob), 2312)
            records = np.frombuffer(blob[:-8], "<f4").reshape(-1, 4)
            np.testing.assert_array_equal(records[16:32], stage[16:32])
            for i, origin in enumerate(p):
                for f, data in enumerate(views(origin, stage, True)):
                    camera = records[32+4*f:36+4*f].copy()
                    start = 56 + 4*(i//4)
                    camera[0, :3] = records[start:start+3, i % 4]
                    self.assertEqual(camera.tobytes(), data[:64])
            with self.assertRaises(ValueError):
                atlas_record(p[:-1], stage)

    def test_tile_order(self):
        # Encode both the face and bottom-up pixel coordinates in every tile.
        for n, s in ((18, 8), (81, 24)):
            faces = np.arange(n*6*s*s*3, dtype=np.int32).reshape(n, 6, s, s, 3)
            pixels = np.empty((n*6//27*s, 27*s, 3), dtype=np.int32)
            for i, face in enumerate(faces.reshape(-1, s, s, 3)):
                y, x = divmod(i, 27)
                row = len(pixels) - (y+1)*s
                pixels[row:row+s, x*s:(x+1)*s] = face
            np.testing.assert_array_equal(unpack_atlas(pixels, s), faces)
            with self.assertRaises(ValueError):
                unpack_atlas(pixels[:, :-1], s)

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
