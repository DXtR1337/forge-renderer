#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Drive the actual stdio process, with isolated state and a zero-sample budget."""

import base64
import hashlib
import json
import struct
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import unittest

EXE = Path(sys.argv[1]).resolve()
GPU = "--gpu" in sys.argv[2:]
SCENE = {"shots": [{"id": "ring", "seconds": 2}, {"id": "gate", "scene": "eclipse", "frames": 6}]}


def initialize():
    return [{"jsonrpc":"2.0", "id":"a", "method":"initialize", "params":{
        "protocolVersion":"2025-11-25", "capabilities":{}, "clientInfo":{"name":"check", "version":"1"}}},
            {"jsonrpc":"2.0", "method":"notifications/initialized"}]


def call(num, args):
    return {"jsonrpc": "2.0", "id": num, "method": "tools/call",
            "params": {"name": "forge_film", "arguments": args}}


class Protocol(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="tmp-forge-agent-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def send(self, *items, mode="agent", budget=0):
        payload = "".join((entry if isinstance(entry, str) else json.dumps(entry))+"\n" for entry in items)
        task = sp.run([EXE, mode, "--root", self.root, "--max-samples", str(budget)], input=payload.encode(),
                      capture_output=True, timeout=100)
        self.assertEqual(task.returncode, 0, task.stderr)
        return list(map(json.loads, task.stdout.splitlines()))

    def test_fast_film_budget(self):
        doc = {"size":[320,180], "shutter":5, "path":"film",
               "shots":[{"id":"a", "frames":4},{"id":"b", "frames":3, "path":"packed"}]}
        a,b,c = self.send({"project":doc},{"edit":{"id":"b","path":"film"}},
                          {"project":dict(doc,spp=10)})
        self.assertEqual((a["hybrid_frames"],a["samples"]), (4,320*180*(4*5+3*24)))
        # The second shot now repeats three existing frames of the same view.
        self.assertEqual((b["hybrid_frames"],b["reuse"],b["samples"]), (7,3,320*180*4*5))
        self.assertEqual(c["samples"],320*180*7*10)

    def test_hybrid_budget(self):
        project = {"size": [96,54], "path":"hybrid", "shots":[{"id":"a","frames":3},
                                                             {"id":"b","frames":3,"path":"packed"}]}
        a,b,c,d,e,f,g = self.send({"project":project}, {"edit":{"id":"b","path":None}},
                               {"edit":{"id":"a","path":"invalid"}}, {"action":"show"},
                               {"action":"undo"}, {"project":dict(project, spp=15, shutter=5)},
                               {"project":{"frames":2, "path":"hybrid"}})
        self.assertEqual((a["hybrid_frames"], a["new"], a["samples"]), (3,6,3*96*54*(6+24)))
        self.assertEqual((b["hybrid_frames"], b["reuse"], b["samples"]), (6,3,3*96*54*6))
        self.assertFalse(c["ok"])
        self.assertNotIn("path", d["project"]["shots"][1])
        self.assertEqual(e["samples"], a["samples"])
        self.assertEqual(f["samples"], 6*96*54*15)
        self.assertEqual(g["samples"], 2*1920*1080*6)

    def test_edit(self):
        r = self.send({"project": SCENE}, {"action":"preview"}, {"action":"film"},
                      {"edit":{"id":"ring","light":{"to":3,"last":12}}, "only":"ring"},
                      {"edit":{"id":"ring","typo":1}}, {"action":"show"},
                      {"action":"undo"}, {"action":"show"}, {"action":"undo"}, {"action":"save"},
                      {"order":["gate","ring"]}, {"action":"save"}, {"action":"show"},
                      {"edit":{"id":"ring","zoom":[0,1]}}, {"action":"show"},
                      {"order":["gate","gate"]}, {"project":"movie.json"})
        self.assertEqual(r[0]["frames"], 126)
        for i in [1,2]:
            self.assertEqual(r[i]["error"], "over_budget")
        self.assertEqual(r[3]["frames"], 120)
        self.assertFalse(r[4]["ok"])
        self.assertEqual(r[5]["project"]["shots"][0]["light"]["last"], 12)
        self.assertEqual(r[7]["project"], SCENE)
        self.assertFalse(r[8]["ok"])
        self.assertNotEqual(r[9]["file"], r[11]["file"])
        self.assertEqual(json.loads((self.root / r[9]["file"]).read_text()), SCENE)
        self.assertEqual(r[12]["project"]["shots"][0]["id"], "gate")
        self.assertFalse(r[13]["ok"])
        self.assertEqual(r[14], r[12])
        self.assertFalse(r[15]["ok"])
        self.assertEqual(r[16], r[0])
        self.assertEqual(len(list(self.root.iterdir())), 2)

    def test_replay(self):
        first = {"id":"dial","seconds":2,"orbit":[0,80],"light":{"to":0.2,"last":12}}
        copy = {"from":"dial","id":"back","trim":[108,120],"reverse":True}
        a,b,c,d,e,f,g,h,i = self.send({"add":first}, {"add":copy}, {"action":"show"},
                                        {"drop":"missing"}, {"action":"show"},
                                        {"drop":"dial"}, {"action":"show"},
                                        {"drop":"back"}, {"action":"undo"})
        self.assertEqual(a["frames"],120)
        self.assertEqual([b["new"],b["reuse"]],[120,12])
        self.assertEqual(c["project"]["shots"][1],dict(first,id="back",trim=[108,120],reverse=True))
        self.assertFalse(d["ok"])
        self.assertEqual(e,c)
        self.assertEqual(f["frames"],12)
        self.assertEqual(g["project"]["shots"],[c["project"]["shots"][1]])
        self.assertFalse(h["ok"])
        self.assertEqual(i,b)
        single = self.send({"project":first}, {"add":copy,"order":["back","dial"]}, {"action":"show"})
        self.assertEqual(single[2]["project"]["shots"],list(reversed(c["project"]["shots"])))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_variants(self):
        shot = {"id":"detail","frames":48}
        req = {"try":[{},{"zoom":1.2},{"zoom":1.2}]}
        p, q, show, f, *failed = self.send({"project":shot}, req, {"action":"show"},
            dict(req,frame=40), {"pick":2}, {"try":[{}]}, {"try":[{}]*7},
            {"try":[{},{"id":"other"}]}, dict(req,frame=48), dict(req,action="film"),
            dict(req,only="missing"), {"project":SCENE,"try":[{},{}]})
        self.assertTrue(p["ok"])
        self.assertEqual(q["error"],"over_budget")
        self.assertEqual((q["choices"],q["frame"],q["reuse"]),(3,23,1))
        self.assertEqual(q["samples"],2*320*180*3)
        self.assertEqual(f["frame"],40)
        self.assertEqual(show["project"],shot)
        self.assertTrue(all(not r["ok"] for r in failed))
        self.assertEqual(list(self.root.iterdir()),[])

    @unittest.skipUnless(GPU,"GL")
    def test_variant_selection(self):
        shot = {"size":[96,54],"shots":[{"id":"arc","frames":10,"track":"core"},
                                       {"id":"next","scene":"eclipse"}]}
        req = {"try":[{},{"at":[.33,.5]},{"roll":-9},{"roll":-9},{"orbit":25},{"ev":1}],
               "only":"arc","frame":8}
        r = self.send(*initialize(), call(1,{"project":shot}),call(2,req),
                      call(3,{"action":"show"}),call(4,req),call(5,{"pick":7}),call(6,{"pick":2}),
                      call(7,{"action":"show"}),call(8,{"pick":3}),call(9,{"action":"undo"}),
                      call(10,{"action":"show"}), mode="mcp", budget=5*96*54*3)
        def value(i):
            return json.loads(r[i]["result"]["content"][0]["text"])
        first = value(2)
        self.assertEqual((first["choices"],first["new"],first["remaining"]),(6,5,0))
        encoded = r[2]["result"]["content"][1]["data"]
        blob = base64.b64decode(encoded, validate=True)
        self.assertEqual(struct.unpack_from(">II",blob,16),(288,144))
        self.assertEqual(value(3)["project"],shot)
        self.assertEqual(value(4)["reuse"],6)
        self.assertEqual(encoded,r[4]["result"]["content"][1]["data"])
        self.assertFalse(value(5)["ok"])
        self.assertTrue(value(6)["ok"])
        self.assertEqual(value(7)["project"]["shots"][0]["at"],[.33,.5])
        self.assertFalse(value(8)["ok"])
        self.assertTrue(value(9)["ok"])
        self.assertEqual(value(10)["project"],shot)

    def test_compare_plan(self):
        req = {"action":"compare","edit":{"id":"ring","light":{"to":.12,"last":12}}}
        a,b,c,d,e,f = self.send({"project":SCENE},req,{"action":"show"},
                                 dict(req,edit={"id":"ring","light":1}),
                                 dict(req,edit={"id":"ring","seconds":3}),
                                 {"action":"compare"})
        self.assertEqual(b["error"],"over_budget")
        self.assertEqual(b["changed"],12)
        self.assertEqual(b["picks"],{"before":[108,113,119],"after":[108,113,119]})
        self.assertEqual(b["samples"],6*320*180*3)
        self.assertEqual(c["project"],SCENE)
        self.assertTrue(d["ok"])
        self.assertEqual((d["changed"],d["samples"]),(0,0))
        self.assertFalse(e["ok"] or f["ok"])
        self.assertEqual(list(self.root.iterdir()),[])

    @unittest.skipUnless(GPU,"GL")
    def test_compare_image(self):
        shot = {"frames":12,"light":{"to":3,"last":4}}
        new = {"light":{"to":.12,"last":4}}
        r = self.send(*initialize(), call(1,{"action":"compare","project":shot,"edit":new}),
                      call(2,{"action":"undo"}),call(3,{"action":"show"}),
                      call(4,{"action":"compare","edit":new}),mode="mcp",budget=6*320*180*3)
        before, image = r[1]["result"]["content"]
        data = json.loads(before["text"])
        self.assertEqual(data["changed"],4)
        self.assertEqual(data["picks"]["before"],[8,9,11])
        self.assertEqual(data["remaining"],0)
        self.assertEqual(json.loads(r[3]["result"]["content"][0]["text"])["project"],shot)
        second, restored = r[4]["result"]["content"]
        self.assertEqual(json.loads(second["text"])["reuse"],6)
        self.assertEqual(image,restored)
        self.assertEqual(image["type"],"image")

    def test_meter(self):
        path = self.root / "key.fneg"
        header = struct.pack("<8s8I4f2I", b"FGENEG1\n", 2, 1, 6, 3, 10, 60, 1, 2, .5,1,1,0,3,4)
        buf = bytearray(header)
        # Capture order is centre, earlier, later. The first pixel has a fixed
        # component of 1 in every phase. The second pixel has no lamp response.
        total = count = 0
        for n,a,b in [(1,2,1),(3,3,2),(2,0,1)]:
            buf += struct.pack("<If", n, .5)
            total += n*(1+a+b)
            count += n
            for v,w in [(total,count),(n*a,0),(n*b,0),(n, n)]:
                buf += struct.pack("<6f", *([v]*3 + [w]*3))
        buf += b"FGENEND\n"
        path.write_bytes(buf)
        def req(**kw):
            return {"meter":{"file":"key.fneg","box":[0,0,1,1],**kw}}
        a,b,c,d,e,f,g,h = self.send(req(step=0,a=8), req(step=-1,b=2), req(step=1,a=0),
                                      req(), req(step=0,ev=1), req(step=0,ev=-4),
                                      req(box=[1,0,1,1],ev=1),req(step=0,ev=0))
        self.assertEqual((a["base"],a["y"],a["bytes"]),(4,18,96+3*12))
        self.assertEqual((b["base"],b["y"],b["bytes"]),(6,8,96+4*12))
        self.assertEqual((c["base"],c["y"]),(2,2))
        self.assertAlmostEqual(d["base"],26/6,places=5)
        self.assertTrue(e["reachable"])
        self.assertEqual((e["a"],e["b"],e["y"]),(2.6,1.8,8))
        self.assertFalse(f["reachable"] or g["reachable"])
        self.assertEqual((f["y"],g["y"]),(1,1))
        self.assertTrue(h["reachable"])
        for bad in (req(step=2),req(a=-1),req(ev=.5,b=1),req(box=[2,0,1,1]),req(box=[0,0,1]),
                    req(file="../key.fneg"),req(file="key.png"),dict(req(),action="film")):
            self.assertFalse(self.send(bad)[0]["ok"])
        path.write_bytes(buf[:-1])
        self.assertFalse(self.send(req(save=True))[0]["ok"])
        self.assertEqual(list(self.root.iterdir()),[path])
        path.write_bytes(buf)
        (self.root / "grade.json").write_text("keep")
        bad,miss,skip,large = self.send(req(save="yes"), req(step=0,ev=-4,save=True),
                                           req(save=False), req(save=True,a=33))
        self.assertFalse(bad["ok"] or large["ok"] or miss["reachable"])
        self.assertNotIn("file",miss)
        self.assertNotIn("file",skip)
        jobs = [req(save=True,step=0,ev=1), req(save=True,step=-1,a=20),
                req(save=True,step=1,b=1.5), req(save=True,ev=.4)]
        grades = self.send(*jobs)
        self.assertEqual((self.root / "grade.json").read_text(),"keep")
        for i,record in enumerate(grades):
            self.assertEqual(record["file"],f"grade-{i+2}.json")
            self.assertEqual(record["bytes"], len(buf) + 96 + 12*[3,4,4,7][i])
            grade = json.loads((self.root / record["file"]).read_text())
            self.assertEqual(grade["format"],"forge-grade/1")
            self.assertEqual(grade["source"],hashlib.sha256(buf).hexdigest())
            self.assertIsNone(grade["mask"])
            settings = grade["settings"]
            pick = [1,0,2,1][i]
            self.assertEqual(settings["pick"],pick)
            self.assertEqual(settings["shape"],"open" if i == 3 else "single")
            values = settings["values"]
            for layer, gain in enumerate([record["a"],record["b"],1.,1.]):
                actual = values[layer] * 2**values[4]
                self.assertAlmostEqual(actual,gain,places=5)
                for j, samples in enumerate([3,1,2]):
                    weight = actual * 6 / samples if j == pick else 0
                    for channel in range(3):
                        self.assertAlmostEqual(grade["paint"][j][layer][channel],weight)
                        self.assertAlmostEqual(grade["gain"][j][layer][channel],actual if i==3 else weight)
        try:
            import numpy  # noqa: F401
        except ImportError:
            return
        sys.path.insert(0,str(Path(__file__).resolve().parents[1] / "tools"))
        from negative import Negative
        plate = Negative(path)
        for record in grades:
            pixels = plate.develop(json.loads((self.root / record["file"]).read_text()))
            self.assertAlmostEqual(float(pixels[0,0,1]),record["y"],places=5)
            self.assertAlmostEqual(float(pixels[0,1,2]),1.)

    def test_protect(self):
        # Linear means [a+b, b, a, a+b, 1, 0]. The second and third
        # regions constrain one axis each. The fourth is a parallel strip.
        path = self.root / "key.fneg"
        header = struct.pack("<8s8I4f2I", b"FGENEG1\n", 6, 1, 1, 1, 10, 60, 1, 2, .5,1,1,0,3,4)
        buf = bytearray(header + struct.pack("<If",1,.5))
        for plane in [[2,1,1,2,1,0],[1,0,1,1,0,0],[1,1,0,1,0,0],[0]*6]:
            buf += struct.pack("<18f",*[v for v in plane for _ in range(3)])
        path.write_bytes(buf+b"FGENEND\n")
        def req(*pixels,ev=1,**extra):
            return {"meter":dict(file="key.fneg",box=[0,0,1,1],ev=ev,
                                 protect=[[p,0,1,1] for p in pixels],**extra)}
        a,b,c,d,e,f,g,h = self.send(req(1,tolerance=0),req(1,2,save=True),req(3),
            req(4),req(1,ev=-2,tolerance=0),req(1,2,tolerance=0),req(1,ev=0),req(1,1,ev=-.5))
        for r in [a,b,c,d,e,f,g,h]:
            self.assertTrue(r["ok"],r)
        self.assertEqual((a["a"],a["b"],a["held_ev"]),(3,1,[0]))
        self.assertEqual((b["reachable"],b["range_ev"]),(False,[-.05,.05]))
        self.assertEqual(b["held_ev"],[.05,.05])
        self.assertNotIn("file",b)
        self.assertAlmostEqual(c["ev"],.05)
        self.assertEqual((d["a"],d["b"],d["held_ev"]),(2,2,[0]))
        self.assertEqual((e["a"],e["b"],e["ev"]),(0,1,-1))
        self.assertEqual(f["range_ev"],[0,0])
        self.assertTrue(g["reachable"] and h["reachable"])
        self.assertEqual(h["held_ev"],[-.05,-.05])
        self.assertEqual(list(self.root.iterdir()),[path])
        for bad in (req(),req(1,tolerance=-.2),req(5),req(1,2,3,4,0,1,2,3,4),
                    {"meter":{"file":"key.fneg","protect":[[0,0,1,1]]}},
                    {"meter":{"file":"key.fneg","tolerance":.5}}):
            self.assertFalse(self.send(bad)[0]["ok"])

    def test_batch(self):
        ops = [{"edit":{"id":"ring","light":.5}},
               {"add":{"from":"ring","id":"echo","reverse":True,"trim":[10,20]}},
               {"drop":"gate"},{"order":["echo","ring"]}]
        a,b,c,d,e,f,g = self.send({"project":SCENE}, {"batch":ops},
                                   {"batch":[{"drop":"echo"},{"edit":{"id":"ring","speed":400}}]},
                                   {"action":"show"}, {"action":"undo"},
                                   {"batch":[{"action":"film"}]}, {"action":"show"})
        self.assertEqual((b["frames"],b["new"],b["reuse"]),(130,120,10))
        self.assertFalse(c["ok"])
        self.assertEqual([item["id"] for item in d["project"]["shots"]],["echo","ring"])
        self.assertEqual(e,a)
        self.assertFalse(f["ok"])
        self.assertEqual(g["project"],SCENE)
        self.assertEqual(list(self.root.iterdir()),[])

    def test_sandbox(self):
        cases = [{"project": "../test.json"}, {"project": "D:/demo.json"}, {"project":{"scene":"../file.obj"}},
                 {"project":{"scene":"test.png\0invalid"}}, {"root":"x"}, {"project":SCENE, "shader":"other"},
                 {"action":"save"}, '{"x":', '{"a":1,"a":2}', 'x'*1048577]
        outputs = self.send(*cases, {"project":{"frames":1}})
        self.assertEqual(len(outputs), len(cases)+1)
        self.assertTrue(all(not r["ok"] for r in outputs[:-1]))
        self.assertEqual(outputs[-1]["frames"], 1)
        self.assertEqual(list(self.root.iterdir()), [])

    def test_mcp(self):
        r = self.send(call(0, {}), *initialize(), {"jsonrpc":"2.0","method":"tools/list","id":1},
                      {"jsonrpc":"2.0","method":"notifications/cancelled"}, call(2, {"project": SCENE}),
                      call(3, {"action":"preview"}), call(4, {"action":"show"}),
                      {"jsonrpc":"2.0","method":"nonexistent","id":5}, "a",
                      {"jsonrpc":"2.0","method":"ping","id":"z"}, mode="mcp")
        self.assertEqual([x["id"] for x in r], [0, "a", 1, 2, 3, 4, 5, None, "z"])
        self.assertEqual(r[0]["error"]["code"], -32002)
        self.assertEqual(r[1]["result"]["capabilities"], {"tools":{}})
        tools = r[2]["result"]["tools"]
        self.assertEqual([t["name"] for t in tools], ["forge_film"])
        self.assertLess(len(json.dumps(tools)), 1800)
        self.assertEqual(json.loads(sp.check_output([EXE, "agent", "--schema"])), tools[0])
        self.assertFalse(r[3]["result"]["isError"])
        self.assertTrue(r[4]["result"]["isError"])
        self.assertEqual(json.loads(r[5]["result"]["content"][0]["text"])["project"], SCENE)
        self.assertEqual(r[6]["error"]["code"], -32601)
        self.assertEqual(r[7]["error"]["code"], -32700)
        self.assertEqual(r[8]["result"], {})

    def test_scout(self):
        good = {"scene":"meridian", "frames":12, "track":"core"}
        self.assertEqual(self.send({"project":good, "action":"scout"})[0]["views"], 12)
        self.assertFalse(self.send({"project":{"scene":"meridian", "track":"beacon"}})[0]["ok"])
        self.assertFalse(self.send({"project":{"track":6}})[0]["ok"])
        bad = {"scene":"meridian","start":3.70,"orbit":[213,170],"zoom":[1.21,2.06],
               "roll":[-20,5],"ease":"in"}
        r = self.send({"project":bad, "action":"scout"})[0]
        self.assertGreaterEqual(r["foreground"][0]["percent"], 80)
        multiplier = r["foreground"][0]["try_zoom_multiplier"]
        fixed = dict(bad, zoom=[x*multiplier for x in bad["zoom"]])
        self.assertEqual(self.send({"project": fixed, "action":"scout"})[0]["foreground"], [])

    @unittest.skipUnless(GPU, "GL")
    def test_large_sheet(self):
        import struct
        shots = [{"id":str(i), "frames":5, "start":i*.05} for i in range(3)]
        r = self.send(*initialize(), call(1, {"project":{"shots":shots},"action":"preview"}),
                      call(2, {"action":"preview","only":"2"}), mode="mcp", budget=15*320*180*3)
        info, image = r[1]["result"]["content"]
        doc = json.loads(info["text"])
        original = (self.root/doc["file"]).read_bytes()
        small = base64.b64decode(image["data"],validate=True)
        self.assertGreater(len(original), 2 << 20)
        self.assertEqual(len(original),doc["bytes"])
        self.assertEqual(len(small),doc["inline_bytes"])
        self.assertLess(len(image["data"]),2 << 20)
        self.assertEqual(struct.unpack_from(">II",original,16),(1600,594))
        self.assertEqual(struct.unpack_from(">II",small,16),(800,324))
        self.assertEqual(len(doc["picks"]),3)
        info, image = r[2]["result"]["content"]
        doc = json.loads(info["text"])
        self.assertNotIn("inline_bytes",doc)
        self.assertEqual(base64.b64decode(image["data"],validate=True), (self.root/doc["file"]).read_bytes())

    @unittest.skipUnless(GPU, "GL")
    def test_budget_and_image(self):
        shot = {"frames":6, "orbit":[0,20]}
        r = self.send(*initialize(), call(1, {"project":shot,"action":"preview"}),
                      call(2, {"action":"preview"}), call(3, {"action":"preview","edit":{"zoom":1.5}}),
                      call(4, {"action":"show"}), mode="mcp", budget=5*320*180*3)
        text, image = r[1]["result"]["content"]
        doc = json.loads(text["text"])
        self.assertEqual(image["type"], "image")
        self.assertEqual(base64.b64decode(image["data"],validate=True), (self.root/doc["file"]).read_bytes())
        self.assertEqual(doc["remaining"],0)
        self.assertEqual(json.loads(r[2]["result"]["content"][0]["text"])["reuse"],5)
        self.assertTrue(r[3]["result"]["isError"])
        self.assertEqual(json.loads(r[4]["result"]["content"][0]["text"])["project"], shot)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
