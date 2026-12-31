#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check that --path ink draws what docs/ink.md says: strokes that keep still, tones, held drawings."""
import json
import math
import re
import subprocess as sp
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(ROOT / "examples"))
import scene  # noqa: E402

W, H = 480, 270
PLAIN = "boil=0,grain=0,vignette=0,bloom=0,mist=0"
WHITE, BLACK, RED = "#ffffff", "#000000", "#ff0000"


def card(y, left, right, material, bottom=-9., top=9., lean=0.):
    # lean moves the upper corners to the right.
    return [(left, y, bottom), (right, y, bottom), (right + lean, y, top), (left + lean, y, top)], (0, -1, 0), material


def ground(z, material, size=85.):
    return [(-size, -size, z), (size, -size, z), (size, size, z), (-size, size, z)], (0, 0, 1), material


def stage(x=0., time=0., sun=(-.5, -.8, .4), z=0., tint=(1, 1, 1), lamps=1, bulb=None, fog=0.):
    # The camera looks along +Y, sensor and lens 36 mm: at y = 1 the frame is 1 wide.
    rows = [(0., 0., 0., 0.)] * 144
    rows[:4] = [(x, 0, z, 36), (1, 0, 0, 4), (0, 0, 1, 0), (0, 1, 0, 0)]
    rows[4:8] = [(.2, .2, .2, fog), (.2, .2, .2, 1), (0, 0, 0, 0), (.1, .1, .1, 0)]
    rows[8] = (time, 1., lamps, 0.)
    rows[16:18] = [(*sun, -.01), (*tint, 3.)]
    if bulb:
        rows[20:22] = [(*bulb, .05), (1, 1, 1, 50.)]
    return b"".join(scene.floats(*r) for r in rows)


def assets(count, fixed=()):
    materials = [scene.material((.8, .8, .8))] * count
    return scene.integers(0x46534C41, 0, 0, 0, 0, 0, 0, count) + b"".join(materials) + scene.mesh(list(fixed))


def paint(light, shade=None, **rest):
    return dict(light=light, shade=shade or light, deep=shade or light, line=RED, rim=0, **rest)


