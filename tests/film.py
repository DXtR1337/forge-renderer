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


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
