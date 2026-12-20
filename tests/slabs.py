#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FP32 interval check for the slab predicate. Separate from tests/rays.glsl.
Assumes finite normal values, RNE subtraction and multiplication, and up to
2.5 ulps in 1/d. No claim about subnormals, arbitrary compiler rewrites or
triangle distances. The example uses simulated reciprocals, not a driver log.
"""
from fractions import Fraction
import math
import struct
import unittest

U = Fraction(1, 2**24)


def fp(x):
    return struct.unpack("<f", struct.pack("<f", float(x)))[0]


def distance(d, inv):
    ideal = 1/Fraction(d)
    e = math.frexp(float(ideal))[1]
    spacing = Fraction(2)**(e-24)
    if fp(d) != d or fp(inv) != inv or abs(ideal-inv) > 2.5*spacing:
        raise ValueError("outside the reciprocal model")
    return fp(d*inv)


class Predicate(unittest.TestCase):
    def test_corner(self):
        # Enter at X=d.x, exit at Y=d.y. The exact ray from zero touches at t=1.
        tn = distance(.4519999921321869, 2.2123899459838867)
        tf = distance(.45233601331710815, 2.210745334625244)
        self.assertEqual((tn,tf), (1+4*U,1-5*U))

        def accept(left,right,stop):
            lower = fp(tn-fp(tn*left*U))
            upper = fp(tf+fp(tf*right*U))
            return lower < stop and upper >= max(lower, fp(.00005))

        self.assertFalse(accept(0,8,2))
        self.assertTrue(accept(0,14,2))
        self.assertFalse(accept(0,14,1+2*U))
        self.assertTrue(accept(9,9,1+2*U))
        self.assertFalse(accept(9,9,.9999))

    def test_rounding_envelope(self):
        # Up to 5u relative in division, followed by two ordinary roundings.
        # Both endpoints then pay for a rounded product and a rounded shift.
        pad = 9*U*(1-U)
        self.assertLess((1+5*U)*(1+U)**3*(1-pad), 1)
        self.assertGreater((1-5*U)*(1-U)**3*(1+pad), 1)

    def test_validated_world_scale(self):
        # Stream coordinates at the 1e7 limit, with the largest non-flat reciprocal.
        value = fp(fp(1.e7 - -1.e7) * fp((1+5*float(U))/fp(1.e-30)))
        self.assertTrue(math.isfinite(fp(value*(1+9*float(U)))))
        self.assertLess(fp(fp(1.e-30)*1.e6)*fp(1.e29), 2.e6)


if __name__ == "__main__":
    unittest.main()