class Ink(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="tmp-forge-ink-")
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)

    def cli(self, *args, data=b"", status=0):
        p = sp.run([EXE, *map(str, args)], cwd=self.root, input=data, capture_output=True, timeout=300)
        self.assertEqual(p.returncode, status, (args, p.stderr.decode(errors="replace")[-1200:]))
        return p.stdout

    def render(self, *args, data=b"", styles=None, size=(W, H)):
        if styles is not None:
            (self.root / "ink.json").write_text(json.dumps(
                {"materials": [dict(index=i, **s) for i, s in enumerate(styles)]}))
            args = (*args, "--ink-style", "ink.json")
        if data:
            args = (*args, "--input", "-")
        return self.cli("render", "--path", "ink", "--width", size[0], "--height", size[1], "--out", "-", *args,
                        data=data)

    def channel(self, picture, c, frame=0, size=(W, H)):
        w, h = size
        self.assertEqual(len(picture) % (4 * w * h), 0)
        at = 4 * w * h * frame
        return [list(picture[at + 4 * w * y + c:at + 4 * w * (y + 1):4]) for y in range(h)]

    def creep(self, size):
        # The camera creeps by a sixteenth of a pixel per frame. A leaning border has to follow it in every
        # row, without the staircase of the samples and without a jump.
        w, h = size
        frames, lean = 32, .7
        fixed = [card(4., -30, 30, 0), card(3.9, -30, 0, 1, lean=lean)]
        step = 3.9 / w / 16
        data = assets(2, fixed) + b"".join(stage(x=j * step, time=j / 24) + scene.mesh([]) for j in range(frames))
        styles = [paint(WHITE, flat=True, weight=0), paint(BLACK, flat=True, weight=0)]
        video = self.render("--frames", frames, "--ink", PLAIN + ",hold=1", data=data, styles=styles, size=size)
        self.assertEqual(len(video), frames * w * h * 4)
        worst = still = 0.
        rows = range(h // 7, h - h // 7)
        before = None
        for j in range(frames):
            at = 4 * w * h * j + 1
            edge = [w - sum(video[at + 4 * w * y:at + 4 * w * (y + 1) - 1:4]) / 255. for y in rows]  # the black part
            for y, e in zip(rows, edge):
                z = (h / 2 - y - .5) / w * 3.9
                x = (lean * (z + 9) / 18 - j * step) / 3.9 * w + w / 2
                worst = max(worst, abs(e - x))
            if before:
                still = max(still, max(abs(a - b - 1 / 16) for a, b in zip(before, edge)))
            before = edge
        print(f"\nedge at {w}x{h}: {worst:.3f} pixels from the exact line, {still:.3f} between two frames",
              file=sys.stderr)
        return worst, still

    def test_edge_keeps_still(self):
        for size in ((1080, 1080), (W, H)):
            with self.subTest(size=size):
                worst, still = self.creep(size)
                self.assertLess(worst, .15)
                self.assertLess(still, .08)

    def stroke(self, *controls, weight=1., frames=1, gap=.6, frame=0, size=(W, H)):
        # Width of a stroke between two white cards at different depths, averaged over the rows.
        fixed = [card(4., -30, 30, 0), card(4. - gap, -30, 0, 1, lean=.3)]
        data = assets(2, fixed) + b"".join(stage(x=j * .0004, time=j / 24) + scene.mesh([]) for j in range(frames))
        styles = [paint(WHITE, flat=True, weight=weight), paint(WHITE, flat=True, weight=weight)]
        picture = self.render("--frames", frames, "--ink", ",".join((PLAIN, "hold=1", *controls)), data=data,
                              styles=styles, size=size)
        widths = []
        for j in range(frames):
            green = self.channel(picture, 1, j, size)
            widths.append([sum(255 - v for v in row) / 255. for row in green[size[1] // 5:-size[1] // 5]])
        return widths

    def test_stroke(self):
        size = (1280, 720)
        mean = lambda widths: sum(widths[0]) / len(widths[0])
        one, two, none = (mean(self.stroke(f"line={n}", size=size)) for n in (1, 2, 0))
        self.assertGreater(one, .5)
        self.assertAlmostEqual(two / one, 2., delta=.35)
        self.assertEqual(none, 0.)
        self.assertEqual(mean(self.stroke(weight=0., size=size)), 0.)
        # In a slow pan the stroke keeps its width from frame to frame.
        widths = self.stroke("line=1.5", frames=16, size=size)
        change = max(abs(a - b) for f, g in zip(widths, widths[1:]) for a, b in zip(f, g))
        print(f"\nstroke: {one:.2f} pixels, changes by up to {change:.3f} between frames", file=sys.stderr)
        self.assertLess(change, .3)

    def test_step_inside_a_field(self):
        # One material before itself: the stroke comes from the depth alone, and gap=N sets how deep.
        def dark(gap, *controls):
            fixed = [card(4., -30, 30, 0), card(4. - gap, -30, 0, 0)]
            picture = self.render("--ink", ",".join((PLAIN, *controls)), size=(1280, 720),
                                  data=assets(1, fixed) + stage() + scene.mesh([]),
                                  styles=[paint(WHITE, flat=True)])
            return sum(255 - v for v in self.channel(picture, 1, size=(1280, 720))[360]) / 255.
        self.assertGreater(dark(.5), .3)
        self.assertEqual(dark(.004), 0.)
        self.assertEqual(dark(.5, "gap=100"), 0.)

    def test_two_tones_and_a_shadow(self):
        # A wall that faces the lamp and one that looks away. A card throws its shadow on the lit one.
        styles = [paint("#c0c0c0", "#404040", weight=0), paint(BLACK, flat=True, weight=0)]
        fixed = [card(4., -30, 30, 0)]
        blocker = scene.mesh([card(3., -.5, -.1, 1, -.2, .2)])
        def levels(sun, *controls, cast=blocker):
            picture = self.render("--ink", ",".join((PLAIN, *controls)), styles=styles,
                                  data=assets(2, fixed) + stage(sun=sun) + cast)
            return [v for row in self.channel(picture, 1) for v in row]
        lit = levels((-.5, -.8, .1), cast=scene.mesh([]))
        self.assertEqual({v for v in lit}, {0xc0})
        away = levels((-.5, .8, .1), cast=scene.mesh([]))
        self.assertEqual({v for v in away}, {0x40})
        shadow = levels((-.5, -.8, .1))
        self.assertGreater(sum(v == 0x40 for v in shadow), 300)
        between = sum(v not in (0, 0x40, 0xc0) for v in shadow)
        self.assertLess(between, .03 * W * H, "a tone has to be flat right up to its border")
        self.assertEqual(sum(v == 0x40 for v in levels((-.5, -.8, .1), "shadow=0")), 0)

    def test_patches(self):
        # A shadow smaller than patch=N of the figure disappears instead of leaving a speck.
        styles = [paint("#c0c0c0", "#404040", weight=0), paint(BLACK, flat=True, weight=0)]
        data = (assets(2, [card(4., -30, 30, 0)]) + stage(sun=(-.5, -.8, .1))
                + scene.mesh([card(3., -.5, -.38, 1, -.06, .06)]))
        def dark(*controls):
            picture = self.render("--ink", ",".join((PLAIN, *controls)), data=data, styles=styles)
            return sum(v == 0x40 for row in self.channel(picture, 1) for v in row)
        self.assertGreater(dark("patch=0"), 10)
        self.assertEqual(dark("patch=20"), 0)

    def test_thin_things(self):
        # A string half a pixel wide. The smoothing of borders swallows it unless its style is fine.
        fixed = [card(4., -30, 30, 0), card(3.9, -.5 * .5 * 3.9 / W, .5 * .5 * 3.9 / W, 1)]
        def seen(fine):
            picture = self.render("--ink", PLAIN, data=assets(2, fixed) + stage() + scene.mesh([]),
                                  styles=[paint(WHITE, flat=True, weight=0), paint(BLACK, flat=True, weight=0, fine=fine)])
            return [sum(255 - v for v in row) / 255. for row in self.channel(picture, 1)[20:-20]]
        self.assertEqual(max(seen(0)), 0.)
        self.assertGreater(min(seen(5)), .3)

    def test_held_drawings(self):
        # The cast is drawn on twos by default and the camera on ones.
        def video(hold, pan=0.):
            data = assets(2, [card(4., -30, 30, 0)]) + b"".join(
                stage(x=j * pan, time=j / 24) + scene.mesh([card(3., -.5 + .05 * j, .05 * j, 1, -.5, .5)]) for j in range(6))
            out = self.render("--frames", 6, "--ink", f"{PLAIN},hold={hold}", data=data,
                              styles=[paint(WHITE, flat=True), paint(BLACK, flat=True)])
            size = W * H * 4
            return [out[size * j:size * (j + 1)] for j in range(6)]
        self.assertEqual(len(set(video(1))), 6)
        twos = video(2)
        self.assertEqual(len(set(twos)), 3)
        self.assertEqual((twos[0], twos[2], twos[4]), (twos[1], twos[3], twos[5]))
        self.assertEqual(len(set(video(2, pan=.02))), 6)

    def test_any_frame_alone(self):
        # Render farms ask for single frames. Each has to match the same frame of the whole clip.
        size = W * H * 4
        whole = self.render("--scene", "kite", "--start", 6, "--frames", 5)
        self.assertTrue(whole == self.render("--scene", "kite", "--start", 6, "--frames", 5), "not repeatable")
        for j in (1, 4):
            alone = self.render("--scene", "kite", "--start", 6 + j)
            self.assertTrue(whole[size * j:size * (j + 1)] == alone, f"frame {j}")

    def test_mesh_ahead(self):
        # A built-in scene makes the mesh of the next drawing on another thread and asks for the stage alone while a
        # drawing is held. A stream brings whole poses in turn. Both have to end in the same bytes.
        clip = ("--start", 6, "--frames", 7)
        self.cli("export", "--scene", "meridian", *clip, "--out", "clip.forge")
        for hold in 2, 3:
            with self.subTest(hold=hold):
                look = ("--ink", f"hold={hold}")
                self.assertTrue(self.render("--scene", "meridian", *clip, *look) ==
                                self.render("--input", "clip.forge", *clip, *look))

    def test_every_control(self):
        # Each control in a picture where its work can be counted. The strokes, patches, steps, shadows and held
        # drawings have tests of their own above; here every key still has to pull the right way.
        size = (1280, 720)

        def green(data, styles, *controls):
            return self.channel(self.render("--ink", ",".join((PLAIN, *controls)), data=data, styles=styles, size=size),
                                1, size=size)

        def count(picture, test):
            return sum(test(v) for row in picture for v in row)
        nothing, wall = scene.mesh([]), [card(4., -30, 30, 0)]
        two = [paint("#c0c0c0", "#404040", weight=0), paint(BLACK, flat=True, weight=0)]
        side = (-.5, -.8, .1)

        def spread(boil):
            widths = self.stroke("line=2", f"boil={boil}", size=size)[0]
            return max(widths) - min(widths)

        # Narrow folds that turn away from the lamp, on a wall that faces it.
        folds = [([(x, 3.99, -9), (x + .010, 3.99, -9), (x + .010, 3.99, 9), (x, 3.99, 9)], (.95, .3, 0), 0)
                 for x in (-1.2 + .06 * i for i in range(40))]
        folded = assets(2, wall + folds) + stage(sun=side) + nothing

        speck = assets(2, wall) + stage(sun=side) + scene.mesh([card(3., -.5, -.38, 1, -.06, .06)])
        tall = assets(2, wall) + stage(sun=side) + scene.mesh([card(3., -.5, -.1, 1, -.2, .2)])
        step = assets(1, [*wall, card(3.5, -30, 0, 0)]) + stage() + nothing
        # A dark thing whose side looks to the right, where the rim comes from when the lamp stands left.
        turned = ([(-.4, 3., -.4), (.4, 3., -.4), (.4, 3., .4), (-.4, 3., .4)], (.8, -.6, 0), 1)
        dark = [paint(BLACK, flat=True, weight=0), {**paint(BLACK, weight=0), "rim": 1}]
        edged = assets(2, wall) + stage() + scene.mesh([turned])
        far = assets(1, [card(8., -30, 30, 0)]) + stage(fog=.05) + nothing
        lamp = assets(2, [*wall, card(3.9, -.3, .3, 1, -.3, .3)]) + stage() + nothing
        shining = [paint(BLACK, flat=True, weight=0), paint(WHITE, flat=True, weight=0)]
        white = [paint(WHITE, flat=True, weight=0)]
        inked = [paint(WHITE, flat=True)]

        def drawings(hold):
            data = assets(2, wall) + b"".join(
                stage(time=j / 24) + scene.mesh([card(3., -.5 + .05 * j, .05 * j, 1, -.5, .5)]) for j in range(6))
            video = self.render("--frames", 6, "--ink", f"{PLAIN},hold={hold}", data=data, styles=two)
            return len({video[k:k + 4 * W * H] for k in range(0, len(video), 4 * W * H)})
        sky = lambda **look: self.channel(self.render(
            "--ink", ",".join(f"{k}={v}" for k, v in {**dict(p.split("=") for p in PLAIN.split(",")), **look}.items()),
            data=assets(1, wall) + stage() + nothing, styles=[paint("#808080", flat=True, weight=0)], size=size), 1, size=size)
        rough = lambda picture: sum(abs(a - b) for row in picture[300:320] for a, b in zip(row, row[1:]))
        # Key, what is counted, its value when the control is weak and when it is strong. The count has to grow.
        for key, measure, weak, strong, least in (
                ("line", lambda n: sum(self.stroke(f"line={n}", size=size)[0]), 0, 1, 100),
                ("boil", spread, 0, 1, .3),
                ("tone", lambda n: -count(green(folded, two, f"tone={n}", "patch=0"), lambda v: v < 0x50), 0, 1, 2000),
                ("patch", lambda n: -count(green(speck, two, f"patch={n}"), lambda v: v == 0x40), 0, 20, 50),
                ("gap", lambda n: -count(green(step, inked, f"gap={n}"), lambda v: v < 200), 1, 100, 200),
                ("rim", lambda n: count(green(edged, dark, f"rim={n}"), lambda v: v > 60), 0, 1, 200),
                ("rim", lambda n: count(green(edged, dark, f"rim={n}"), lambda v: v > 60), 1, 3, 200),
                ("shadow", lambda n: count(green(tall, two, f"shadow={n}"), lambda v: v == 0x40), 0, 1, 1000),
                ("mist", lambda n: -green(far, white, f"mist={n}")[360][640], 0, 1, 40),
                ("bloom", lambda n: sum(green(lamp, shining, f"bloom={n}")[360][400:530]), 0, 1, 300),
                ("grain", lambda n: rough(sky(grain=n)), 0, 1, 2000),
                ("vignette", lambda n: -sky(vignette=n)[0][0], 0, 1, 10),
                ("hold", lambda n: -drawings(n), 1, 2, 3)):
            with self.subTest(control=key, strong=strong):
                a, b = measure(weak), measure(strong)
                print(f"\n{key}: {a:.4g} at {weak}, {b:.4g} at {strong}", file=sys.stderr)
                self.assertGreaterEqual(b - a, least)

    def test_controls_do_what_they_say(self):
        def look(*controls):
            return self.channel(self.render("--scene", "kite", "--ink", ",".join(("grain=0", *controls))), 1)
        full, bare = look(), look("line=0")
        # A wider pen covers more of the picture.
        covered = lambda picture: sum(abs(a - b) > 6 for x, y in zip(picture, bare) for a, b in zip(x, y))
        self.assertGreater(covered(full), .002 * W * H)
        self.assertGreater(covered(look("line=2")), 1.4 * covered(full))
        self.assertGreater(look("vignette=0")[0][0], full[0][0] + 10)
        # The upper rows are open sky: without grain neighbours are nearly the same.
        rough = lambda picture: sum(abs(a - b) for row in picture[:20] for a, b in zip(row, row[1:]))
        grainy = self.channel(self.render("--scene", "kite"), 1)
        self.assertGreater(rough(grainy), 4 * rough(full))

    def test_other_scenes(self):
        for name in ("keeper", "chronometer", "meridian"):
            with self.subTest(name):
                calm = "grain=0,vignette=0,bloom=0,mist=0"
                picture, bare = (self.render("--scene", name, "--ink", calm + more) for more in ("", ",line=0"))
                colours = {picture[i:i + 3] for i in range(0, len(picture), 4)}
                self.assertGreater(len(colours), 300)
                strokes = sum(a != b for a, b in zip(picture[1::4], bare[1::4]))
                self.assertGreater(strokes, .01 * W * H)
        # The black hole of eclipse is a screen effect of the tracer. Better no picture than one without it.
        p = self.cli("render", "--path", "ink", "--scene", "eclipse", "--out", "-", status=1)
        self.assertEqual(p, b"")

    def test_ground_below_the_camera(self):
        # Two triangles that reach far behind the eye are cut at the lens in every frame and leave no hole.
        frames = 48
        data = assets(1, [ground(0, 0)]) + b"".join(
            stage(x=.0137 * j, z=.15 + .0073 * j, time=j / 24) + scene.mesh([]) for j in range(frames))
        video = self.render("--frames", frames, "--ink", PLAIN + ",hold=1", data=data, styles=[paint(WHITE, flat=True)])
        for j in range(frames):
            self.assertEqual({v for row in self.channel(video, 1, j)[H // 2 + 8:] for v in row}, {255}, f"frame {j}")

    def test_wide_frame(self):
        size = (16384, 64)
        data = assets(1, [card(4., -30, 30, 0)]) + stage() + scene.mesh([])
        p = sp.run([EXE, "render", "--path", "ink", "--width", str(size[0]), "--height", str(size[1]), "--ink", PLAIN,
                    "--input", "-", "--out", "-"], input=data, cwd=self.root, capture_output=True, timeout=300)
        if b"exceeds the limits" in p.stderr or b"exceeds texture limit" in p.stderr:
            self.skipTest("this driver has smaller textures")
        self.assertEqual(p.returncode, 0, p.stderr.decode(errors="replace")[-600:])
        row = self.channel(p.stdout, 1, size=size)[32]
        self.assertEqual(len(set(row)), 1, "the wall has to reach the right edge")

    def test_broken_set(self):
        # A face that points past the last vertex must not reach the card.
        bad = scene.integers(3, 1) + scene.floats(*[0.] * 24) + scene.integers(0, 1, 900000, 0)
        data = assets(1)[:-len(scene.mesh([]))] + bad + stage() + scene.mesh([])
        self.cli("render", "--path", "ink", "--input", "-", "--out", "-", data=data, status=1)

    def test_style_file_changes_only_what_it_names(self):
        plain = self.render("--scene", "keeper")
        self.assertTrue(plain == self.render("--scene", "keeper", styles=[dict(rim=1)]))
        self.assertTrue(plain != self.render("--scene", "keeper", styles=[dict(light="#ff00ff")] * 12))

    def test_colours_follow_the_lamp(self):
        # Unstyled paint takes some of the colour of the lamp, in a clip exactly as in a single frame.
        head = assets(1, [card(4., -30, 30, 0)])
        poses = [stage(tint=t, time=0) + scene.mesh([]) for t in ((1, .2, .1), (.1, .3, 1))]
        calm = ("--ink", PLAIN + ",hold=1")
        both = self.render("--frames", 2, *calm, data=head + b"".join(poses))
        size = W * H * 4
        for j, pose in enumerate(poses):
            self.assertTrue(both[size * j:size * (j + 1)] == self.render(*calm, data=head + pose), f"lamp {j}")
        at = 4 * (W * (H // 2) + W // 2)
        self.assertGreater(both[at], both[at + 2])
        self.assertLess(both[size + at], both[size + at + 2])

    def test_lamps_of_a_held_drawing(self):
        styles = [paint("#c0c0c0", "#404040", weight=0)]
        wall, away = [card(4., -30, 30, 0)], (-.5, .8, .1)
        data = assets(1, wall) + b"".join(stage(sun=away, lamps=n) + scene.mesh([]) for n in (1, 0))
        video = self.render("--frames", 2, "--ink", PLAIN, data=data, styles=styles)
        self.assertTrue(video[:W * H * 4] != video[W * H * 4:], "a lamp that goes out has to reach a held drawing")

    def test_lamp_inside_the_cast(self):
        # A bulb in the middle of a thing has no direction. The sun still decides what is light.
        styles = [paint("#c0c0c0", "#404040", weight=0), paint(BLACK, flat=True, weight=0)]
        cast = scene.mesh([card(3., -.5, -.1, 1, -.2, .2), card(3.4, -.5, -.1, 1, -.2, .2)])
        head, sun = assets(2, [card(4., -30, 30, 0)]), (-.5, -.8, .1)
        alone = self.render("--ink", PLAIN + ",rim=0", styles=styles, data=head + stage(sun=sun) + cast)
        for bulb in ((-.301, 3.2, .001), (-.299, 3.2, -.002)):
            lit = self.render("--ink", PLAIN + ",rim=0", styles=styles,
                              data=head + stage(sun=sun, lamps=2, bulb=bulb) + cast)
            self.assertTrue(alone == lit)

    def test_shadow_without_a_cast(self):
        # A model on a wide floor, as --obj makes it, gets the same shadow as a moving one.
        styles = [paint("#c0c0c0", "#404040", weight=0), paint(BLACK, flat=True, weight=0)]
        wall, model, sun = [card(4., -30, 30, 0), ground(-9., 0)], [card(3., -.5, -.3, 1, -.1, .1)], (-.5, -.8, .1)
        def dark(fixed, moving):
            picture = self.render("--ink", PLAIN, styles=styles,
                                  data=assets(2, fixed) + stage(sun=sun) + scene.mesh(moving))
            return sum(v == 0x40 for row in self.channel(picture, 1)[:H // 2 + 40] for v in row)
        moving, still = dark(wall, model), dark(wall + model, [])
        self.assertGreater(moving, 200)
        self.assertLess(abs(still - moving), .25 * moving)

    def test_flame(self):
        # An emitter may keep its whole colour in a picture on black.
        fire = b"".join(bytes((255, 128, 20, 255) if x > 100 else (0, 0, 0, 255)) for x in range(128)) * 128
        material = scene.floats(0, 0, 0, 0, 0, 0, 0, .4, -1, -1, -1, 0, 0, 0, .49, 1)
        data = (scene.integers(0x46534C41, 1) + fire + scene.integers(0, 0, 0, 0, 0, 1) + material
                + scene.mesh([card(4., -30, 30, 0)]) + stage() + scene.mesh([]))
        picture = self.render("--ink", PLAIN, data=data)
        at = 4 * (W * (H // 2) + W // 2)
        self.assertGreater(picture[at], 200)
        self.assertGreater(picture[at], picture[at + 2] + 80)

    def test_video(self):
        rgba = self.render("--scene", "kite", "--ink", "grain=0")
        for flag, bytes_ in (("--pipe-nv12", 1), ("--pipe-p010", 2)):
            with self.subTest(flag):
                video = self.render("--scene", "kite", "--ink", "grain=0", flag)
                self.assertEqual(len(video), W * H * 3 // 2 * bytes_)
                luma = [v / (1 if bytes_ == 1 else 256) for v in
                        (video[:W * H] if bytes_ == 1 else memoryview(video[:2 * W * H]).cast("H"))]
                wrong = 0.
                for i in range(0, W * H, 37):
                    r, g, b = rgba[4 * i:4 * i + 3]
                    wrong = max(wrong, abs(16 + 219 / 255 * (.2126 * r + .7152 * g + .0722 * b) - luma[i]))
                self.assertLess(wrong, 1.6)

    def test_options(self):
        ink = ("--path", "ink")
        (self.root / "wrong.json").write_text('{"materials":[{"index":0,"lihgt":"#ffffff"}]}')
        (self.root / "far.json").write_text('{"materials":[{"index":9999,"light":"#ffffff"}]}')
        (self.root / "object.json").write_text('{"materials":{"index":0}}')
        (self.root / "good.json").write_text('{"materials":[]}')
        for flags, reason in (
                ((*ink, "--ink", "lien=1"), "Unknown --ink control lien"),
                ((*ink, "--ink", "line"), "Expected KEY=VALUE"),
                ((*ink, "--ink", "line=-1"), "must be in [0, 100]"),
                ((*ink, "--spp", 9), "--spp has no meaning with --path ink"),
                ((*ink, "--shutter", 3), "--shutter has no meaning with --path ink"),
                ((*ink, "--ink-style", "wrong.json"), "lihgt"),
                ((*ink, "--ink-style", "far.json"), "index"),
                ((*ink, "--ink-style", "none.json"), "Cannot open ink styles"),
                ((*ink, "--ink-style", "object.json"), "must be a list"),
                ((*ink, "--local-stack"), "--local-stack has no meaning with --path ink"),
                ((*ink, "--ink-style", "good.json", "--stats-json", "good.json", "--force"), "also an input"),
                (("--ink", "line=1"), "--ink requires --path ink")):
            with self.subTest(flags=flags):
                run = sp.run([EXE, "render", "--width", "64", "--height", "36", "--out", "x.png", *map(str, flags)],
                             cwd=self.root, capture_output=True, text=True, timeout=60)
                self.assertEqual(run.returncode, 1)
                self.assertIn(reason, run.stderr)
        self.assertFalse((self.root / "x.png").exists())
        # The help text and the manual list the same controls.
        text = self.cli("--help").decode()
        listing = text[text.index("--ink KEY=N"):text.index("--ink-style")]
        manual = (ROOT / "docs" / "ink.md").read_text(encoding="utf-8")
        controls = manual[manual.index("## Controls"):manual.index("## Colours")]
        table = re.findall(r"^\| `([a-z]+)` \| ([\d.]+) \|", controls, re.M)
        self.assertEqual(len(table), 12)
        for key, default in table:
            self.assertRegex(listing, rf"\b{key}\b")
        # The defaults in the manual are the defaults of the program.
        written = ",".join(f"{key}={default}" for key, default in table)
        self.assertTrue(self.render("--scene", "kite") == self.render("--scene", "kite", "--ink", written))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[2:]])
