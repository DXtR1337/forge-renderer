#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Cross-check hybrid visibility, light invalidation and selective film reuse."""
import json
from pathlib import Path
import struct
import subprocess as sp
import sys
import tempfile
import unittest

EXE = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "examples"))
import scene  # noqa: E402

W, H = 97, 55


def plate(y, l, r, mat, bottom=-2., top=2.):
    return ([(l, y, bottom), (r, y, bottom), (r, y, top), (l, y, top)], (0,-1,0), mat)


def flats():
    # A skewed, but legal, imported camera. One face behind the camera,
    # one stationary foreground card, a moving nearer card and a backdrop.
    buf = scene.integers(0x46534C41, 0, 0, 0, 0, 0, 0, 3)
    for rgb in [(1,0,0), (0,1,0), (0,0,1)]:
        buf += scene.material((0,0,0), kind=1, emission=rgb)
    buf += scene.mesh([plate(-1,-10,10,2), plate(6,-6,6,0), plate(3,-.93,.19,1,-.28,.38)])
    rows = [(0.,0.,0.,0.)] * 144
    rows[:4] = [(0.,0.,0.,36), (1.,0.,0.,3), (.006,0.,1.,0.), (0.,1.,.005,0.)]
    rows[7] = (.86,1.1,1.,0.)
    return buf + b"".join(scene.floats(*row) for row in rows) + scene.mesh([plate(2,-.12,.66,2,-.41,.03)])


