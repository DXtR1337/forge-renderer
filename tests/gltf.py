# SPDX-License-Identifier: MIT
"""Checks the glTF reader on files made here: numbers against the exported stream, errors and notes by text."""
import base64
import json
import math
import pathlib
import struct
import subprocess as sp
import sys
import tempfile
import unittest
import zlib

GPU = "--gpu" in sys.argv
if GPU:
    sys.argv.remove("--gpu")
EXE = pathlib.Path(sys.argv.pop(1)).resolve()
FLOAT, UBYTE, USHORT, UINT = 5126, 5121, 5123, 5125
CODES = {FLOAT: "f", UBYTE: "B", USHORT: "H", UINT: "I"}
WIDTHS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


class Glb:
    def __init__(self, **doc):
        self.doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": []}], "nodes": [], "meshes": [],
                    "accessors": [], "bufferViews": [], "buffers": [{}], **doc}
        self.bin = b""

    def view(self, data):
        self.bin += b"\0" * (-len(self.bin) % 4)
        self.doc["bufferViews"].append({"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)})
        self.bin += data
        return len(self.doc["bufferViews"]) - 1

    def add(self, kind, rows, component=FLOAT, **more):
        flat = [x for row in rows for x in (row if isinstance(row, (tuple, list)) else [row])]
        view = self.view(struct.pack(f"<{len(flat)}{CODES[component]}", *flat))
        self.doc["accessors"].append({"bufferView": view, "componentType": component, "type": kind,
                                      "count": len(flat) // WIDTHS[kind], **more})
        return len(self.doc["accessors"]) - 1

    def mesh(self, points, indices=None, normals=((0, 0, 1),), material=None, **more):
        attributes = {"POSITION": self.add("VEC3", points)}
        if normals:
            attributes["NORMAL"] = self.add("VEC3", list(normals) * (len(points) // len(normals)))
        attributes.update(more.pop("attributes", {}))
        primitive = {"attributes": attributes, **more}
        if indices:
            primitive["indices"] = self.add("SCALAR", indices, USHORT)
        if material is not None:
            self.doc.setdefault("materials", []).append(material)
            primitive["material"] = len(self.doc["materials"]) - 1
        self.doc["meshes"].append({"primitives": [primitive]})
        return len(self.doc["meshes"]) - 1

    def node(self, root=True, **values):
        self.doc["nodes"].append(values)
        if root:
            self.doc["scenes"][0]["nodes"].append(len(self.doc["nodes"]) - 1)
        return len(self.doc["nodes"]) - 1

    def animate(self, target, times, values, kind, shape="LINEAR", clip=0, name="Move"):
        animations = self.doc.setdefault("animations", [])
        while len(animations) <= clip:
            animations.append({"name": name, "channels": [], "samplers": []})
        a = animations[clip]
        a["samplers"].append({"input": self.add("SCALAR", times), "output": self.add(kind, values),
                              "interpolation": shape})
        a["channels"].append({"sampler": len(a["samplers"]) - 1, "target": target})

    def pointer(self, where, times, values, kind):
        self.animate({"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": where}}}, times,
                     values, kind)

    def lamp(self, light, **node):
        lights = self.doc.setdefault("extensions", {}).setdefault("KHR_lights_punctual", {"lights": []})["lights"]
        lights.append(light)
        return self.node(extensions={"KHR_lights_punctual": {"light": len(lights) - 1}}, **node)

    def camera(self, tall=.8, name="Lens", extras=None, **node):
        camera = {"type": "perspective", "name": name, "perspective": {"yfov": tall, "aspectRatio": 2, "znear": .1}}
        if extras:
            camera["extras"] = {"forge": extras}
        self.doc.setdefault("cameras", []).append(camera)
        return self.node(camera=len(self.doc["cameras"]) - 1, **node)

    def save(self, path):
        self.doc["buffers"][0].setdefault("byteLength", len(self.bin))
        doc = {k: v for k, v in self.doc.items() if v or k == "scene"}
        text = json.dumps(doc).encode()
        text += b" " * (-len(text) % 4)
        data = self.bin + b"\0" * (-len(self.bin) % 4)
        path.write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(data)) +
                         struct.pack("<I4s", len(text), b"JSON") + text + struct.pack("<I4s", len(data), b"BIN\0") + data)


class Stream:
    """A .forge file: materials, the fixed mesh and the poses."""

    def __init__(self, data):
        self.data, self.at = data, 4
        self.textures = []
        for k in range(6):
            side = 128 << k
            for _ in range(self.take("I", 1)[0]):
                self.textures.append((side, self.data[self.at:self.at + side * side * 4]))
                self.at += side * side * 4
        self.materials = [self.take("f", 16) for _ in range(self.take("I", 1)[0])]
        self.fixed = self.mesh()
        self.poses = []
        while self.at < len(data):
            rows = self.take("f", 576)
            self.poses.append(([rows[i:i + 4] for i in range(0, 576, 4)], self.mesh()))

    def take(self, code, n):
        values = struct.unpack_from(f"<{n}{code}", self.data, self.at)
        self.at += 4 * n
        return values

    def mesh(self):
        n, m = self.take("I", 2)
        vertices = [self.take("f", 8) for _ in range(n)]
        return vertices, [self.take("I", 4) for _ in range(m)]


TRIANGLE = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]


def quarter(share, axis=(0, 1, 0)):
    half = share * math.pi / 4
    return tuple(a * math.sin(half) for a in axis) + (math.cos(half),)


class Gltf(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.cwd = pathlib.Path(self.temp.name)
        self.file = self.cwd / "scena próbna.glb"

    def run_(self, *args, fails=False):
        done = sp.run([str(EXE), *map(str, args)], cwd=self.cwd, capture_output=True, timeout=120)
        self.assertEqual(done.returncode != 0, fails, done.stderr.decode())
        return done.stderr.decode()

    def stream(self, glb, *args):
        glb.save(self.file)
        self.log = self.run_("export", "--gltf", self.file, *args, "--force", "--out", "out.forge")
        return Stream((self.cwd / "out.forge").read_bytes())

    def fails(self, glb, text, *args):
        if glb:
            glb.save(self.file)
        self.assertIn(text, self.run_("export", "--gltf", self.file, *args, "--force", "--out", "out.forge",
                                      fails=True))

    def near(self, a, b, places=5):
        self.assertEqual(len(a), len(b), (a, b))
        for x, y in zip(a, b):
            self.assertAlmostEqual(x, y, places, (a, b))

    def test_nodes_and_time(self):
        g = Glb()
        mesh = g.mesh(TRIANGLE, [0, 1, 2])
        g.node(mesh=mesh, translation=(5, 0, 0))
        child = g.node(root=False, mesh=mesh, scale=(2, 2, 2))
        parent = g.node(children=[child], translation=(0, 0, 1))
        g.animate({"node": parent, "path": "rotation"}, [0, 1], [quarter(0), quarter(1)], "VEC4")
        g.animate({"node": child, "path": "translation"}, [0, 1], [(0, 0, 0), (0, 3, 0)], "VEC3", "STEP")
        # Exporters also write keys for what stays where it is.
        g.animate({"node": 0, "path": "translation"}, [0, 1], [(5, 0, 0)] * 2, "VEC3")
        s = self.stream(g, "--fps", 2, "--frames", 4)
        self.near(s.fixed[0][1][:3], (6, 0, 0))
        self.near(s.fixed[0][2][:3], (5, 0, 1))  # Y up in the file, Z up in Forge
        self.near(s.fixed[0][0][3:6], (0, -1, 0))
        self.assertEqual([len(m[0]) for _, m in s.poses], [3] * 4)
        turned = math.sqrt(2)
        for pose, point in zip(s.poses, ((2, 0, 1), (turned, 0, 1 - turned), (0, 3, -1), (0, 3, -1))):
            self.near(pose[1][0][1][:3], (point[0], -point[2], point[1]))
        self.near(s.poses[1][1][0][0][3:6], (math.sqrt(.5), -math.sqrt(.5), 0))

    def test_cubic(self):
        g = Glb()
        node = g.node(mesh=g.mesh(TRIANGLE))
        zero = (0, 0, 0)
        g.animate({"node": node, "path": "translation"}, [0, 2],
                  [zero, zero, (1, 0, 0), (3, 0, 0), (4, 0, 0), zero], "VEC3", "CUBICSPLINE")
        s = self.stream(g, "--fps", 1, "--frames", 3)
        # Hermite at the middle of two seconds: 4/2 + 2 * (1 - 3) / 8
        self.near([p[1][0][0][0] for p in s.poses], [0, 1.5, 4])

    def test_skin(self):
        g = Glb()
        points = [(0, 0, 0), (1, 0, 0), (2, 0, 0)]
        joints = g.add("VEC4", [(0, 0, 0, 0), (0, 1, 0, 0), (1, 0, 0, 0)], UBYTE)
        weights = g.add("VEC4", [(255, 0, 0, 0), (51, 204, 0, 0), (255, 0, 0, 0)], UBYTE, normalized=True)
        mesh = g.mesh(points, attributes={"JOINTS_0": joints, "WEIGHTS_0": weights})
        tip = g.node(root=False, translation=(1, 0, 0))
        root = g.node(children=[tip])
        unit = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
        g.doc["skins"] = [{"joints": [root, tip],
                           "inverseBindMatrices": g.add("MAT4", [unit + (0, 0, 0, 1), unit + (-1, 0, 0, 1)])}]
        # The place of the skinned node itself does not count.
        g.node(mesh=mesh, skin=0, translation=(0, 50, 0))
        g.animate({"node": tip, "path": "rotation"}, [0, 1], [quarter(0, (0, 0, 1)), quarter(1, (0, 0, 1))], "VEC4")
        g.animate({"node": tip, "path": "translation"}, [0, 1], [(1, 0, 0), (1, 1, 0)], "VEC3")
        s = self.stream(g, "--fps", 1, "--frames", 2)
        self.near([v for p in s.poses[0][1][0] for v in p[:3]], [0, 0, 0, 1, 0, 0, 2, 0, 0])
        # The middle: a fifth at (1, 0, 0) with the root, the rest at (1, 1, 0) with the tip.
        self.near([v for p in s.poses[1][1][0] for v in p[:3]], [0, 0, 0, 1, 0, .8, 1, 0, 2])

    def test_shape_keys(self):
        g = Glb()
        # Only one vertex moves, so an exporter writes it as a sparse accessor.
        rows, moved = g.view(struct.pack("<H", 2)), g.view(struct.pack("<3f", 0, 2, 0))
        g.doc["accessors"].append({"componentType": FLOAT, "type": "VEC3", "count": 3, "sparse": {
            "count": 1, "indices": {"bufferView": rows, "componentType": USHORT}, "values": {"bufferView": moved}}})
        g.doc["meshes"] = []
        mesh = g.mesh(TRIANGLE, targets=[{"POSITION": len(g.doc["accessors"]) - 1}])
        g.doc["meshes"][mesh]["weights"] = [.5]
        g.node(mesh=mesh)
        node = g.node(mesh=mesh)
        g.animate({"node": node, "path": "weights"}, [0, 1], [0, 1], "SCALAR")
        s = self.stream(g, "--fps", 2, "--frames", 3)
        self.near(s.fixed[0][2][:3], (0, 0, 2))
        self.near([p[1][0][2][2] for p in s.poses], [1, 2, 3])

    def test_camera_and_lamps(self):
        g = Glb()
        g.node(mesh=g.mesh(TRIANGLE), name="Subject", translation=(0, 0, -4))
        g.camera(tall=2 * math.atan(.25), translation=(0, 1, 3),
                 extras={"aperture_radius": .02, "focus_on": "Subject"})
        watt = 683
        g.lamp({"type": "point", "intensity": 10 * watt, "color": [1, .5, .25], "extras": {"radius": .2}},
               translation=(1, 2, 3))
        g.lamp({"type": "spot", "intensity": watt, "spot": {"innerConeAngle": .2, "outerConeAngle": .6}})
        g.lamp({"type": "directional", "intensity": 3 * watt}, rotation=quarter(-1, (1, 0, 0)))
        g.lamp({"type": "spot", "intensity": watt, "extras": {"axisU": [.5, 0, 0], "axisV": [0, .25, 0]}})
        g.pointer("/cameras/0/perspective/yfov", [0, 1], [2 * math.atan(.25), 2 * math.atan(.125)], "SCALAR")
        g.pointer("/extensions/KHR_lights_punctual/lights/0/intensity", [0, 1], [10 * watt, 20 * watt], "SCALAR")
        s = self.stream(g, "--fps", 1, "--frames", 2)
        first, last = s.poses[0][0], s.poses[1][0]
        self.near(first[0], (0, -3, 1, 36), 4)  # 36 mm wide: 18 / (2 * 1/4)
        self.near(last[0], (0, -3, 1, 72), 3)
        self.near(first[1], (1, 0, 0, 7))
        self.near(first[2], (0, 0, 1, .02))
        self.near(first[3][:3], (0, 1, 0))
        self.assertEqual(first[8][2], 4)
        self.near(first[16], (1, -3, 2, .2))
        self.near(first[17], (1, .5, .25, 10), 4)
        self.near(last[17], (1, .5, .25, 20), 4)
        self.near(first[18] + first[19], [0] * 8)
        # A spot shines along r x u, with the cone of KHR_lights_punctual in W.
        inner, outer = math.cos(.2), math.cos(.6)
        self.near((first[22][3], first[23][3]), (1 / (inner - outer), -outer / (inner - outer)), 4)
        aim = self.cross(first[22], first[23])
        self.near([a / math.sqrt(sum(b * b for b in aim)) for a in aim], (0, 1, 0), 4)
        # A sun points at itself, with a negative size.
        self.near(first[24], (0, 0, 1, -.0046), 4)
        # A panel keeps its half sides and falls off with the cosine alone.
        self.near(self.cross(first[30], first[31]), (0, .125, 0))
        self.near((first[30][3], first[31][3]), (1, 0))
        # Forge writes the same lamps into a GLB of its own.
        self.run_("export", "--gltf", self.file, "--fps", 1, "--frames", 2, "--out", "again.glb")
        self.run_("export", "--gltf", "again.glb", "--fps", 1, "--frames", 2, "--out", "again.forge")
        again = Stream((self.cwd / "again.forge").read_bytes()).poses[0][0]
        self.assertEqual(again[8][2], 4)
        for k in range(4):
            a, b = first[16 + 4 * k:20 + 4 * k], again[16 + 4 * k:20 + 4 * k]
            for i in (0, 1):
                self.near(a[i], b[i], 3)
            self.near((a[2][3], a[3][3]), (b[2][3], b[3][3]), 2)
            self.near(self.cross(a[2], a[3]), self.cross(b[2], b[3]), 4)

    @staticmethod
    def cross(a, b):
        return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]

    def test_materials(self):
        g = Glb()
        paint = {"pbrMetallicRoughness": {"baseColorFactor": [.5, .25, .125, 1], "metallicFactor": .75,
                                          "roughnessFactor": .5}, "emissiveFactor": [1, .5, 0],
                 "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 4}}}
        g.node(mesh=g.mesh(TRIANGLE, material=paint))
        g.node(mesh=g.mesh(TRIANGLE, attributes={"COLOR_0": g.add("VEC4", [(1, .25, 0, 1)] * 3)}))
        g.node(mesh=g.mesh(TRIANGLE, material={"alphaMode": "BLEND",
                                               "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, .3]}}))
        # What nobody can see is not there.
        g.node(mesh=g.mesh(TRIANGLE, material={"alphaMode": "BLEND",
                                               "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 0]}}))
        s = self.stream(g)
        self.near(s.materials[0], (.5, .25, .125, .75, 4, 2, 0, .5, -1, -1, -1, -1, 0, 0, .49, 1), 4)
        self.near(s.materials[1][:8], (1, 1, 1, 1, 0, 0, 0, 1))
        self.assertEqual(s.materials[2][12], 3)
        self.assertEqual(len(s.fixed[1]), 3)
        self.assertEqual(s.fixed[1][1][3] >> 13, 63 | 32 << 6)
        self.assertIn("is see-through", self.log)
        self.assertIn("no camera", self.log)
        self.assertIn("no lamps", self.log)

    def test_forms(self):
        """Strips, fans, missing normals, text files with their data inside or next to them."""
        g = Glb()
        square = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (1, 1, 0)]
        g.node(mesh=g.mesh(square, mode=5, normals=None))
        g.node(mesh=g.mesh([square[0], square[1], square[3], square[2]], mode=6))
        g.node(mesh=g.mesh(square, mode=1))
        s = self.stream(g)
        self.assertIn("has lines", self.log)
        self.assertEqual(len(s.fixed[1]), 4)
        for face in s.fixed[1]:
            a, b, c = (s.fixed[0][i][:3] for i in face[:3])
            normal = self.cross([y - x for x, y in zip(a, b)], [y - x for x, y in zip(a, c)])
            self.near(normal, (0, -1, 0))  # all of them face the same way
            self.near(s.fixed[0][face[0]][3:6], (0, -1, 0))
        for uri in ("data:application/octet-stream;base64," + base64.b64encode(g.bin).decode(), "dane%20sceny.bin"):
            (self.cwd / "dane sceny.bin").write_bytes(g.bin)
            text = json.loads(json.dumps(g.doc))
            text["buffers"] = [{"uri": uri, "byteLength": len(g.bin)}]
            (self.cwd / "scene.gltf").write_text(json.dumps({k: v for k, v in text.items() if v or k == "scene"}))
            self.run_("export", "--gltf", "scene.gltf", "--force", "--out", "text.forge")
            self.assertEqual((self.cwd / "text.forge").read_bytes(), (self.cwd / "out.forge").read_bytes())

    def test_clips(self):
        g = Glb()
        node = g.node(mesh=g.mesh(TRIANGLE))
        g.animate({"node": node, "path": "translation"}, [0, 1], [(0, 0, 0), (1, 0, 0)], "VEC3", name="Walk")
        g.animate({"node": node, "path": "translation"}, [0, 1], [(0, 0, 0), (9, 0, 0)], "VEC3", clip=1, name="Run")
        for args, x in (((), 1), (("--clip", "Run"), 9)):
            s = self.stream(g, "--fps", 1, "--start", 1, *args)
            self.near(s.poses[0][1][0][0][:3], (x, 0, 0))
            self.assertEqual("'Run' moves nodes that an earlier" in self.log, not args)
        self.fails(g, "No animation 'Fly'. The file has Walk, Run", "--clip", "Fly")
        self.fails(g, "No camera 'Close'. The file has none", "--camera", "Close")

    def test_errors(self):
        def scene():
            g = Glb()
            g.node(mesh=g.mesh(TRIANGLE))
            return g
        g = scene()
        g.doc["extensionsRequired"] = ["KHR_draco_mesh_compression"]
        self.fails(g, "KHR_draco_mesh_compression, which Forge does not read. Export it without compression")
        g = scene()
        g.doc["extensionsUsed"] = ["KHR_materials_clearcoat"]
        self.stream(g)
        self.assertIn("KHR_materials_clearcoat is not read", self.log)
        g = scene()
        g.doc["accessors"][0]["count"] = 4000
        self.fails(g, "runs past its buffer")
        g = scene()
        g.doc["buffers"] = [{"uri": "../secret.bin"}]
        self.fails(g, "must lie next to it")
        g = scene()
        for _ in range(33):
            g.lamp({"type": "point"})
        self.fails(g, "33 lamps. Forge takes 32")
        g = scene()
        g.doc["cameras"] = [{"type": "orthographic", "orthographic": {"xmag": 1, "ymag": 1, "zfar": 9, "znear": .1}}]
        g.node(camera=0, name="Plan")
        self.fails(g, "Camera 'Plan' has no perspective", "--camera", "Plan")
        self.stream(g)
        self.assertIn("camera has no perspective, so Forge looks", self.log)
        g = scene()
        g.doc["nodes"][0]["children"] = [0]
        self.fails(g, "two parents")
        g = Glb()
        g.node(name="Empty")
        self.fails(g, "no triangles")
        self.file.write_bytes(b"glTF\1\0\0\0")
        self.fails(None, "Only glTF 2.0 can be read")
        self.assertIn("--clip requires --gltf", self.run_("render", "--clip", "Walk", "--discard", fails=True))

    def test_movie(self):
        g = Glb()
        node = g.node(mesh=g.mesh(TRIANGLE))
        g.camera(name="Wide", translation=(0, 0, 5))
        g.camera(name="Close", translation=(0, 0, 2))
        g.animate({"node": node, "path": "translation"}, [0, 1.5], [(0, 0, 0), (1, 0, 0)], "VEC3")
        g.save(self.cwd / "a.glb")

        def plan(shots, fails=False):
            (self.cwd / "movie.json").write_text(json.dumps({"fps": 10, "size": [320, 180], "shots": shots}))
            done = sp.run([str(EXE), "plan", "movie.json"], cwd=self.cwd, capture_output=True, timeout=60)
            self.assertEqual(done.returncode != 0, fails, done.stderr)
            return json.loads(done.stdout) if not fails else (done.stdout + done.stderr).decode()
        # Without a length a shot lasts as long as the animation, first and last key included.
        doc = plan([{"scene": "a.glb"}, {"scene": "a.glb", "camera": "Close", "start": .5, "path": "ink"},
                    {"scene": "a.glb", "frames": 3}])
        self.assertEqual(doc["frames"], 16 + 11 + 3)
        self.assertEqual(doc["notes"], ["a.glb: The file has no lamps, so Forge puts three around the model"])
        self.assertIn("No camera 'Far'. The file has Wide, Close", plan([{"scene": "a.glb", "camera": "Far"}], True))
        self.assertIn("choose from a glTF file", plan([{"scene": "kite", "camera": "Wide"}], True))

    # ---- pictures, with a graphics card
    def test_example(self):
        """A file as Blender writes it: bones, shape keys, instances, lamps of four kinds, two cameras."""
        examples = pathlib.Path(__file__).resolve().parent.parent / "examples"
        eyes = []
        for camera in ("Wide", "Close"):
            log = self.run_("export", "--gltf", examples / "lure.glb", "--camera", camera, "--start", 30, "--force",
                            "--out", "lure.forge")
            self.assertEqual(log.count("Note:"), 1, log)
            rows, (vertices, triangles) = Stream((self.cwd / "lure.forge").read_bytes()).poses[0]
            self.assertEqual(rows[8][2], 5)
            self.assertTrue(len(vertices) > 10000 and len(triangles) > 10000)
            eyes.append(rows[0][:3])
        self.assertNotEqual(*eyes)
        done = sp.run([str(EXE), "plan", str(examples / "lure.json")], capture_output=True, timeout=120)
        self.assertEqual(json.loads(done.stdout)["frames"], 144, done.stderr)

    def picture(self, *args):
        self.log = self.run_("render", *args, "--force", "--out", "frame.rgba")
        return (self.cwd / "frame.rgba").read_bytes()

    @unittest.skipUnless(GPU, "needs OpenGL")
    def test_cone(self):
        """A lamp with a cone lights a spot of the wall and nothing around it, on every path."""
        g = Glb()
        wall = [(-4, -4, 0), (4, -4, 0), (4, 4, 0), (-4, 4, 0)]
        g.node(mesh=g.mesh(wall, [0, 1, 2, 0, 2, 3], material={"pbrMetallicRoughness": {"metallicFactor": 0}}))
        g.camera(tall=2 * math.atan(.5), translation=(0, 0, 4))
        g.lamp({"type": "spot", "intensity": 20 * 683, "spot": {"innerConeAngle": .2, "outerConeAngle": .3}},
               translation=(0, 0, 3))
        g.doc["scenes"][0]["extras"] = {"forge": {"sky": {k: [0, 0, 0] for k in ("zenith", "horizon", "ground")},
                                                  "bloom": 0}}
        g.save(self.file)
        for path in ("packed", "film", "hybrid-b"):
            rgba = self.picture("--gltf", self.file, "--path", path, "--width", 160, "--height", 80, "--spp", 5)
            at = [rgba[4 * (40 * 160 + x)] for x in range(160)]
            self.assertGreater(at[80], 150, path)
            self.assertLess(max(at[:40] + at[120:]), 20, path)
            # The spot is 2 * 3 * tan(0.3) wide, on a wall of eight metres across the frame.
            edge = [x for x in range(160) if at[x] > 60]
            self.assertAlmostEqual(edge[-1] - edge[0], 160 / 8 * 6 * math.tan(.27), delta=5, msg=path)

    @unittest.skipUnless(GPU, "needs OpenGL")
    def test_picture(self):
        """The first row of a PNG is at the top of the wall, and its colours arrive."""
        red, blue = b"\xff\0\0", b"\0\0\xff"
        rows = b"".join(b"\0" + (red if y < 2 else blue) * 4 for y in range(4))
        chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
        png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 4, 4, 8, 2, 0, 0, 0)) +
               chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
        g = Glb()
        g.doc["images"] = [{"bufferView": g.view(png), "mimeType": "image/png"}]
        g.doc["textures"] = [{"source": 0}]
        uv = g.add("VEC2", [(0, 1), (1, 1), (1, 0), (0, 0)])
        wall = [(-2, -1, 0), (2, -1, 0), (2, 1, 0), (-2, 1, 0)]
        g.node(mesh=g.mesh(wall, [0, 1, 2, 0, 2, 3], attributes={"TEXCOORD_0": uv}, material={
            "pbrMetallicRoughness": {"metallicFactor": 0, "baseColorTexture": {"index": 0}}}))
        g.camera(tall=2 * math.atan(.5), translation=(0, 0, 2.2))
        g.lamp({"type": "point", "intensity": 30 * 683}, translation=(0, 0, 3))
        g.save(self.file)
        for path in ("packed", "film"):
            rgba = self.picture("--gltf", self.file, "--path", path, "--width", 160, "--height", 80)
            top, low = (rgba[4 * (y * 160 + 80):][:3] for y in (22, 58))
            self.assertGreater(top[0], 2 * top[2], path)
            self.assertGreater(low[2], 2 * low[0], path)
        # A drawing gives the whole material the average colour of its picture.
        rgba = self.picture("--gltf", self.file, "--path", "ink", "--width", 160, "--height", 80)
        for y in (22, 58):
            self.assertAlmostEqual(rgba[4 * (y * 160 + 80)], rgba[4 * (y * 160 + 80) + 2], delta=12)


if __name__ == "__main__":
    unittest.main()
