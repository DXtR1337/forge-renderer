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

    def test_a_blush_lies_on_skin(self):
        cheek = (.05, -.15, 1.19)

        def shot(name, *places):
            def change(j):
                ob = next(o for o in j["chwile"][20]["ob"] if o["id"] == "lamplighter")
                self.head = ob["glowa"]
                ob["twarz"][ob["twarz_film"]]["rumien"] = places
            return self.render(self.variant(name, change), 40)
        pale, warm = shot("pale"), shot("warm", [*cheek, .03, .9])
        h = self.head
        spot = self.project([record.dot(cheek, h[4 * i:4 * i + 3]) + h[4 * i + 3] for i in range(3)])
        (r, g, b), (r1, g1, b1) = self.pixel(pale, *spot), self.pixel(warm, *spot)
        self.assertLess(g1, .9 * g)
        self.assertLess(b1, .9 * b)
        self.assertLess(abs(r1 - r), 9)
        coat = self.project((.06, -.13, .78))
        self.assertEqual(self.pixel(warm, *coat), self.pixel(pale, *coat))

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

    def test_a_steady_shot_changes_over_three_drawings(self):
        def shot(name, steady, light=False, **later):  # frame 42 begins a drawing, and there the limits change
            def change(j):
                for scene in j["sceny"]:
                    scene.update(spokoj=steady)
                j["sceny"].append(dict(j["sceny"][0], **later))
                j["tory"]["h"]["scena"] = [int(f >= 42) for f in j["tory"]["h"]["klatki"]]
                for each in j["swiatla"] if light else ():
                    each.update(kier=[-.98, -.2, 0], prog=.6)
            return self.variant(name, change)

        def frames(shot):
            video, size = self.render(shot, 40, "--frames", 8, "--ink", "grain=0,boil=0"), 4 * W * H
            return [video[i:i + size] for i in range(0, len(video), size)]

        def apart(a, b):
            return sum(abs(p - q) > 24 for p, q in zip(a[1::4], b[1::4]))
        for what, light, limit in (("strokes", False, dict(min_kreska=1e6)), ("patches", True, dict(wyspa=100))):
            with self.subTest(what):
                kept, going = (frames(shot(f"{what}-{n}", 1, light, **k)) for n, k in (("kept", {}), ("going", limit)))
                gone = frames(shot(f"{what}-gone", 0, light, **limit))
                hard = frames(shot(f"{what}-hard", 0, light))
                change = [apart(a, b) for a, b in zip(kept, going)]
                whole = apart(hard[2], gone[2])
                self.assertGreater(whole, 40)
                self.assertEqual(change[:2], [0, 0])
                # A drawing is held for two frames, and so is the presence of what goes.
                self.assertLess(change[2], .8 * whole)
                self.assertLess(change[2], min(change[4], change[6]))
                self.assertGreater(change[6], .8 * whole)
                self.assertLess(abs(change[3] - change[2]), .25 * whole)

    def test_a_stroke_keeps_some_of_its_width(self):
        def ink(name, **scene):  # dark pixels of the drawing with the least ink, of the three the pen repeats
            seen = self.render(self.variant(name, lambda j: [s.update(scene) for s in j["sceny"]]), 36, "--frames", 6,
                               "--ink", "grain=0")
            size = 4 * W * H
            return min(sum(v < 60 for v in seen[i + 1:i + size:4]) for i in range(0, len(seen), 2 * size))
        free = ink("free")
        self.assertGreater(ink("floor", kreska_min=.9), free)
        self.assertGreater(ink("steady", spokoj=1), free)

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

    def test_what_is_not_known_is_listed_without_drawing(self):
        def add(j):
            j["prace"].append(dict(faza="napost", op="rainbow.f", param={}))
            j["listy"][0].append(2)
        for shot, names in ((self.variant("listed", add), b"0\tnapost rainbow.f"), (self.shot, b"")):
            text, block = shot.read_text("utf-8").encode(), shot.with_suffix(".bin").read_bytes()
            piece = b"FRP1" + record.struct.pack("<IQ", len(text), len(block)) + text + bytes(-len(text) % 16) + block
            p = sp.run([EXE, "render", "--record", "-", "--home", str(shot.parents[1]), "--path", "ink", "--unknown"],
                       input=piece, capture_output=True, timeout=600)
            self.assertEqual((p.returncode, p.stdout.strip()), (0, names))

    def numbers(self, shot, **tables):
        """Append tables to the block of a shot: name = (type, shape, bytes)."""
        info, block = json.loads(shot.read_text("utf-8")), bytearray(shot.with_suffix(".bin").read_bytes())
        for name, (kind, shape, values) in tables.items():
            block += bytes(-len(block) % 16)
            info["spis"][name] = [len(block), kind, shape]
            block += values
        shot.write_text(json.dumps(info), "utf-8")
        shot.with_suffix(".bin").write_bytes(block)

    def room(self, name, works, ground=lambda x, y: 255):
        """The shot with a table in front of her, and on it a red box in the light of one lamp."""
        x0, x1, y0, y1, z0, z1 = .42, .58, -.50, -.38, .80, .92
        lamp = (.2, -1.6, 1.6, 4, 1, 1, 1, 1.2, *[0] * 16)

        def change(j):
            table = dict(next(c for c in j["kulisy"] if c["id"] == "snow"), O=[0, -.6, .8], B=[-.9, .9, -.6, .5])
            j["kulisy"].append(table)
            j["miejsca"][0]["strony"][0]["kulisy"].append(len(j["kulisy"]) - 1)
            light = dict(lampy="lamps", otoczenie=[.35, .35, .4], wnetrze=None, ramie=.8, mgla=None)
            known = dict(
                box=("bryly", dict(siatki=["box"], M="places", kreska=[.05, .04, .08], gr=.004, ziarno=0, duch=0,
                                   mgla=None, lampy="lamps")),
                light=("swiatla", light),
                mirror=("odbicie", dict(light, poziom=.8, odbite=[], poswiaty=[], niebo=[.02, .03, .05], bryly=1,
                                        blask=0, warstwy=[dict(ile=.9, smuga=2, mapa="ground")])),
                sky=("niebo", dict(obraz="sky")))
            for w in works:
                j["prace"].append(dict(faza="tlo", op=known[w][0], param=known[w][1]))
                j["listy"][0].append(len(j["prace"]) - 1)
            j["mapy"] = [["ground", -1, -2, .02]]
        shot = self.variant(name, change)
        faces = []  # corners, their normals, colour, stroke
        corner = [(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)]
        for a, b, c, d in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            n = record.unit(record.cross(record.add(corner[b], corner[a], -1), record.add(corner[c], corner[a], -1)))
            flat = [v / sum(map(abs, n)) for v in n]
            if flat[2] < 0:
                flat[:2] = [(1 - abs(flat[1 - i])) * (1 if flat[i] >= 0 else -1) for i in (0, 1)]
            normal = record.struct.pack("<2h", *(round(32767 * v) for v in flat[:2]))
            for t in ((a, b, c), (a, c, d)):
                faces.append(record.struct.pack("<9f", *(v for q in t for v in corner[q])) + 3 * normal
                             + bytes((214, 30, 24, 0)) + record.struct.pack("<2e", 1, 0))
        sky = record.png(32, 18, 3, bytes((200, 20, 180)) * (32 * 18))
        self.numbers(shot, box=("uint32", [len(faces), 14], b"".join(faces)),
                     places=("float32", [1, 16], record.struct.pack("<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0)),
                     lamps=("float32", [1, 24], record.struct.pack("<24f", *lamp)),
                     ground=("uint8", [100, 100], bytes(ground(-1 + (i + .5) * .02, -2 + (j + .5) * .02)
                                                        for j in range(100) for i in range(100))),
                     sky=("uint8", [len(sky)], sky))
        return shot

    def test_a_floor_shows_the_set_upside_down(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")
        dry = self.render(self.room("dry", ("box", "light")), 40, *plain)
        wet = self.render(self.room("wet", ("box", "light", "mirror")), 40, *plain)
        half = self.render(self.room("half", ("box", "light", "mirror"), lambda x, y: 255 * (x < .49)), 40, *plain)
        middle = self.project((.50, -.50, .86))
        front = self.pixel(dry, *middle)
        self.assertGreater(front[0], 2 * max(front[1:]), "the box is red")
        self.assertEqual(front, self.pixel(wet, *middle))
        left, right = (self.project((x, -.50, .74)) for x in (.44, .57))  # as far below the table as it stands above
        red = [[p[0] - max(p[1:]) for p in (self.pixel(seen, *left), self.pixel(seen, *right))]
               for seen in (dry, wet, half)]
        self.assertGreater(min(red[1]), max(red[0]) + 60, "the box hangs below itself")
        self.assertGreater(red[2][0], red[0][0] + 60)
        self.assertLess(abs(red[2][1] - red[0][1]), 6, "outside of the map the table is dry")

    def test_an_alley_opens_to_a_street(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")

        def seen(name, street=None, *bands):
            shot = self.room(name, ("light",))
            info = json.loads(shot.read_text("utf-8"))
            if street:
                next(w for w in info["prace"] if w["op"] == "swiatla")["param"]["ulica"] = street
            for band in bands:
                info["prace"].append(dict(faza="tlo", op="pas", param=band))
                info["listy"][0].append(len(info["prace"]) - 1)
            shot.write_text(json.dumps(info), "utf-8")
            picture = self.render(shot, 40, *plain)
            return [self.pixel(picture, *self.project((x, -.45, .8))) for x in (-.5, .7)]
        near, far = seen("lamplight")
        alley, street = seen("street", [.0, .4, -5, .1, .1, .9])
        self.assertEqual(near, alley, "the lamps keep the alley")
        self.assertGreater(street[2], 3 * max(street[:2]), "and the street has a colour of its own")
        band = dict(P=[.1, 0, 0], n=[1, 0, 0], jasno=[1, 1, 1], ciemno=[.2, .2, .2], miek=.01, ramie=.99,
                    gdzie=[-5, 5, -5, 5, .7, .9])
        left, right = seen("band", None, band)
        self.assertLess(max(left), .6 * max(near), "a band of light ends here")
        self.assertLess(max(abs(a - b) for a, b in zip(far, right)), 3)
        self.assertEqual([near, far], seen("band above", None, dict(band, gdzie=[-5, 5, -5, 5, 2, 3])))

    def test_a_shifted_frame_moves_the_picture(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")
        shot, right, up = self.room("shifted", ("box", "light", "mirror")), 64, 32

        def shift(shot):
            at = json.loads(shot.read_text("utf-8"))["spis"]["camera"][0] + 60 * 40 + 4 * 13
            block = bytearray(shot.with_suffix(".bin").read_bytes())
            record.struct.pack_into("<2f", block, at, right / H, up / H)
            shot.with_suffix(".bin").write_bytes(block)
            return shot
        before = self.render(shot, 40, *plain)
        after = self.render(shift(shot), 40, *plain)
        far = count = 0
        for y in range(up + 8, H - 8):
            for x in range(8, W - right - 8):
                a, b = 4 * (y * W + x), 4 * ((y - up) * W + x + right)
                far += max(abs(before[a + i] - after[b + i]) for i in range(3)) > 8
                count += 1
        self.assertLess(far / count, .004)
        self.assertIn("shifted frame", self.render(shift(self.variant("shifted light", lambda j: None)), 40, "--spp", 1,
                                                   path="packed", status=1))

    def test_a_lamp_must_not_ask_for_missing_shades(self):
        shot = self.room("shades", ("box", "light"))
        at = json.loads(shot.read_text("utf-8"))["spis"]["lamps"][0]
        block = bytearray(shot.with_suffix(".bin").read_bytes())
        record.struct.pack_into("<f", block, at + 4 * 21, 3)
        shot.with_suffix(".bin").write_bytes(block)
        self.assertIn("shades that are not there", self.render(shot, 40, status=1))

    def test_a_sheet_that_looks_away_loses_a_tie(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")
        shot = self.room("back to back", ("box", "light"))
        info, block = json.loads(shot.read_text("utf-8")), shot.with_suffix(".bin").read_bytes()
        at, _, (count, words) = info["spis"]["box"]
        one = [block[at + 4 * words * i:at + 4 * words * (i + 1)] for i in range(count)]
        # The same box once more, green and turned inside out, drawn after the red one and then before it.
        green = [t[:12] + t[24:36] + t[12:24] + t[36:48] + bytes((24, 200, 40, 0)) + t[52:] for t in one]
        for order, faces in (("after", one + green), ("before", green + one)):
            both = self.room("back to back " + order, ("box", "light"))
            self.numbers(both, box=("uint32", [2 * count, words], b"".join(faces)))
            seen = self.pixel(self.render(both, 40, *plain), *self.project((.50, -.50, .86)))
            self.assertGreater(seen[0], 2 * max(seen[1:]), "the red side looks at the lens, " + order)

    def test_a_lamp_above_the_table(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")
        half = bytes(255 * (x > 7) for _ in range(16) for x in range(16) for _ in range(4))
        lamp = dict(oko=[0, -.6, 2.8], R=[[1, 0, 0], [0, 1, 0], [0, 0, -1]], k=12, srodek=[8, 8], od=[0, 0],
                    caly=[16, 16], maska="cover")

        def table(name, op, **more):
            def change(j):
                j["prace"].append(dict(faza="tlo", op=op, param=dict(lamp, **more)))
                j["listy"][0].append(len(j["prace"]) - 1)
            shot = self.room(name, ("light",))
            info = json.loads(shot.read_text("utf-8"))
            change(info)
            shot.write_text(json.dumps(info), "utf-8")
            self.numbers(shot, cover=("uint8", [16, 16, 4], half),
                         far=("uint16", [16, 16], record.struct.pack("<256H", *[65535] * 256)))
            seen = self.render(shot, 40, *plain)
            return [sum(self.pixel(seen, *self.project((x, -.7, .8)))) for x in (-.6, .6)]

        shade = dict(rosnie=1, ile=.8, barwa=[0, 0, 0], daleko="far")
        seen = self.render(self.room("bare", ("light",)), 40, *plain)
        bare = [sum(self.pixel(seen, *self.project((x, -.7, .8)))) for x in (-.6, .6)]
        near, beyond = table("shade", "cienie", dal=1, **shade), table("beyond", "cienie", dal=3, **shade)
        self.assertEqual(near[0], bare[0])
        self.assertLess(near[1], .5 * bare[1], "what stands before the lamp darkens the table")
        self.assertEqual(beyond, bare, "what stands beyond the table does not")
        slide = table("slide", "rzutnik", ciemno=[.2] * 3, jasno=[1] * 3, zasieg=0, gasnie=0)
        self.assertLess(slide[0], .5 * bare[0])
        self.assertEqual(slide[1], bare[1])
        floor = dict(ciemno=[1] * 3, jasno=[.2] * 3, zasieg=0, gasnie=0)
        there, elsewhere = table("there", "rzutnik", na=.8, **floor), table("elsewhere", "rzutnik", na=.4, **floor)
        self.assertLess(there[1], .5 * bare[1])
        self.assertLess(abs(there[0] - bare[0]), .05 * bare[0])  # bright paint on this floor is held back a little
        self.assertEqual(elsewhere, bare, "this light lies only on a floor of another height")

    def test_a_pool_of_light(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")

        def table(name, shape=None, *numbers, inside=(1, 1, 1)):
            shot = self.room(name, ("light",))
            if shape:
                info = json.loads(shot.read_text("utf-8"))
                info["prace"].append(dict(faza="tlo", op="rozjasnij", param=dict(
                    ksztalt=shape, gdzie=numbers, jasno=inside, ciemno=[.2] * 3, dodaj=[0, 0, 0])))
                info["listy"][0].append(len(info["prace"]) - 1)
                shot.write_text(json.dumps(info), "utf-8")
            seen = self.render(shot, 40, *plain)
            return [sum(self.pixel(seen, *self.project((x, -.7, .8)))) for x in (-.6, .6)]
        bare = table("no pool")
        left = table("pool", "krag", -.6, -.7, .4, .02, 1, 0)
        self.assertLess(abs(left[0] - bare[0]), 4)
        self.assertLess(left[1], .4 * bare[1], "outside of the circle it is dark")
        low = table("pool below", "krag", -.6, -.7, .4, .02, .5, 0)
        self.assertLess(low[0], .4 * bare[0], "the table is higher than this floor")
        self.assertLess(max(abs(a - b) for a, b in zip(bare, table("pool far", "dal", 1e3, .1, 0, 0, 0, 0))), 4)
        self.assertLess(max(table("pool near", "dal", 0, .1, 0, 0, 0, 0)), .4 * max(bare))

    def test_a_label_lies_on_what_she_holds(self):
        def label(name, y, slack=.03):
            def change(j):
                box = next(o for c in j["chwile"] for o in c["ob"] if o["typ"] == "bryla")
                at = box["M"][3:12:4]
                j["kulisy"].append(dict(next(c for c in j["kulisy"] if c["id"] == "snow"), O=[at[0], at[1] + y, at[2]],
                                        U=[1, 0, 0], V=[0, 0, 1], B=[-.3, .3, -.3, .3], ton=[0, 3, 0], tol=slack))
                j["prace"].append(dict(faza="przod", op="naklej.w", param=dict(q=dict(kulisa=len(j["kulisy"]) - 1))))
                j["listy"][0].append(len(j["prace"]) - 1)
                self.held_at = at
            shot = self.variant(name, change)
            picture = self.render(shot, 0, "--ink", "grain=0,boil=0,bloom=0,vignette=0")
            return self.pixel(picture, *self.project(self.held_at, 0))
        before, behind = label("label", -.3), label("label behind", .3)
        self.assertGreater(before[1], 1.5 * max(before[0], before[2]), "the label covers the lantern")
        self.assertLess(behind[1], 1.5 * max(behind[0], behind[2]), "and not from behind")
        sunk = label("label sunk", .3, .7)
        self.assertGreater(sunk[1], 1.5 * max(sunk[0], sunk[2]), "it may sink into what it lies on")

    def test_a_mirror_shows_the_other_side(self):
        plain, wall = ("--ink", "grain=0,boil=0,bloom=0,vignette=0"), 1.1

        def high(j):  # the wall behind her, as high as the glass
            j["kulisy"].append(dict(next(c for c in j["kulisy"] if c["id"] == "wall"), O=[0, wall, .5]))
            j["miejsca"][0]["strony"][0]["kulisy"].append(len(j["kulisy"]) - 1)

        def hall(name, cover, frame=0, nested=False, at=wall, **window):
            def change(j):
                place = json.loads(json.dumps(j["miejsca"][0]))
                side = place["strony"][0]
                side["kulisy"] = [n for n in side["kulisy"] if j["kulisy"][n]["id"] == "snow"]  # no wall in the way
                j["miejsca"].append(place)
                high(j)
                j["prace"].append(dict(faza="napost", op="lustro", param=dict(
                    tor="h.glass", klatka=frame, P=[0, at, 0], n=[0, -1, 0], U=[1, 0, 0], B=[-2, 2, 0, 2.5],
                    maska="cover", barwa=[1, 1, 1], ile=1, luz=.03, **window)))
                j["listy"].append([*j["listy"][0], len(j["prace"]) - 1])
                h, frames = j["tory"]["h"], len(j["tory"]["h"]["klatki"])
                j["tory"]["h.glass"] = dict(h, klatki=[40], chwila=[h["chwila"][40]], kamera="behind", scena=[0],
                                            swiatlo=[0], miejsce=[len(j["miejsca"]) - 1], prace=[int(nested)])
                h["prace"] = [1] * frames
            shot = self.room(name, ("box", "light"))
            info = json.loads(shot.read_text("utf-8"))
            change(info)
            shot.write_text(json.dumps(info), "utf-8")
            place = info["spis"]["camera"][0] + 60 * 40
            c = record.struct.unpack_from("<15f", shot.with_suffix(".bin").read_bytes(), place)
            behind = (c[0], 2 * at - c[1], c[2], -c[3], c[4], -c[5], c[6], -c[7], c[8], c[9], -c[10], c[11], *c[12:])
            self.numbers(shot, behind=("float32", [1, 15], record.struct.pack("<15f", *behind)),
                         cover=("uint8", [4, 4], bytes([cover] * 16)))
            return shot

        shot = self.room("hall", ("box", "light"))
        info = json.loads(shot.read_text("utf-8"))
        high(info)
        shot.write_text(json.dumps(info), "utf-8")
        bare = self.render(shot, 40, *plain)
        self.assertEqual(self.render(hall("covered", 0), 40, *plain), bare, "a glass without a cover is a wall")
        seen = self.render(hall("glass", 255), 40, *plain)
        back = self.project((.50, 2 * wall + .38, .86))
        red = [p[0] - max(p[1:]) for p in (self.pixel(seen, *back), self.pixel(bare, *back))]
        self.assertGreater(red[0], red[1] + 40, "the back of the box shows in the glass")
        front = self.project((.50, -.50, .86))
        self.assertEqual(self.pixel(seen, *front), self.pixel(bare, *front), "what stands before the glass stays")
        self.assertIn("klatka", self.render(hall("glass-late", 255, 1), 40, status=1))
        # A window has no wall behind its glass: that picture stays, and only her figure shows over it.
        window, solid = (self.render(hall(f"window-{n}", 255, at=wall - .3, szyba=n), 40, *plain) for n in (0, 1))
        self.assertEqual(self.pixel(window, *back), self.pixel(bare, *back), "the box is no figure")
        self.assertEqual(self.pixel(window, *front), self.pixel(bare, *front), "what stands before the window stays")
        new = [i for i in range(0, len(bare), 4) if window[i:i + 3] != bare[i:i + 3]]
        self.assertGreater(len(new), W * H // 200, "her back shows in the window")
        self.assertLess(len(new), W * H // 3, "the rest of the window is clear")
        light = [sum(sum(q[i:i + 3]) for i in new) / len(new) for q in (bare, window, solid)]
        self.assertGreater(light[1], light[0] + 5, "a reflection adds its light")
        self.assertGreater(light[1], light[2] + 15, "and may hide what is behind it")
        self.assertIn("a mirror in a mirror", self.render(hall("glass-nested", 255, nested=True), 40, status=1))

    def test_a_near_lamp_shines_from_its_place(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")

        def seen(name, *at):
            def change(j):
                for light in j["swiatla"]:
                    light.update(punkt=at, prog=.55, rzucony=False)
            return self.render(self.variant(name, change), 40, *plain)
        far, near = seen("far", 0, -90, 1.4), seen("near", 0, -.7, 1.4)
        change = [sum(near[i:i + 3]) - sum(far[i:i + 3]) for i in range(0, len(far), 4)]
        darker, lighter = (sum(c * way > 30 for c in change) for way in (-1, 1))
        self.assertGreater(darker, 2000, "her sides turn away from a lamp in front of her")
        self.assertLess(lighter, darker / 4)

    def test_the_sky_may_be_a_picture(self):
        seen = self.pixel(self.render(self.room("sky", ("sky",)), 40), .03, .03)
        self.assertGreater(min(seen[0], seen[2]), seen[1] + 60)

    def test_glass_covers_what_stands_behind_it(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")

        def pane(name, y, breath=(), drop=None, scratch=None):
            work = dict(O=[0, y, 0], U=[1, 0, 0], V=[0, 0, 1], B=[-.6, .6, 1, 2],
                        otwory=[[[-.6, 1], [.6, 1], [.6, 2], [-.6, 2]]], zaparowanie=0, smuga=0, smuga_x=0, sila=1,
                        lustro_kropel=0, skala=1, ton=[1, 1, 1], mgielka=[1, 0, 0], blysk=[1, 1, 1, 1, 1, 1],
                        krople=drop and "drop", slady=None, para=breath, palce=[])
            if scratch:
                work.update(rysa="scratch", rysa_gdzie=scratch, rysa_jasno=1)

            def change(j):
                j["prace"].append(dict(faza="naklejka", op="szyba", param=work))
                j["listy"][0].append(len(j["prace"]) - 1)
            shot = self.variant(name, change)
            if drop:
                self.numbers(shot, drop=("float32", [1, 6], record.struct.pack("<6f", *drop)))
            if scratch:
                self.numbers(shot, scratch=("uint8", [2, 2, 3], bytes((230, 0, 0)) * 4))
            return self.render(shot, 40, *plain)

        clear = self.render(self.shot, 40, *plain)
        self.assertEqual(clear, pane("clean", -.6), "a clean pane changes nothing")
        face, beside = [.05, 1.3, .3, 1], [.45, 1.4, .1, 1]
        for y, name in ((-.6, "before"), (.45, "behind")):
            misted = pane(name, y, [face, beside])
            at, side = self.project((.05, y, 1.3)), self.project((.45, y, 1.4))
            red = [(lambda a, b: a[0] - a[2] - b[0] + b[2])(self.pixel(misted, *q), self.pixel(clear, *q))
                   for q in (at, side)]
            self.assertGreater(red[1], 25, "breath beside her, " + name)
            if y < 0:
                self.assertGreater(abs(red[0]), 25, "breath before her face")
            else:
                self.assertEqual(red[0], 0, "glass behind her does not touch her")
        wet = pane("drop", -.6, drop=(1.05, .6, .03, 0, .5, 0))
        x, y = self.project((.45, -.6, 1.4))
        changed = [i // 4 for i in range(0, len(wet), 4) if wet[i:i + 3] != clear[i:i + 3]]
        self.assertGreater(len(changed), 60)
        for i in changed:
            self.assertLess(abs(i % W - x * W) + abs(i // W - y * H), 40, "a drop stays where it is")
        for y, name in ((-.6, "front"), (.45, "back")):
            at, side = self.project((.05, y, 1.3)), self.project((.45, y, 1.4))
            box = [side[0] - .01, min(at[1], side[1]) - .02, .02, .1]
            ground = pane("scratch-" + name, y, scratch=box)
            here, there = (self.pixel(q, *side) for q in (ground, clear))
            self.assertGreater(min(here), max(80, min(there) + 20), "ground glass is pale, " + name)
            self.assertEqual(self.pixel(ground, box[0] - .02, side[1]), self.pixel(clear, box[0] - .02, side[1]))
        across = pane("scratch-behind-her", .45, scratch=[at[0] - .01, at[1] - .02, .02, .04])
        self.assertEqual(self.pixel(across, *at), self.pixel(clear, *at), "a scratch behind her does not touch her")

    def test_a_plain_picture_lies_over_or_behind_her(self):
        plain = ("--ink", "grain=0,boil=0,bloom=0,vignette=0")
        across, down = self.project((.02, -.13, .78))
        clear = self.render(self.shot, 40, *plain)
        for behind in (0, 1):
            def change(j):
                j["prace"].append(dict(faza="naklejka", op="nakladka", param=dict(
                    rozmiar=[W, H], gdzie="where", kafle="tiles", tyl=behind)))
                j["listy"][0].append(len(j["prace"]) - 1)
            shot = self.variant(f"sheet{behind}", change)
            tiles = [(int(across * W) // 32, int(down * H) // 32), (0, 0)]
            self.numbers(shot, where=("uint16", [2, 2], record.struct.pack("<4H", *(v for t in tiles for v in t))),
                         tiles=("uint8", [2, 32 * 32 * 4], bytes((0, 128, 0, 128)) * (2 * 32 * 32)))
            seen = self.render(shot, 40, *plain)
            corner = self.pixel(seen, .02, .03)
            self.assertGreater(corner[1], max(corner[0], corner[2]) + 60)
            coat = self.pixel(seen, across, down), self.pixel(clear, across, down)
            if behind:
                self.assertEqual(*coat)
            else:
                self.assertGreater(coat[0][1], coat[1][1] + 40)

    def test_a_film_comes_through_a_pipe(self):
        # The recording engine sends a shot in pieces while it still works on the next ones.
        shot = self.room("pipe", ("box", "light", "mirror"))
        info, block = json.loads(shot.read_text("utf-8")), shot.with_suffix(".bin").read_bytes()
        for name, box in json.loads((shot.parents[1] / "plotna.json").read_text("utf-8")).items():
            (shot.parents[1] / "plotna" / f"{name}.json").write_text(json.dumps(box), "utf-8")  # one by one, as they dry
        first, usual = info["spis"]["camera"][0], self.render(shot, 36, "--frames", 6)

        def piece(start, end):
            j = json.loads(json.dumps(info))
            j["spis"]["camera"] = [first + 60 * start, "float32", [end - start, 15]]
            track = j["tory"]["h"]
            j["tory"]["h"] = {n: v[start:end] if isinstance(v, list) else v for n, v in track.items()}
            text = json.dumps(j).encode()
            return (b"FRP1" + record.struct.pack("<IQ", len(text), len(block)) + text + bytes(-len(text) % 16) + block)

        def film(stream, *args):
            return sp.run([EXE, "render", "--record", "-", "--home", str(shot.parents[1]), "--path", "ink", "--frames",
                           "6", "--width", str(W), "--height", str(H), "--out", "-", *args], input=stream,
                          capture_output=True, timeout=600)
        for lean in ((), ("--lean",)):
            with self.subTest(lean=lean):
                p = film(piece(36, 40) + piece(40, 42), *lean)
                self.assertEqual(p.returncode, 0, p.stderr.decode(errors="replace")[-600:])
                self.assertEqual(len(p.stdout), len(usual))
                # A piece knows only its own frames, so it may pick another size for a painting.
                self.assertLessEqual(max(abs(a - b) for a, b in zip(p.stdout, usual)), 2)
        torn = film(piece(36, 40) + piece(40, 42)[:-100])
        self.assertNotEqual(torn.returncode, 0)
        self.assertIn("ends inside of a piece", torn.stderr.decode(errors="replace"))

    def test_pieces_of_two_shots_take_turns(self):
        # Strokes leave a steady shot over three drawings, also when another shot comes in between.
        def change(j):
            for scene in j["sceny"]:
                scene.update(spokoj=1)
            j["sceny"].append(dict(j["sceny"][0], min_kreska=1e6))
            j["tory"]["h"]["scena"] = [int(f >= 38) for f in j["tory"]["h"]["klatki"]]
        shot = self.variant("turns", change)
        for name, box in json.loads((shot.parents[1] / "plotna.json").read_text("utf-8")).items():
            (shot.parents[1] / "plotna" / f"{name}.json").write_text(json.dumps(box), "utf-8")
        info, block = json.loads(shot.read_text("utf-8")), shot.with_suffix(".bin").read_bytes()
        first = info["spis"]["camera"][0]

        def piece(start, end, name):
            j = json.loads(json.dumps(info))
            j.update(ujecie=name)
            j["spis"]["camera"] = [first + 60 * start, "float32", [end - start, 15]]
            j["tory"]["h"] = {n: v[start:end] if isinstance(v, list) else v for n, v in j["tory"]["h"].items()}
            text = json.dumps(j).encode()
            return b"FRP1" + record.struct.pack("<IQ", len(text), len(block)) + text + bytes(-len(text) % 16) + block

        def film(count, *pieces):
            p = sp.run([EXE, "render", "--record", "-", "--home", str(shot.parents[1]), "--path", "ink", "--frames",
                        str(count), "--width", str(W), "--height", str(H), "--out", "-", "--ink", "grain=0,boil=0"],
                       input=b"".join(pieces), capture_output=True, timeout=600)
            self.assertEqual(p.returncode, 0, p.stderr.decode(errors="replace")[-600:])
            return [p.stdout[i:i + 4 * W * H] for i in range(0, len(p.stdout), 4 * W * H)]

        def apart(a, b):
            return sum(abs(p - q) > 6 for p, q in zip(a[1::4], b[1::4]))
        whole = film(4, piece(36, 40, "one"))
        turns = film(6, piece(36, 38, "one"), piece(36, 38, "two"), piece(38, 40, "one"))
        self.assertGreater(apart(film(1, piece(38, 39, "one"))[0], whole[2]), 40)
        self.assertEqual([apart(a, b) for a, b in zip(turns[:2] + turns[4:], whole)], [0] * 4)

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
