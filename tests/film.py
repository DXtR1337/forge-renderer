#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plan jobs without opening a GL context. Test short real cuts on GPU-enabled builds."""
import copy
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess as sp
import sys
import tempfile
import unittest
import wave
import zlib

EXE = Path(sys.argv[1]).resolve()
GPU = "--gpu" in sys.argv[2:]
ROOT = Path(__file__).resolve().parents[1]



class Film(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="tmp-forge-film-")
        self.addCleanup(d.cleanup)
        self.cwd = Path(d.name)
        self.shot = {"id": "ring", "scene": "meridian", "seconds": 2, "orbit": [0, 60]}
        self.film = {"size": [96, 54], "spp": 3, "fps": 12, "shots": [self.shot]}

    def call(self, doc, *args, action="plan", code=0):
        data = (doc if isinstance(doc, str) else json.dumps(doc)).encode()
        p = sp.run([EXE, action, "-", *map(str, args)], input=data, capture_output=True,
                   cwd=self.cwd, timeout=180)
        self.assertEqual(p.returncode, code, (p.stdout, p.stderr))
        self.assertEqual(len(p.stdout.splitlines()), 1)
        result = json.loads(p.stdout)
        self.assertEqual(result["ok"], code == 0)
        if code:
            self.assertTrue(result["error"])
        return result

    def test_surface_tracking(self):
        # The foreground card crosses the moving patch in frame 1 only.
        sys.path.insert(0, str(ROOT / "examples"))
        import scene
        def quad(depth, left, right, mat):
            return ([(left,depth,-.2),(right,depth,-.2),
                     (right,depth,.2),(left,depth,.2)], (0,-1,0), mat)
        rows = [(0.,0.,0.,0.)] * 144
        rows[:4] = [(0,0,0,36),(1,0,0,2),(0,0,1,0),(0,1,0,0)]
        camera = b"".join(scene.floats(*row) for row in rows)
        base = (scene.integers(0x46534c41,0,0,0,0,0,0,2) +
                scene.material((1,0,0)) + scene.material((0,1,0)) +
                scene.mesh([quad(1,.1,.3,0)]))
        data = b"".join(camera+scene.mesh([quad(2,x-.17,x+.17,1)]) for x in (0.,.4,.8))
        file = self.cwd / "track.forge"
        file.write_bytes(base+data)
        shot = {"id":"pin","scene":file.name,"frames":3,"path":"film",
                "macro":[.5,.52], "at":[[.4,.25],[.64,.8]], "roll":[-12,31]}
        plan = dict(size=[800,450],fps=60,shutter=5,shots=[shot])
        m = self.call(plan,action="scout")
        self.assertLess(m["aim_px"],.01)
        self.assertEqual(m["macro"]["pin"],dict(checked=3,first_hidden=1,hidden=1,
                                               scale=3,surface="moving"))
        # A drawing is held for two frames, and so is the point the camera follows.
        ink = self.call(dict(plan,shots=[dict(shot,path="ink")]),action="scout")
        self.assertLess(ink["aim_px"],.01)
        self.assertEqual(ink["macro"]["pin"]["surface"],"moving")
        # Selecting the fixed card produces a different anchor. Source-frame
        # coordinates survive trimming, reversed playback and cache planning.
        still = dict(shot,macro=[.7,.5,2])
        fixed = self.call(dict(plan,shots=[still]),action="scout")
        self.assertEqual(fixed["macro"]["pin"]["surface"],"fixed")
        rev = dict(shot,id="again",reverse=True,trim=[1,3])
        self.assertEqual(self.call(dict(plan,shots=[shot,rev]))["reuse"],2)
        rev["macro"]=[.5,.52,6]
        self.assertEqual(self.call(dict(plan,shots=[shot,rev]))["reuse"],0)
        for macro in ([],[1,2],[.6],[.5,.5,0],[.5,.5,2,3],[.03,.22],False):
            self.call(dict(shot,macro=macro),code=1)
        self.call(dict(shot,track=0),code=1)
        file.write_bytes(base+data+camera+scene.mesh([]))
        failure = self.call(dict(shot,frames=4),action="scout",code=1)
        self.assertIn("triangle",str(failure))

    def test_budget(self):
        q = self.call(self.shot)
        self.assertEqual((q["frames"], q["samples"]), (120, 120 * 1920 * 1080 * 24))
        self.assertEqual(q["ranges"], {"ring": [[0, 120]]})
        for action in ("plan", "film", "preview"):
            r = self.call(self.shot, "--max-samples", 0, action=action, code=2)
            self.assertEqual(r["error"], "over_budget")
        self.assertEqual(list(self.cwd.iterdir()), [])
        self.assertEqual(self.call(self.shot, "--range", "100:120")["ranges"], {"ring": [[100, 120]]})
        self.assertEqual(self.call(self.shot, "--draft")["size"], "512x288")
        self.assertEqual(self.call(self.film, "--max-samples", 24 * 96 * 54 * 3)["frames"], 24)

    def test_json(self):
        for text in ('{"orbit":2,"orbit":3}', '{"seconds":true}', '{"start":0.1.1}', '{"speed":-}',
                     '{"id":"\\ud800"}', '{"shots":[1]}', '{"seconds":1e309}', '{"sppe":1}', '[]', '{}x',
                     '{"scene":"../escape.obj"}', '{"scene":"demo.obj\\u0000.json"}', '['*40+']'*40):
            self.call(text, code=1)
        row = self.call('{"id":"a\\ud83c\\udfac\\u00df","frames":2}')
        self.assertEqual(list(row["ranges"]), ["a🎬ß"])
        self.assertEqual(self.call('{"id":"Łódź","seconds":1.5}')["frames"], 90)

    def test_edit_list(self):
        other = dict(self.shot, id="B")
        self.film["shots"].append(other)
        self.assertEqual(self.call(self.film)["reuse"], 24)
        self.assertEqual(self.call(self.film, "--only", "B")["new"], 24)
        other.update(light={"to": 0.1, "last": 6})
        self.assertEqual(self.call(self.film)["ranges"]["B"], [[18, 24]])
        # Links between clip clocks are explicit. Reordering has no effect on a shot's cost.
        self.film["shots"].reverse()
        self.assertEqual(self.call(self.film)["ranges"]["ring"], [[18, 24]])
        other.update(light={"to": 1, "last": 6})
        self.assertEqual(self.call(self.film)["new"], 24)
        for key, value in (("id", "ring"), ("ease", "wrong"), ("seconds", 0), ("lamp", 6),
                           ("light", {"to": 1, "last": 25}), ("orbit", [1]), ("zoom", -1)):
            saved = copy.deepcopy(self.film)
            saved["shots"][0][key] = value
            self.call(saved, code=1)

    def test_aperture(self):
        shot = dict(scene="chronometer", track="core", id="watch", frames=8, fstop=4)
        other = dict(shot, id="change", fstop={"from": 4, "to": 8, "last": 2})
        work = self.call(dict(shots=[shot, other], shutter=3, path="film"))
        self.assertEqual(work["ranges"]["change"], [[6, 8]])
        self.assertEqual(work["new"], 10)
        self.assertEqual(self.call(dict(shot, fstop=[2, 8]))["new"], 8)
        for invalid in [0, -1, 150, [4, -5]]:
            self.call(dict(shot, fstop=invalid), code=1)

    def test_off_center_tracking(self):
        for size in ([3840,2160], [1080,1920], [1280,1280]):
            shots = [dict(id="arc", frames=8, track="core", at=[[.1,.05],[.8,.7]],
                          roll=[-45,135], zoom=[1.6,.6], orbit=[90,-40]),
                     dict(id="reverse", scene="eclipse", frames=9, trim=[1,8], reverse=True,
                          track="beacon", at={"to":[.67,.33],"last":5}),
                     dict(id="point", frames=4, track=[0,0,1.2], at=[0,1], orbit=[-100,100])]
            data = self.call(dict(size=size, shots=shots), action="scout")
            self.assertEqual(data["views"],19)
            self.assertLess(data["aim_px"],.01)
        a = dict(self.shot, track="core")
        b = dict(a, id="B", at=[.5,.5])
        self.assertEqual(self.call({"shots":[a,b]})["new"],120)
        b.update(at={"to":[.3,.5],"last":12})
        self.assertEqual(self.call({"shots":[a,b]})["ranges"]["B"],[[108,120]])
        for bad in ([1.2,.1], [1], [1,2,3], [[.2,.1],1], {"from":[1,1]}, {"to":[.4,-1]}, "center"):
            self.call(dict(a,at=bad), code=1)
        self.call(dict(self.shot,at=[.3,.5]), code=1)

    def test_trim(self):
        other = dict(self.shot,id="replay",trim=[16,24],reverse=True)
        self.film["shots"].append(other)
        r = self.call(self.film)
        self.assertEqual((r["frames"],r["reuse"]),(32,8))
        r = self.call(self.film,"--range","0:28")
        self.assertEqual((r["new"],r["reuse"]),(24,4))
        for bad in ([2,1], [1,1], [-1,24], [0,25], [0.5,2], 3, []):
            other["trim"] = bad
            self.call(self.film,code=1)
        other.update(trim=[0,24],reverse=1)
        self.call(self.film,code=1)

    def test_inputs(self):
        shutil.copyfile(ROOT / "examples/beacon.obj", self.cwd / "źródło.obj")
        self.call({"scene": "źródło.obj"})
        raw = sp.check_output([EXE, "export", "--scene", "meridian", "--frames", "2", "--out", "-"],
                              cwd=self.cwd, timeout=40)
        path = self.cwd / "two.forge"
        path.write_bytes(raw)
        clip = {"scene": "two.forge", "frames": 2}
        self.call(clip)
        self.call(dict(clip, frames=3), code=1)
        path.write_bytes(raw[:-1])
        self.call(clip, code=1)

    def test_drawn_shots(self):
        lit = dict(id="lit", scene="keeper", frames=6)
        shot = dict(id="kite", scene="kite", frames=8, path="ink")
        film = dict(fps=24, size=[320, 180], ink=dict(line=1.2), shots=[lit, shot])
        plan = self.call(film)
        self.assertEqual((plan["new"], plan["drawn_frames"]), (14, 8))
        same = self.call(dict(film, shots=[shot, dict(shot, id="b", ink=dict(line=1.2))]))
        self.assertEqual(same["reuse"], 8)
        # Whatever changes a picture asks for new frames.
        (self.cwd / "palette.json").write_text('{"materials":[{"index":0,"light":"#ff0000"}]}')
        (self.cwd / "other.json").write_text('{"materials":[{"index":0,"light":"#00ff00"}]}')
        looks = [{}, dict(ink=dict(line=2)), dict(ink=dict(hold=3)), dict(ink=dict(hold=3, line=2)),
                 dict(ink_style="palette.json"), dict(ink_style="other.json"), dict(path="film"), dict(zoom=1.1)]
        shots = [{**shot, "id": str(i), **look} for i, look in enumerate(looks)]
        shots[6].pop("ink", None)
        self.assertEqual(self.call(dict(film, shots=shots))["reuse"], 0)
        self.assertEqual(self.call(dict(film, path="ink", shots=[dict(lit)]))["drawn_frames"], 6)
        self.assertEqual(self.call(dict(film, shots=[shot]), action="scout")["views"], 8)
        # The camera follows the lantern of the drawing on screen, not of the frame.
        swing = dict(lit, path="ink", ink=dict(hold=5), track=0, at=[.3, .4], start=1)
        self.assertLess(self.call(dict(film, shots=[swing]), action="scout")["aim_px"], .01)
        example = sp.run([EXE, "plan", ROOT / "examples" / "lit-and-drawn.json"], cwd=self.cwd, capture_output=True,
                         timeout=60)
        self.assertEqual(json.loads(example.stdout)["drawn_frames"], 120, example.stderr)
        for bad in (dict(scene="eclipse"), dict(path="packed", ink=dict(line=2)), dict(ink=dict(ink=1)),
                    dict(ink=dict(hold=1.5)), dict(ink=dict(line="2")), dict(ink={}), dict(ink="line=2"),
                    dict(ink={"line=1,hold": 2}), dict(ev=1), dict(fstop=2), dict(ink_style="missing.json")):
            with self.subTest(bad):
                self.call(dict(film, shots=[{**shot, **bad}]), code=1)

    @unittest.skipUnless(GPU, "GL")
    def test_drawn_and_lit(self):
        # Each panel of the sheet has the bytes of the same frame from forge render. A clip is asked for whole
        # poses, a built-in scene for the mesh of every drawing. The cut between a lit and a drawn shot, a trim and
        # a replay leave the drawing of a source frame alone.
        w, h = 160, 90
        clip = ["--scene", "meridian", "--fps", "24", "--frames", "6"]
        sp.run([EXE, "export", *clip, "--out", "clip.forge"], cwd=self.cwd, check=True, capture_output=True, timeout=60)
        size = ["--width", str(w), "--height", str(h), "--out", "-"]
        def frames(*args):
            raw = sp.check_output([EXE, "render", *clip, *size, *args], cwd=self.cwd, timeout=180, stderr=sp.DEVNULL)
            return [raw[i:i + w * h * 4] for i in range(0, len(raw), w * h * 4)]
        drawn = frames("--path", "ink", "--ink", "hold=3")
        self.assertEqual(len(set(drawn)), 6)
        ink = dict(scene="meridian", path="ink")
        shots = [dict(id="a", scene="meridian", frames=5), dict(ink, id="b", frames=5),
                 dict(ink, id="c", frames=5, scene="clip.forge"),
                 dict(ink, id="d", frames=6, trim=[1, 6], reverse=True)]
        film = dict(fps=24, size=[w, h], spp=3, shutter=3, ink=dict(hold=3), shots=shots)
        sheet = self.call(film, action="preview")
        self.assertEqual(sheet["drawn_frames"], 15)
        data = (self.cwd / sheet["file"]).read_bytes()
        width, height = struct.unpack_from(">II", data, 16)
        self.assertEqual((width, height), (5 * w, 4 * (h + 18)))
        at, packed = 8, b""
        while at < len(data):
            size, kind = struct.unpack_from(">I4s", data, at)
            packed += data[at + 8:at + 8 + size] if kind == b"IDAT" else b""
            at += size + 12
        raw, line = zlib.decompress(packed), len(zlib.decompress(packed)) // height
        self.assertIn(line, (width * 3 + 1, width * 4 + 1))
        deep = (line - 1) // width
        def panel(row, column):
            out = []
            for y in range(h):
                start = (row * (h + 18) + y) * line
                self.assertEqual(raw[start], 0)  # unfiltered
                x = start + 1 + column * w * deep
                out.append(raw[x:x + w * deep])
            return b"".join(out)
        def rgb(picture):
            return picture if deep == 4 else b"".join(picture[i:i + 3] for i in range(0, len(picture), 4))
        for j in range(5):
            with self.subTest(frame=j):
                self.assertTrue(panel(1, j) == rgb(drawn[j]), "a drawn shot after a cut")
                self.assertTrue(panel(2, j) == rgb(drawn[j]), "a drawn clip")
                self.assertTrue(panel(3, j) == rgb(drawn[5 - j]), "a drawn replay")
        self.assertNotEqual(panel(0, 0), panel(1, 0))

    @unittest.skipUnless(GPU, "GL")
    def test_preview(self):
        a = self.call(self.film, action="preview")
        self.assertEqual(a["picks"]["ring"], [0, 6, 12, 17, 23])
        self.assertEqual(a["new"], 5)
        image = (self.cwd / a["file"]).read_bytes()
        self.assertEqual(struct.unpack_from(">II", image, 16), (480, 72))
        b = self.call(self.film, "--max-samples", 0, action="preview")
        self.assertEqual(b["reuse"], 5)
        self.assertNotEqual(b["file"], a["file"])
        self.assertEqual(image, (self.cwd / b["file"]).read_bytes())
        self.call(self.film, "--out", a["file"], action="preview", code=1)
        for f in (self.cwd / ".forge-cache").glob("*.ffa"):
            with f.open("r+b") as output:
                output.seek(-1, 2)
                tail = output.read(1)
                output.seek(-1, 2)
                output.write(bytes([tail[0] ^ 1]))
            break
        c = self.call(self.film, "--max-samples", 0, action="preview", code=2)
        self.assertEqual(c["new"], 1)
        d = self.call(self.film, action="preview")
        self.assertEqual(d["new"], 1)
        self.assertEqual(image, (self.cwd / d["file"]).read_bytes())

    @unittest.skipUnless(GPU and shutil.which("ffmpeg") and shutil.which("ffprobe"), "GL + FFmpeg")
    def test_recut(self):
        def video(obj, *args):
            data = self.call(obj, *args, action="film")
            path = self.cwd / data["file"]
            meta = json.loads(sp.check_output(["ffprobe", "-v", "error", "-show_streams", "-of", "json", path]))
            stream = meta["streams"][0]
            self.assertEqual(int(stream["nb_frames"]), data["frames"])
            self.assertEqual(stream["avg_frame_rate"], "12/1")
            raw = sp.check_output(["ffmpeg", "-v", "error", "-i", path, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"])
            k = 96*54*3
            self.assertEqual(len(raw), data["frames"]*k)
            return data, [hashlib.sha256(raw[j:j+k]).digest() for j in range(0, len(raw), k)]

        self.shot.update(frames=6)
        self.shot.pop("seconds")
        original, a = video(self.film)
        self.assertEqual(original["new"], 6)
        self.assertEqual(len(set(a)), 6)
        self.shot["ev"] = {"to": -2, "last": 2}
        changed, b = video(self.film)
        self.assertEqual((changed["new"], changed["reuse"]), (2, 4))
        self.assertEqual(a[:4], b[:4])
        self.assertNotEqual(a[-1], b[-1])
        other = dict(self.shot, id="close")
        del other["ev"]
        self.film["shots"].insert(0, other)
        reordered, c = video(self.film, "--max-samples", 0)
        self.assertEqual(reordered["new"], 0)
        self.assertEqual(c, a+b)
        self.shot.update(trim=[1,6],reverse=True)
        trimmed, d = video(self.film, "--max-samples", 0)
        self.assertEqual(trimmed["reuse"],11)
        self.assertEqual(d, a+b[1:6][::-1])
        segment, e = video(self.film, "--range","7:10","--max-samples",0)
        self.assertEqual(e,d[7:10])
        # Audio starts on the selected timeline frame. The first 0.5 s of this
        # soundtrack is silent and the final quarter-second is padded by Forge.
        with wave.open(str(self.cwd/"mix.wav"),"wb") as track:
            track.setparams((1,2,48000,0,"NONE",""))
            track.writeframes(bytes(48000)+struct.pack("<4h",10000,0,-10000,0)*3000)
        mixed, m = video(self.film, "--audio","mix.wav","--only","ring","--max-samples",0)
        self.assertEqual(m,d[6:])
        name = self.cwd / mixed["file"]
        meta = sp.check_output(["ffprobe","-v","error","-select_streams","a",
                                "-show_entries","stream=duration","-of","csv=p=0",name])
        self.assertAlmostEqual(float(meta.strip()),5/12,delta=.002)
        sound = sp.check_output(["ffmpeg","-v","error","-i",name,"-vn","-f","s16le","-"])
        self.assertGreater(max(struct.unpack_from("<4000h",sound,4000)),5000)
        self.assertLess(max(map(abs,struct.unpack_from("<4000h",sound,30000))),100)
        # Rebuild the shortened, reversed shot independently to check the clock and seed.
        direct = dict(self.film,shots=[self.shot])
        (self.cwd/".forge-cache").rename(self.cwd/"first-cache")
        fresh, m = video(direct)
        self.assertEqual(fresh["new"],5)
        self.assertEqual(m,d[6:])
        # Repeated frame indices with different tracks must use the right shot
        # on every shutter sample, even across a cut to another scene.
        (self.cwd/".forge-cache").rename(self.cwd/"second-cache")
        flash = dict(id="flash", scene="eclipse", frames=2, track="core", at=[.33,.5])
        merged, ticks = video(dict(self.film, shots=[other,flash,self.shot]))
        self.assertEqual(merged["new"], 10)  # Six base frames, two cutaways and two new exposures.
        self.assertEqual(ticks[:6],a)
        self.assertEqual(ticks[-5:],m)
        self.assertNotEqual(ticks[6],ticks[7])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
