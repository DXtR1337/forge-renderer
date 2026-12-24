#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check that every control of the film look does what docs/film-look.md says."""
import hashlib
import json
import re
import struct
import subprocess as sp
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(ROOT / "examples"))
import scene  # noqa: E402

W, H = 192, 108
OFF = "ao=0,contact=0,air=0,haze=1,skin=0,cream=0,cat=0,core=0,smear=0,print=0,halation=0,flare=0,grain=0,mist=1"


def card(y, l, r, material, bottom=-2., top=2.):
    return [(l, y, bottom), (r, y, bottom), (r, y, top), (l, y, top)], (0, -1, 0), material


def stage(aperture=0., focus=4., density=0., lamps=()):
    # The camera looks along +Y, 36 mm wide sensor and lens: at y = 1 the frame is 1 wide.
    rows = [(0., 0., 0., 0.)] * 144
    rows[:4] = [(0, 0, 0, 36), (1, 0, 0, focus), (0, 0, 1, aperture), (0, 1, 0, 0)]
    rows[4:8] = [(0, 0, 0, density), (0, 0, 0, 1), (0, 0, 0, 0), (.86, 1.1, 1., 0)]
    rows[8] = (0., 1., float(len(lamps)), 0.)
    for i, (point, radius, colour, energy) in enumerate(lamps):
        rows[16 + 4*i:18 + 4*i] = [(*point, radius), (*colour, energy)]
    return b"".join(scene.floats(*r) for r in rows)


def assets(materials, fixed):
    return scene.integers(0x46534C41, 0, 0, 0, 0, 0, 0, len(materials)) + b"".join(materials) + scene.mesh(fixed)