class Hybrid(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="tmp-forge-hybrid-")
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)

    def cli(self, *args, data=b"", status=0):
        proc = sp.run([EXE,*map(str,args)], cwd=self.root, input=data, capture_output=True, timeout=160)
        self.assertEqual(proc.returncode, status, (args,proc.stderr.decode(errors="replace")[-1500:]))
        return proc.stdout

    def render(self, *args, data=b"", path="hybrid"):
        return self.cli("render","--width",W,"--height",H,"--path",path,"--audit","--out","-",
                        *args, data=data)

    def test_primary(self):
        args = ("--input","-", "--spp",1, "--filter","off")
        for mode in ("packed","hybrid"):
            self.render(*args, "--sums",mode+".f32",path=mode,data=flats())
        first = (self.root/"packed.f32").read_bytes()
        other = (self.root/"hybrid.f32").read_bytes()
        colors = {(1.,0.,0.),(0.,1.,0.),(0.,0.,1.)}
        for blob in (first,other):
            self.assertEqual(len(blob), W*H*16)
            pixels = [v[:3] for v in struct.iter_unpack("<4f", blob)]
            self.assertEqual(set(pixels), colors)
            self.assertEqual(pixels[(H//2)*W+W//2], (0.,0.,1.))
        # The card edges avoid pixel centres. This catches flipped rows,
        # missing dynamic faces and incorrect depth within or between draws.
        self.assertTrue(first == other, "primary visibility disagrees with ray tracing")
        self.cli("render","--path","hybrid","--negative","bad.fneg","--discard", status=1)
        self.assertFalse((self.root/"bad.fneg").exists())

    def test_resume(self):
        args = ("--spp",5, "--shutter",5, "--sequence", "--refit")
        pair = self.render(*args, "--frames",2, "--start",95, "--upload","ring", "--flush","phase",
                           "--rows",16, "--sums","pair.f32", "--stats-json","diagnosis.json","--count-rays")
        self.assertEqual(len(pair), 2*W*H*4)
        self.assertNotEqual(pair[:W*H*4], pair[W*H*4:])
        stats = json.loads((self.root/"diagnosis.json").read_text())
        self.assertTrue(stats["complete"])
        self.assertEqual([r["field_bakes"] for r in stats["frames"]], [1,0])
        for r in stats["frames"]:
            self.assertEqual((r["raster_passes"], r["rays"]["primary"], r["batch"]), (5,0,1))
            self.assertEqual(r["field_paths"],r["field_bakes"]*12*12*8*128)
            self.assertGreater(r["rays"]["continuation"],0)
            self.assertGreater(r["rays"]["shadow"],0)
        single = self.render(*args, "--start",96, "--sums","single.f32")
        self.assertTrue(single == pair[W*H*4:], "resume changed developed pixels")
        self.assertTrue((self.root/"single.f32").read_bytes() == (self.root/"pair-000096.f32").read_bytes(),
                        "resume changed linear pixels")

    def test_film_exposure(self):
        # A discontinuous seek cannot inherit the last exposure of a shot.
        args = ("--fps",60,"--spp",5,"--shutter",5,"--sequence","--refit")
        pair = self.render(*args, "--frames",2, "--start",238, "--upload","ring",
                           "--flush","phase","--rows",16, "--sums","pair.f32",
                           "--stats-json","movie.json","--count-rays", path="film")
        check = self.render(*args, "--frames",1, "--start",239, "--sums","one.f32", path="film")
        self.assertTrue(check == pair[W*H*4:], "film path depends on the preceding exposure")
        self.assertTrue((self.root/"one.f32").read_bytes() == (self.root/"pair-000239.f32").read_bytes(),
                        "film seek changed linear sums")
        stats = json.loads((self.root/"movie.json").read_text())
        self.assertEqual(stats["path"], "film")
        for r in stats["frames"]:
            self.assertEqual((r["raster_passes"], r["rays"]["primary"]), (5,0))
            self.assertGreater(r["rays"]["continuation"],0)
        # A glass card and alpha mask, with actual camera updates from a stream.
        clip = scene.assets() + b"".join(scene.pose(j/60) for j in range(6))
        data = self.render("--input","-", "--frames",2,"--fps",60,
                           "--spp",3,"--shutter",3, data=clip, path="film")
        self.assertEqual(len(data), W*H*4*2)
        self.assertNotEqual(data[:W*H*4], data[W*H*4:])

    def test_light(self):
        # Card with a cutout, glass and a moving emitter. The third frame
        # changes a lamp, the fourth changes just the post exposure.
        src = scene.assets()
        poses = []
        for j in range(4):
            pose = bytearray(scene.pose(j/12))
            if j >= 2:
                struct.pack_into("<f",pose,17*16 + 12, 72.)
            if j == 3:
                struct.pack_into("<f",pose,7*16 + 8, .75)
            poses.append(pose)
        args = ("--input","-", "--spp",2)
        frames = self.render(*args, "--frames",4, "--stats-json","light.json", data=src+b"".join(poses))
        meta = json.loads((self.root/"light.json").read_text())
        self.assertEqual([r["field_bakes"] for r in meta["frames"]], [1,0,1,0])
        target = self.render(*args, "--start",2, data=src+poses[2])
        self.assertTrue(frames[W*H*8:W*H*12] == target, "stale field after relight")

    def test_motion_and_glass(self):
        # The moving shutter is off camera. Only its shadow crosses the
        # centre of a white receiver. All three positions lie on the same
        # mesh, so updating only camera-visible moving triangles would fail.
        def base(kind):
            head = scene.integers(0x46534c41,0,0,0,0,0,0,2)
            return (head+scene.material((.85,.85,.85),rough=.7)
                    +scene.material((.04,.08,.08),kind=kind)
                    +scene.mesh([plate(4.,-4.,4.,0,-3.,3.)]))
        def pose(x):
            rows = [(0.,0.,0.,0.)]*144
            rows[:4] = [(0,0,0,36),(1,0,0,4),(0,0,1,0),(0,1,0,0)]
            rows[7] = (0.,1.,0.,0.)
            rows[8] = (0.,1.,1.,0.)
            rows[16:18] = [(4.,0.,0.,0.),(1.,1.,1.,45.)]
            objects = [] if x is None else [plate(2.,x-.37,x+.37,1,-1.,1.)]
            return b"".join(scene.floats(*r) for r in rows) + scene.mesh(objects)
        pos = (2., .9, 3.2)
        def run(tag, seq, kind=0, shutter=1, mode="film"):
            data = base(kind)+b"".join(pose(x) for x in seq)
            args = ("--input","-", "--spp",shutter, "--shutter",shutter, "--frames",len(seq)//shutter,
                    "--filter","off", "--sums",tag+".f32", "--stats-json",tag+".json")
            self.render(*args, path=mode, data=data)
            files = sorted(self.root.glob(tag+"*.f32"))
            self.assertEqual(len(files),len(seq)//shutter)
            meta=json.loads((self.root/(tag+".json")).read_text())["frames"]
            samples = [struct.unpack_from("<3f",f.read_bytes(),(W*H//2)*16) for f in files]
            return [tuple(v/shutter for v in pix) for pix in samples], meta, files
        for mode in ("film","hybrid-a","hybrid-b"):
            k = mode.replace("-","")
            values, trace, frames = run(k+"seq",pos+(None,2.),mode=mode)
            dark, lit = values[0][1],values[1][1]
            self.assertGreater(lit,dark+.08,values)
            self.assertEqual(frames[0].read_bytes(), frames[-1].read_bytes())
            self.assertGreater(trace[0]["map_faces"],trace[1]["map_faces"])
            _, _, single = run(k+"single",(.9,),mode=mode)
            self.assertEqual(single[0].read_bytes(), frames[1].read_bytes())
            mixed, meta, _ = run(k+"mixed",pos,shutter=3,mode=mode)
            self.assertGreater(mixed[0][1], dark+.35*(lit-dark))
            self.assertLess(mixed[0][1], lit-.10*(lit-dark))
            panes, meta, _ = run(k+"pane",(2.,),kind=7,mode=mode)
            self.assertEqual(meta[0]["map_faces"],0)
            self.assertGreater(panes[0][1],dark+.24*(lit-dark))
            self.assertGreater(panes[0][1],panes[0][0]*1.3)

    def test_cache(self):
        def preview(a,b,limit):
            project = {"size":[64,36], "spp":3, "shots":[{"id":"a","path":a,"frames":1},
                                                           {"id":"b","path":b,"frames":1}]}
            return json.loads(self.cli("preview","-","--max-samples",limit,data=json.dumps(project).encode()))
        first = preview("packed","hybrid", 2*320*180*3)
        self.assertEqual((first["new"],first["hybrid_frames"]), (2,1))
        second = preview("hybrid","packed", 0)
        self.assertEqual((second["reuse"],second["samples"]), (2,0))
        self.assertNotEqual((self.root / first["file"]).read_bytes(), (self.root / second["file"]).read_bytes())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
