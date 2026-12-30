#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check that --record draws and traces the shot of examples/record.py, and says no to what it cannot read."""
import hashlib
import json
import shutil
import subprocess as sp
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(ROOT / "examples"))
import record  # noqa: E402

W, H = 640, 360


class Record(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="tmp-forge-record-")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.root = Path(cls.temporary.name)
        cls.shot = record.write(cls.root / "night")
        cls.drawn = cls.render(cls.shot, 40)

    @classmethod
    def run_forge(cls, *args):
        return sp.run([EXE, *map(str, args)], capture_output=True, timeout=600)

    @classmethod
    def render(cls, shot, frame, *args, path="ink", size=(W, H), status=0):
        p = cls.run_forge("render", "--record", shot, "--path", path, "--start", frame, "--width", size[0], "--height",
                          size[1], "--out", "-", *args)
        assert p.returncode == status, p.stderr.decode(errors="replace")[-1500:]
        return p.stderr.decode(errors="replace") if status else p.stdout

    def variant(self, name, change):
        """The same shot with its description changed. The numbers stay as they are."""
        folder = self.root / name
        shutil.copytree(self.root / "night", folder)
        shot = folder / "ujecia" / "lamplighter.json"
        info = json.loads(shot.read_text("utf-8"))
        change(info)
        shot.write_text(json.dumps(info), "utf-8")
        return shot

    def pixel(self, picture, x, y, size=(W, H)):
        at = 4 * (int(y * size[1]) * size[0] + int(x * size[0]))
        return tuple(picture[at:at + 3])

    def project(self, point, frame=40):
        """Where the camera of the record sees a point, in 0..1 from the top left."""
        info = json.loads(self.shot.read_text("utf-8"))
        at = info["spis"]["camera"][0]
        c = record.struct.unpack_from("<15f", self.shot.with_suffix(".bin").read_bytes(), at + 60 * frame)
        way = record.add(point, c[:3], -1)
        x, y, z = (record.dot(way, c[i:i + 3]) for i in (3, 6, 9))
        half = record.math.tan(record.math.radians(c[12]) / 2) * z
        return .5 + x / half / 2 * H / W, .5 - y / half / 2

    def held(self):
        info = json.loads(self.shot.read_text("utf-8"))
        return next(o for o in info["chwile"][20]["ob"] if o["id"] == "lantern")["M"]

    def test_things_stand_where_the_record_says(self):
        m = self.held()
        glass = self.pixel(self.drawn, *self.project((m[3] + m[2] * -.17 + .02, m[7] - .05, m[11] - .17)))
        self.assertGreater(min(glass[:2]), 180, "the glass of the lantern shines")
        self.assertGreater(glass[0], glass[2] + 40)
        coat = self.pixel(self.drawn, *self.project((.06, -.13, .78)))
        self.assertGreater(coat[2], coat[0] + 15, "the coat is blue")
        # Light behind her moves into her face when the lantern is up, and the drawing has flat tones.
        colours = {}
        for i in range(0, len(self.drawn), 4):
            c = tuple(v >> 3 for v in self.drawn[i:i + 3])
            colours[c] = colours.get(c, 0) + 1
        self.assertGreater(max(colours.values()), .02 * W * H)

    def test_bones_shapes_and_face_move(self):
        def change(a, b, box):
            x0, x1, y0, y1 = (int(v * s) for v, s in zip(box, (W, W, H, H)))
            return sum(max(abs(a[4 * (y * W + x) + c] - b[4 * (y * W + x) + c]) for c in range(3)) > 24
                       for y in range(y0, y1) for x in range(x0, x1)) / ((x1 - x0) * (y1 - y0))
        first, plain = self.render(self.shot, 0), ("--ink", "grain=0,boil=0")
        self.assertGreater(change(first, self.drawn, (.1, .6, .1, .9)), .10, "the arm lifts the lantern")
        # Shapes on top of the bones: without their factors the hair hangs still.
        still = self.variant("still", lambda j: j["spis"].update({
            "lamplighter.wsp_ksztalt": j["spis"]["lamplighter.wsp_normalne"][:2] + [[24, 2]]}))
        self.assertIn("no zone of shapes", self.render(still, 40, status=1))
        # The face is a map: with the eyes closed the iris is gone.
        x, y = self.project((-.066, -.17, 1.243), 14)
        box = (x - .05, x + .10, y - .09, y + .06)
        self.assertGreater(change(self.render(self.shot, 14, *plain), self.render(self.shot, 20, *plain), box), .03)

    def test_a_drawing_is_held_and_repeats(self):
        plain = ("--ink", "grain=0,boil=0")
        self.assertEqual(self.render(self.shot, 40, *plain), self.render(self.shot, 40, *plain))
        # Two frames of one drawing under a moving camera differ, but only a little.
        video = self.render(self.shot, 40, "--frames", 2, *plain)
        a, b = video[:4 * W * H], video[4 * W * H:]
        self.assertNotEqual(a, b)
        self.assertLess(sum(abs(p - q) > 40 for p, q in zip(a[::4], b[::4])), .03 * W * H)
        self.assertEqual(a, self.render(self.shot, 40, *plain), "a frame does not depend on the one before it")

    def test_a_frame_does_not_depend_on_the_piece(self):
        # Several computers share a film. Frame 41 is the second one of a held drawing, so a piece that starts there
        # has never seen its first frame. The pen and the paper stay on: they too have to come out the same.
        moments = json.loads(self.shot.read_text("utf-8"))["tory"]["h"]["chwila"]
        self.assertEqual(moments[40], moments[41], "both frames show one drawing")
        for path, flags in (("ink", ()), ("packed", ("--spp", 2))):
            size = 4 * W * H
            alone = self.render(self.shot, 41, *flags, path=path)
            for start, count in ((40, 2), (37, 5), (41, 3)):
                with self.subTest(path=path, start=start, count=count):
                    piece = self.render(self.shot, start, "--frames", count, *flags, path=path)
                    self.assertEqual(len(piece), count * size)
                    self.assertTrue(piece[(41 - start) * size:(42 - start) * size] == alone)

    def test_the_same_shot_is_traced(self):
        traced = self.render(self.shot, 40, "--spp", 8, path="packed")
        self.assertEqual(len(traced), 4 * W * H)
        m = self.held()
        glass = self.pixel(traced, *self.project((m[3] + m[2] * -.17 + .02, m[7] - .05, m[11] - .17)))
        self.assertGreater(min(glass[:2]), 150)
        # Both ways show the same figure in the same place: their coarse pictures go together.
        def coarse(picture):
            out = []
            for y in range(0, H, 20):
                for x in range(0, W, 20):
                    out.append(sum(picture[4 * ((y + j) * W + x + i) + 1]
                                   for j in range(0, 20, 4) for i in range(0, 20, 4)) / 25)
            return out
        a, b = coarse(self.drawn), coarse(traced)
        ma, mb = sum(a) / len(a), sum(b) / len(b)
        both = sum((x - ma) * (y - mb) for x, y in zip(a, b))
        self.assertGreater(both / (sum((x - ma) ** 2 for x in a) * sum((y - mb) ** 2 for y in b)) ** .5, .75)

    def test_the_inner_side_of_lips_stays_lit(self):
        # Pressed lips show the side that lay on the teeth. Its normals point along the face, here to the top, and
        # the light must not follow them: the patch was five times darker than the skin around it.
        shot = self.variant("lips", lambda j: None)
        actors = shot.parents[1] / "aktorzy"
        table = json.loads((actors / "lamplighter.json").read_text("utf-8"))["spis"]
        numbers = (actors / "lamplighter.bin").read_bytes()
        shapes = json.loads((actors / "lamplighter-example.baza.json").read_text("utf-8"))["spis"]
        normals = actors / "lamplighter-example.baza.bin"
        changed, turned = bytearray(normals.read_bytes()), set()
        for i in range(table["spoczynek"][2][0]):
            x, y, z = record.struct.unpack_from("<3f", numbers, table["spoczynek"][0] + 12 * i)
            if abs(x) < .06 and y < -.10 and 1.12 < z < 1.20:
                turned.add(record.struct.unpack_from("<I", numbers, table["spaw"][0] + 4 * i)[0])
        self.assertGreater(len(turned), 8)
        for w in turned:
            record.struct.pack_into("<3f", changed, shapes["normalne_srednia"][0] + 16 * w, 0, 0, 1)
        normals.write_bytes(changed)
        x, y = (int(v * s) for v, s in zip(self.project((0, -.155, 1.16)), (W, H)))

        def light(source):
            seen = self.render(source, 40, "--spp", 64, path="packed")
            return sum(seen[4 * ((y + j) * W + x + i) + 1] for j in range(-5, 6) for i in range(-6, 7)) / 143
        plain = light(self.shot)
        self.assertGreater(plain, 40)
        self.assertLess(abs(light(shot) - plain), .1 * plain)

    def test_paint_that_came_later(self):
        # A file next to the shot adds what the camera saw in frame 41 to a drawing that frame 40 shares.
        def bend(j):
            for m in j["chwile"]:
                next(o for o in m["ob"] if o["id"] == "lamplighter")["stan"] = dict(lokiec=1)
        shot = self.variant("later", bend)
        self.assertIn("lamplighter.stan.lokiec", self.render(shot, 41, status=1))
        info, block = json.loads(shot.read_text("utf-8")), shot.with_suffix(".bin").read_bytes()
        c = record.struct.unpack_from("<15f", block, info["spis"]["camera"][0] + 60 * 41)
        eye, right, up, ahead = (c[i:i + 3] for i in (0, 3, 6, 9))
        coat = (.06, -.13, .78)
        depth = record.dot(record.add(coat, eye, -1), ahead)
        x, y = (int(v * s) for v, s in zip(self.project(coat, 41), (W, H)))
        texels = bytearray(b"\0\0\0\xff" * (W * H))  # seen and left alone
        name = record.NAMES.index("szalik") + 1
        for v in range(y - 12, y + 13):
            for u in range(x - 12, x + 13):
                texels[4 * (v * W + u):4 * (v * W + u) + 4] = bytes((name, 0, 0, 127))
        f = H / 2 / record.math.tan(record.math.radians(c[12]) / 2)
        rows = [record.add([v * f for v in right], ahead, W / 2), record.add([-v * f for v in up], ahead, H / 2), ahead]
        picture = record.png(W, H, 4, texels)
        entry = dict(zastepuje=["lokiec"], widoki=[dict(uklad="swiat", L=[dict(
            nazwa="film", mapa="later", w=W, h=H, P=[v for q in rows for v in (*q, -record.dot(q, eye))],
            zs=depth, r2=2., oczy=[])])])

        def save(source):
            head = json.dumps(dict(format="widoki-postaci/1", ujecie="lamplighter", zrodlo=source,
                                   spis={"later": [0, "uint8", [len(picture)]]},
                                   tory=dict(h={"41": dict(lamplighter=entry)}))).encode()
            shot.with_suffix(".widoki").write_bytes(record.struct.pack("<I", len(head)) + head
                                                    + bytes(-(len(head) + 4) % 16) + picture)
        digest = dict(json=hashlib.sha256(shot.read_bytes()).hexdigest(), bin=hashlib.sha256(block).hexdigest())
        save(digest)
        painted = self.render(shot, 41)
        place = (x / W, y / H)
        patch, plain = self.pixel(painted, *place), self.pixel(self.render(self.shot, 41), *place)
        self.assertGreater(plain[2], plain[0] + 15)
        self.assertGreater(patch[0], patch[2] + 60)
        away = [i for i in range(0, 4 * W * H, 4) if abs(i // 4 % W - x) > 24 or abs(i // 4 // W - y) > 24]
        # The rest of the frame stays. A bright patch may glow, but not so that anybody would see it.
        untouched = self.render(self.shot, 41)
        seen = sum(max(abs(painted[i + c] - untouched[i + c]) for c in range(3)) > 4 for i in away)
        self.assertLess(seen, .0002 * W * H)
        self.assertIn("lamplighter.stan.lokiec", self.render(shot, 40, status=1))
        save(dict(digest, json="0" * 64))
        self.assertIn("another recording", self.render(shot, 41, status=1))

    def test_short_strokes_are_dropped(self):
        def least(value):
            return lambda j: [scene.update(min_kreska=value) for scene in j["sceny"]]
        plain = ("--ink", "grain=0,boil=0")
        every = self.render(self.variant("every", least(0)), 40, *plain)
        some = self.render(self.shot, 40, *plain)
        none = self.render(self.variant("none", least(1e6)), 40, *plain)

        def lost(a, b):  # pixels that are lighter and darker in b
            d = [b[i + 1] - a[i + 1] for i in range(0, len(a), 4)]
            return sum(v > 24 for v in d), sum(v < -24 for v in d)
        # Without a limit no picture loses a stroke, and with a huge one all strokes inside a field go.
        lighter, darker = lost(every, none)
        self.assertGreater(lighter, 40)
        self.assertLess(darker, .1 * lighter)
        self.assertLessEqual(lost(every, some)[0], lighter)
        self.assertGreater(lost(some, none)[0], .5 * lighter, "the long ones stay")

    def test_half_light_and_half_shade_become_one(self):
        def side(j):  # light from her left, and a border that runs down the middle of the coat
            for light in j["swiatla"]:
                light.update(kier=[-.98, -.2, 0], prog=.6)
        shot = self.variant("side", side)
        info, numbers = json.loads(shot.read_text("utf-8")), shot.with_suffix(".bin").read_bytes()
        at = info["spis"]["tony.figure"][0] + 9 * record.NR["plaszcz"]
        light, shade = numbers[at:at + 3], numbers[at + 3:at + 6]

        def count(patch):
            seen = self.render(shot, 40, "--ink", f"patch={patch},grain=0,bloom=0,vignette=0,boil=0")
            pixels = [seen[i:i + 3] for i in range(0, len(seen), 4)]
            return [sum(max(abs(a - b) for a, b in zip(p, c)) < 4 for p in pixels) for c in (light, shade)]
        self.assertGreater(min(count(0)), 3000)
        # Both halves are now smaller than the smallest patch. The light one goes, and shade is all there is:
        # judged at the same time they would only trade places.
        lit, shaded = count(100)
        self.assertLess(lit, 50)
        self.assertGreater(shaded, 12000)

    def test_a_track_without_a_list_of_its_own_hides_the_usual_triangles(self):
        for ends in ({}, {"v": "hidden"}, {"h": "hidden"}):
            with self.subTest(ends=ends):
                def change(j):
                    for m in j["chwile"]:
                        m["ob"][0]["konce"] = ends
                self.assertEqual(self.render(self.variant(f"ends{''.join(ends)}", change), 40), self.drawn)

    def test_what_is_not_known_has_a_name(self):
        def add(j):
            j["prace"].append(dict(faza="napost", op="rainbow.f", param={}))
            j["listy"][0].append(2)
        strange = self.variant("strange", add)
        said = self.render(strange, 40, status=1)
        self.assertIn("napost rainbow.f", said)
        self.assertIn("--partial", said)
        p = self.run_forge("render", "--record", strange, "--path", "ink", "--start", 40, "--width", W, "--height", H,
                           "--out", "-", "--partial")
        self.assertEqual(p.returncode, 0)
        self.assertIn("napost rainbow.f", p.stderr.decode())
        self.assertEqual(p.stdout, self.drawn)

    def test_damaged_records_are_refused(self):
        for name, change, words in (
                ("version", lambda j: j.update(wersja=9), "version 2"),
                ("outside", lambda j: j["spis"]["camera"].__setitem__(0, 1 << 28), "outside"),
                ("kind", lambda j: j["spis"]["camera"].__setitem__(1, "int8"), "float32"),
                ("path", lambda j: j["chwile"][20]["ob"][0].update(aktor="../lamplighter"), "file name"),
                ("moment", lambda j: j["tory"]["h"]["chwila"].__setitem__(40, 99), "no entry 99")):
            with self.subTest(name=name):
                self.assertIn(words, self.render(self.variant(name, change), 40, status=1))
        torn = self.variant("torn", lambda j: None)
        torn.parents[1].joinpath("plotna", "hills.png").write_bytes(b"\x89PNG and nothing else")
        self.assertIn("Cannot decode hills", self.render(torn, 40, status=1))
        self.assertIn("frames 0 to 47", self.render(self.shot, 48, status=1))
        self.assertIn("no track v", self.render(self.shot, 0, "--track", "v", status=1))
        p = self.run_forge("render", "--record", self.shot, "--scene", "kite", "--out", "-")
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("scene source", p.stderr.decode())


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1] + sys.argv[2:], verbosity=2)