class FilmLook(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="tmp-forge-look-")
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)

    def cli(self, *args, data=b"", status=0):
        p = sp.run([EXE, *map(str, args)], cwd=self.root, input=data, capture_output=True, timeout=300)
        self.assertEqual(p.returncode, status, (args, p.stderr.decode(errors="replace")[-1200:]))
        return p.stdout

    def render(self, *args, data=b""):
        size = () if "--width" in args else ("--width", W, "--height", H)
        return self.cli("render", "--path", "film", *size, "--out", "-", *args, data=data)

    def print_of(self, *args, data=b""):
        return hashlib.sha256(self.render(*args, data=data)).hexdigest()

    def sums(self, *args, data, size=(W, H)):
        # Linear radiance before the filter and the print, averaged over the exposure.
        self.render("--filter", "off", "--sums", "linear.f32", "--force", "--width", size[0], "--height", size[1],
                    *args, data=data)
        spp = args[args.index("--spp") + 1]
        rows = [tuple(c / spp for c in p[:3]) for p in struct.iter_unpack("<4f", (self.root / "linear.f32").read_bytes())]
        self.assertEqual(len(rows), size[0] * size[1])
        return rows

    def streak(self, shutter, spp, *look, centre=0., aperture=0., focus=4.):
        # A lamp the width of two pixels crosses seven pixels per phase.
        w, h = 640, 40
        step = 7. * 4. / w
        poses = []
        for j in range(shutter):
            offset = ((j + 1) // 2) * (-1 if j % 2 else 1)
            x = centre + offset * step + .003
            poses.append(stage(aperture, focus) + scene.mesh([card(4., x - .00625, x + .00625, 1, -.4, .4)]))
        head = assets([scene.material((0, 0, 0)), scene.material((0, 0, 0), kind=1, emission=(4, 2, 1))],
                      [card(9., -9, 9, 0, -9, 9)])
        pixels = self.sums("--input", "-", "--shutter", shutter, "--spp", spp, *look, size=(w, h),
                           data=head + b"".join(poses))
        # The taps are jittered per pixel. A column shows the streak itself.
        return [sum(pixels[y * w + x][0] for y in range(h)) / h for x in range(w)]

    def test_streak(self):
        for shutter, spp in ((5, 5), (15, 15), (3, 9)):
            with self.subTest(shutter=shutter, spp=spp):
                gaps = self.streak(shutter, spp, "--film", "smear=0")
                joined = self.streak(shutter, spp)
                reach = [x for x, v in enumerate(gaps) if v > 0]
                self.assertLess(sum(v > 0 for v in gaps), .6 * (reach[-1] - reach[0]), "expected separate copies")
                inner = joined[reach[0] + 4:reach[-1] - 3]
                self.assertGreater(min(inner), .25 * max(inner), "the streak still has gaps")
                self.assertAlmostEqual(sum(joined) / sum(gaps), 1., delta=.04)

    def test_streak_before_the_focus(self):
        # The motion has to follow the light into the same depth layer. First a circle of two pixels,
        # shared by the sharp and the near layer. Then a lamp near the edge of the frame, in front of
        # the plane of focus by depth but behind it by distance along the ray.
        for name, lens in (("shared", dict(aperture=.1125, focus=4.5)),
                           ("off the axis", dict(aperture=.525, focus=4.2, centre=1.5))):
            with self.subTest(name):
                gaps = self.streak(9, 9, "--film", "smear=0", **lens)
                joined = self.streak(9, 9, **lens)
                reach = [x for x, v in enumerate(gaps) if v > .02 * max(gaps)]
                inner = joined[reach[0] + 6:reach[-1] - 5]
                mean = sum(inner) / len(inner)
                ripple = (sum((v - mean)**2 for v in inner) / len(inner))**.5 / mean
                self.assertLess(ripple, .5, "the phases stay separate copies")
                self.assertAlmostEqual(sum(joined) / sum(gaps), 1., delta=.04)

    def test_glow_stops_nothing(self):
        def picture(kinds):
            mats = [scene.material((0, 0, 0), kind=1, emission=(.5, .5, .5))]
            mats += [scene.material((0, 0, 0), kind=k, emission=(.25, 0, 0)) for k in kinds]
            return self.sums("--input", "-", "--spp", 1, "--shutter", 1, data=assets(
                mats, [card(4., -9, 9, 0, -9, 9), *(card(2. + i, -.5, .5, i + 1) for i in range(len(kinds)))])
                + stage() + scene.mesh([]))
        middle, edge = H // 2 * W + W // 2, H // 2 * W + 4
        one, two = picture([9]), picture([9, 9])
        for pixels, red in ((one, .75), (two, 1.)):
            self.assertAlmostEqual(pixels[middle][0], red, delta=.01)
            self.assertAlmostEqual(pixels[middle][2], .5, delta=.01)
            self.assertAlmostEqual(pixels[edge][0], .5, delta=.01)

    def test_air(self):
        # A lamp just out of frame lights nothing but the haze in front of a black wall.
        data = assets([scene.material((0, 0, 0))], [card(6., -9, 9, 0, -9, 9)])
        data += stage(density=.08, lamps=[((0, 3., 1.2), .05, (1, 1, 1), 60.)]) + scene.mesh([])
        args = ("--input", "-", "--shutter", 1, "--spp", 1, "--filter", "off")
        lit = self.render(*args, "--film", "grain=0", data=data)
        dark = self.render(*args, "--film", "grain=0,air=0", data=data)
        self.assertGreater(sum(lit[1::4]), 1.3 * sum(dark[1::4]))

    def test_air_follows_the_lens(self):
        # A black post stands before lit haze. In focus it has an edge, out of focus none.
        def edge(aperture):
            data = assets([scene.material((0, 0, 0))], [card(30., -40, 40, 0, -40, 40), card(12., -.6, .6, 0, -9, 9)])
            data += stage(aperture, 2., .08, [((0, 20., 4.), .05, (1, 1, 1), 4000.)]) + scene.mesh([])
            pixels = self.render("--input", "-", "--shutter", 1, "--spp", 5, "--width", 640, "--height", 96,
                                 "--film", "grain=0,mist=0,vignette=0,aberration=0,haze=0", data=data)
            row = [sum(pixels[4*(640*y + x) + 1] for y in range(40, 56)) / 16 for x in range(200, 320)]
            self.assertGreater(max(row) - min(row), 20)
            return max(abs(a - b) for a, b in zip(row, row[8:])) / (max(row) - min(row))
        self.assertGreater(edge(0.), .7)
        self.assertLess(edge(.05), .5)

    def test_fire_before_a_pane(self):
        # A pane packs two depths into one word. The flames still have to end at it.
        pose = bytearray(stage())
        struct.pack_into("<3f", pose, 13*16, 0., 6., 1.)
        struct.pack_into("<3f", pose, 14*16, 0., 6., -1.)
        data = assets([scene.material((0, 0, 0)), scene.material((0, 0, 0), rough=.1, kind=3)],
                      [card(9., -9, 9, 0, -9, 9), card(7.5, -8, 8, 1, -8, 8)]) + bytes(pose) + scene.mesh([])
        args = ("--input", "-", "--effect", "embers", "--shutter", 1, "--spp", 2)
        layers = sum(p[0] for p in self.sums(*args, data=data))
        plain = sum(p[0] for p in self.sums(*args, "--film", "cream=0", data=data))
        self.assertGreater(plain, 100)
        self.assertAlmostEqual(layers / plain, 1., delta=.05)

    def test_every_control(self):
        # The clip has a lamp, glass, a cutout and a moving card. Add skin and an open lens.
        source = bytearray(scene.assets())
        poses = [bytearray(scene.pose(j / 24)) for j in (0, -4, 4)]
        for p in poses:
            struct.pack_into("<2f", p, 1*16 + 12, 3.1, 0.)
            struct.pack_into("<f", p, 2*16 + 12, .045)
        data = bytes(source) + b"".join(poses)
        args = ("--input", "-", "--shutter", 3, "--spp", 5)
        full = self.print_of(*args, data=data)
        self.assertEqual(full, self.print_of(*args, data=data), "the look is not repeatable")
        for change in ("ao=0", "air=0", "haze=1", "anisotropy=0", "reach=2", "cream=0", "cat=0", "core=0",
                       "smear=0", "print=0", "grain=0", "mist=0", "vignette=0", "aberration=0"):
            with self.subTest(change=change):
                self.assertNotEqual(full, self.print_of(*args, "--film", change, data=data))
        plain = self.print_of(*args, "--look", "classic", data=data)
        self.assertNotEqual(full, plain)
        self.assertEqual(plain, self.print_of(*args, "--film", OFF, data=data), "classic is not all controls off")
        # Contact shadows need maps, and maps need a scene without glass.
        brass = ("--scene", "chronometer", "--shutter", 1, "--spp", 5)
        self.assertNotEqual(self.print_of(*brass), self.print_of(*brass, "--film", "contact=0"))
        # The clip has no lamp in view. These two only answer to one.
        lamp = assets([scene.material((0, 0, 0)), scene.material((0, 0, 0), kind=1, emission=(30, 24, 18))],
                      [card(6., -9, 9, 0, -9, 9), card(4., -.3, .3, 1, -.3, .3)]) + stage() + scene.mesh([])
        args = ("--input", "-", "--shutter", 1, "--spp", 5)
        for change in ("halation=0", "flare=0"):
            with self.subTest(change=change):
                self.assertNotEqual(self.print_of(*args, data=lamp), self.print_of(*args, "--film", change, data=lamp))

    def test_skin(self):
        # Half of a card in shadow. Red light crosses the edge, blue stays.
        for kind in (0, 4):
            data = assets([scene.material((.6, .5, .5), rough=.5, kind=kind), scene.material((0, 0, 0))],
                          [card(1., -.09, .09, 0, -.05, .05)])
            data += stage(focus=1., lamps=[((.4, -.6, .1), .001, (1, 1, 1), 3.)])
            data += scene.mesh([card(.9, .040, .3, 1, -.3, .3)])
            args = ("--input", "-", "--shutter", 1, "--spp", 5)
            soft = self.print_of(*args, data=data)
            hard = self.print_of(*args, "--film", "skin=0", data=data)
            self.assertEqual(soft == hard, kind == 0)

    def test_ten_bits(self):
        args = ("--scene", "chronometer", "--shutter", 3, "--spp", 5)
        eight = self.render(*args, "--pipe-nv12")
        ten = self.render(*args, "--pipe-p010", "--stats-json", "video.json")
        self.assertEqual((len(eight), len(ten)), (W*H*3//2, W*H*3))
        words = struct.unpack(f"<{len(ten)//2}H", ten)
        self.assertFalse(any(w & 63 for w in words), "P010 keeps its samples in the high ten bits")
        luma = [w >> 6 for w in words[:W*H]]
        self.assertTrue(64 <= min(luma) and max(luma) <= 940)
        self.assertGreater(len({v & 3 for v in luma}), 3, "ten bits came from eight")
        self.assertLess(sum(abs(v / 4 - e) for v, e in zip(luma, eight)) / len(luma), .6)
        report = json.loads((self.root / "video.json").read_text())
        self.assertEqual((report["pipe_p010"], report["pipe_nv12"], report["video_bytes"]), (True, False, len(ten)))

    def test_options(self):
        film = ("--path", "film")
        for flags, reason in (
                ((*film, "--film", "smaer=1"), "Unknown --film control smaer"),
                ((*film, "--film", "smear"), "Expected KEY=VALUE"),
                ((*film, "--film", "ao=1;skin=0"), "Invalid number"),
                ((*film, "--film", "ao=-1"), "must be in [0, 100]"),
                ((*film, "--film", "ao=nan"), "must be in [0, 100]"),
                ((*film, "--look", "noir"), "Expected --look film or classic"),
                ((*film, "--pipe-nv12", "--pipe-p010"), "Choose --pipe-nv12 or --pipe-p010"),
                ((*film, "--shutter", 17, "--spp", 17), "Expected --shutter in [1, 15]"),
                (("--film", "ao=1"), "--film requires --path film"),
                (("--strict-reuse",), "--strict-reuse requires --path film"),
                (("--shutter", 11, "--spp", 11, "--negative", "x.fneg"), "at most nine shutter phases")):
            with self.subTest(flags=flags):
                run = sp.run([EXE, "render", "--width", "64", "--height", "36", "--out", "x.png", *map(str, flags)],
                             cwd=self.root, capture_output=True, text=True, timeout=60)
                self.assertEqual(run.returncode, 1)
                self.assertIn(reason, run.stderr)
        self.assertFalse((self.root / "x.png").exists())
        # The help text, the parser and the manual list the same controls.
        text = self.cli("--help").decode()
        listing = text[text.index("Keys and defaults:"):text.index("--strict-reuse")]
        keys = dict(re.findall(r"\b([a-z]+) (\d*\.?\d+)", listing))
        self.assertEqual(len(keys), 18)
        manual = (ROOT / "docs" / "film-look.md").read_text(encoding="utf-8")
        table = dict(re.findall(r"^\| `([a-z]+)` \| ([\d.]+) \|", manual, re.M))
        self.assertEqual({k: float(v) for k, v in table.items()}, {k: float(v) for k, v in keys.items()})


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[2:]])
