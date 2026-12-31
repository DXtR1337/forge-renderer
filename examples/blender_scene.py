# SPDX-License-Identifier: MIT
"""The Lure: a scene for Blender, built from nothing by this file.

    blender --background --python examples/blender_scene.py -- lure.blend

An anglerfish with bones, kelp with shape keys, a school of small fish, bubbles of glass, two cameras cut by markers,
lamps of all four kinds and mist. Everything here is made of numbers, so the file needs no pictures.
"""
import math
import pathlib
import random
import sys

import bpy
import numpy as np
import openvdb
from mathutils import Euler, Quaternion, Vector, noise
from mathutils.bvhtree import BVHTree

FPS, SECONDS = 24, 6
END = FPS * SECONDS
rng = random.Random(4)


# ---- helpers

def smooth(x, low=0., high=1.):
    t = np.clip((x - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def join(a, b, k):
    h = np.clip(.5 + .5 * (b - a) / k, 0, 1)
    return b * (1 - h) + a * h - k * h * (1 - h)


def cut(a, b, k):
    return -join(-a, b, k)


def egg(p, centre, radii):
    q = (p - np.array(centre)) / np.array(radii)
    near = np.linalg.norm(q, axis=-1)
    return near * (near - 1) / np.maximum(np.linalg.norm(q / np.array(radii), axis=-1), 1e-6)


def limb(p, a, b, ra, rb):
    a, b = np.array(a, float), np.array(b, float)
    t = np.clip(((p - a) @ (b - a)) / ((b - a) @ (b - a)), 0, 1)
    return np.linalg.norm(p - a - t[..., None] * (b - a), axis=-1) - (ra + (rb - ra) * t)


def solid(shape, low, high, voxel):
    """The surface of a distance function as vertices and faces."""
    axes = [np.arange(a, b, voxel) for a, b in zip(low, high)]
    grid = openvdb.FloatGrid(1.)
    grid.copyFromArray(shape(np.stack(np.meshgrid(*axes, indexing="ij"), -1)).astype(np.float32))
    points, triangles, quads = grid.convertToPolygons(0., .012)
    return [tuple(p * voxel + np.array(low)) for p in points], [tuple(map(int, f[::-1])) for f in [*triangles, *quads]]


def split(points, faces, line):
    """Cut the mesh along the line where a function is zero, so that two paints meet in a clean edge."""
    p, step = np.array(points), 1e-3
    value = line(p)
    slope = np.stack([(line(p + step * axis) - value) / step for axis in np.eye(3)], -1)
    size = np.maximum(np.linalg.norm(slope, axis=-1), 1e-6)
    near = np.abs(value) < .004 * size  # these move onto the line, or the cut would leave slivers
    p[near] -= (value / size ** 2)[near, None] * slope[near]
    value[near] = 0
    p, new, out = [tuple(q) for q in p], {}, []

    def crossing(i, j):
        pair = (min(i, j), max(i, j))
        if pair not in new:
            t = value[pair[0]] / (value[pair[0]] - value[pair[1]])
            new[pair] = len(p)
            p.append(tuple(np.array(p[pair[0]]) * (1 - t) + np.array(p[pair[1]]) * t))
        return new[pair]
    for f in faces:
        if min(value[i] for i in f) >= 0 or max(value[i] for i in f) <= 0:
            out.append(f)
            continue
        for sign in (1, -1):
            part = []
            for i, j in zip(f, (*f[1:], f[0])):
                if sign * value[i] >= 0:
                    part.append(i)
                if value[i] * value[j] < 0:
                    part.append(crossing(i, j))
            if len(part) > 2:
                out.append(tuple(part))
    return p, out


def material(name, color, rough=.5, metal=0., glow=None, strength=0., glass=False):
    m = bpy.data.materials.new(name)
    p = m.node_tree.nodes["Principled BSDF"].inputs
    p["Base Color"].default_value = (*color, 1)
    p["Roughness"].default_value, p["Metallic"].default_value = rough, metal
    if glow:
        p["Emission Color"].default_value, p["Emission Strength"].default_value = (*glow, 1), strength
    if glass:
        p["Transmission Weight"].default_value = 1
    return m


def thing(name, points, faces, paints, choose=None, parent=None):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(points, [], faces)
    for m in paints:
        mesh.materials.append(m)
    mesh.shade_smooth()
    if choose:
        for f in mesh.polygons:
            f.material_index = choose(f.center)
    o = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(o)
    o.parent = parent
    return o


class Soup:
    """Several pieces in one mesh, each vertex with the bones it follows."""

    def __init__(self):
        self.points, self.faces, self.paint, self.bones = [], [], [], []

    def add(self, points, faces, paint, bones):
        first = len(self.points)
        self.points += [tuple(p) for p in points]
        self.faces += [tuple(first + i for i in f) for f in faces]
        self.paint += [paint(f) if callable(paint) else paint for f in range(len(faces))]
        self.bones += [bones(p) if callable(bones) else bones for p in points]

    def tube(self, path, radii, paint, bones, sides=10):
        """A round tube along points, closed at both ends."""
        points, faces, side = [], [], Vector((0, 1, 0))
        path = [Vector(p) for p in path]
        for i, (p, r) in enumerate(zip(path, radii)):
            ahead = (path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]).normalized()
            across = ahead.cross(side if abs(ahead.dot(side)) < .9 else Vector((0, 0, 1))).normalized()
            other = ahead.cross(across)
            for k in range(sides):
                a = math.tau * k / sides
                points.append(p + (across * math.cos(a) + other * math.sin(a)) * r)
        n = len(path)
        for i in range(n - 1):
            for k in range(sides):
                j = (k + 1) % sides
                faces.append((i * sides + k, i * sides + j, (i + 1) * sides + j, (i + 1) * sides + k))
        points += [path[0], path[-1]]
        for k in range(sides):
            j = (k + 1) % sides
            faces += [(n * sides, j, k), (n * sides + 1, (n - 1) * sides + k, (n - 1) * sides + j)]
        self.add(points, faces, paint, bones)

    def fin(self, roots, tips, web, ray, bones, steps=7, sag=.16, thick=.011):
        """Rays from roots to tips with a skin between them that hangs back at its rim."""
        roots, tips = [Vector(r) for r in roots], [Vector(t) for t in tips]
        columns = []
        for i in range(len(roots)):
            columns.append((roots[i], tips[i], 0.))
            if i + 1 < len(roots):
                for s in (.25, .5, .75):
                    columns.append((roots[i].lerp(roots[i + 1], s), tips[i].lerp(tips[i + 1], s), sag * 4 * s * (1 - s)))
        points = [r.lerp(t, k / steps * (1 - .05 - back)) for r, t, back in columns for k in range(steps + 1)]
        faces = [(i * (steps + 1) + k, (i + 1) * (steps + 1) + k, (i + 1) * (steps + 1) + k + 1, i * (steps + 1) + k + 1)
                 for i in range(len(columns) - 1) for k in range(steps)]
        self.add(points, faces, web, bones)
        for r, t in zip(roots, tips):
            self.tube([r.lerp(t, k / 5) for k in range(6)], [thick * (1 - .85 * k / 5) for k in range(6)], ray, bones, 6)

    def build(self, name, paints, rig):
        o = thing(name, self.points, self.faces, paints)
        for f, k in zip(o.data.polygons, self.paint):
            f.material_index = k
        groups = {}
        for i, weights in enumerate(self.bones):
            for bone, w in weights.items():
                if w > .002:
                    if bone not in groups:
                        groups[bone] = o.vertex_groups.new(name=bone)
                    groups[bone].add([i], float(w), "REPLACE")
        o.parent = rig
        o.modifiers.new("Bones", "ARMATURE").object = rig
        return o


def key(o, path, frame, value):
    setattr(o, path, value)
    o.keyframe_insert(path, frame=frame)


# ---- the anglerfish, looking along X

EYE, HINGE = Vector((.40, .30, .23)), Vector((.02, 0, -.07))
SPINE = [.1, -.30, -.55, -.80, -1.05, -1.30]
ROD = [(.36, 0, .47), (.50, 0, .84), (.84, 0, 1.03), (1.14, 0, .92), (1.24, 0, .70)]


def body(p):
    d = egg(p, (.10, 0, .05), (.62, .47, .50))
    d = join(d, limb(p, (-.35, 0, .06), (-1.2, 0, .12), .27, .055), .30)
    d = join(d, egg(p, (.48, 0, .15), (.32, .36, .20)), .12)
    d = join(d, egg(p, (.38, 0, -.25), (.50, .44, .22)), .10)
    mirrored = np.stack([p[..., 0], np.abs(p[..., 1]), p[..., 2]], -1)
    d = join(d, egg(mirrored, (.36, .27, .30), (.20, .14, .13)), .10)
    d = d - .010 * np.sin(17 * p[..., 0]) * np.sin(19 * mirrored[..., 1] + 1) * np.sin(16 * p[..., 2] + 2)
    d = cut(d, egg(p, (.78, 0, -.05), (.72, .47, .085)), .035)
    return cut(d, np.linalg.norm(mirrored - np.array(EYE), axis=-1) - .118, .02)


def spine(p):
    """Bones along the back, and the jaw for everything under the mouth."""
    x, z = p[0], p[2]
    jaw = float(smooth(-.055 - z, -.02, .05) * smooth(x, .0, .30))
    k = next((i for i in range(1, len(SPINE)) if x > SPINE[i]), len(SPINE) - 1)
    t = float(np.clip((SPINE[k - 1] - x) / (SPINE[k - 1] - SPINE[k]), 0, 1)) if x < SPINE[0] else 0.
    weights = {f"spine{k - 1}": (1 - t) * (1 - jaw), f"spine{k}": t * (1 - jaw), "jaw": jaw}
    return weights


def curve(points, n):
    """A smooth line through points."""
    p = [Vector(q) for q in points]
    p = [p[0] * 2 - p[1], *p, p[-1] * 2 - p[-2]]
    out = []
    for i in range(n):
        s = i / (n - 1) * (len(p) - 3)
        k = min(int(s), len(p) - 4)
        t, (a, b, c, d) = s - k, p[k:k + 4]
        out.append(.5 * ((2 * b) + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    return out


def anglerfish():
    data = bpy.data.armatures.new("Angler bones")
    rig = bpy.data.objects.new("Angler", data)
    bpy.context.scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")

    def bone(name, head, tail, parent=None):
        b = data.edit_bones.new(name)
        b.head, b.tail = head, tail
        if parent:
            b.parent = data.edit_bones[parent]
    bone("spine0", (SPINE[0], 0, .05), (SPINE[1], 0, .06))
    for i in range(1, len(SPINE)):
        bone(f"spine{i}", (SPINE[i], 0, .08), (SPINE[i] - .25, 0, .1), f"spine{i - 1}")
    bone("jaw", HINGE, (.7, 0, -.2), "spine0")
    rod = curve(ROD, 5)
    for i in range(4):
        bone(f"rod{i}", rod[i], rod[i + 1], f"rod{i - 1}" if i else "spine0")
    for side, name in ((1, "L"), (-1, "R")):
        eye, look = Vector((EYE.x, side * EYE.y, EYE.z)), Vector((.62, side * .76, .06))
        bone("lid" + name, eye, eye + Vector((-look.y, look.x, 0)).normalized() * .1, "spine0")
        bone("fin" + name, (-.12, side * .40, -.10), (-.42, side * .62, -.14), "spine0")
    bpy.ops.object.mode_set(mode="OBJECT")

    skin, belly, mouth, web, ray, tooth, white, pupil, bulb = paints = [
        material("Skin", (.150, .050, .095), .36), material("Belly", (.50, .20, .15), .42),
        material("Mouth", (.30, .018, .030), .30), material("Web", (.72, .17, .05), .45),
        material("Rays", (.20, .035, .035), .4), material("Teeth", (.86, .80, .62), .22),
        material("Eyes", (.95, .70, .20), .12, glow=(1, .62, .12), strength=.16), material("Pupils", (.004, .004, .006), .08),
        material("Lantern", (1, .75, .4), .4, glow=(1, .62, .24), strength=14)]
    fish = Soup()
    points, faces = solid(body, (-1.42, -.62, -.62), (1.02, .62, .72), .0195)

    def inside(p):
        return egg(p, (.78, 0, -.05), (.735, .485, .100))

    def under(p):
        return p[..., 2] + .27 - .035 * np.sin(6 * p[..., 0]) + .45 * smooth(-p[..., 0], .05, .75)
    points, faces = split(points, faces, inside)
    points, faces = split(points, faces, under)

    def region(f):
        c = np.mean([points[i] for i in faces[f]], 0)
        return 2 if inside(c) < 0 else 1 if under(c) < 0 else 0
    fish.add(points, faces, region, spine)

    # Teeth stand where a ray from the middle of the mouth meets the gums.
    tree = BVHTree.FromPolygons(points, faces)
    for low in (True, False):
        for i in range(13 if low else 12):
            a = math.radians(-78 + (156 / 12 if low else 156 / 11) * i)
            reach = (.80, .385) if low else (.700, .345)
            at = Vector((.05 + reach[0] * math.cos(a), reach[1] * math.sin(a), -.05))
            hit = tree.ray_cast(at, Vector((0, 0, -1 if low else 1)))[0]
            if not hit or abs(hit.z - at.z) > .16:
                continue
            tall = (.17 if i % 2 else .10) * rng.uniform(.8, 1.15) * (1 if low else 1.05)
            up = Vector((.12 * math.cos(a), .10 * math.sin(a), 1 if low else -1)).normalized()
            base = hit - up * (.02 if low else .035)
            back = Vector((-math.cos(a), -math.sin(a), 0))
            path = [base + up * tall * t + back * .05 * t * t for t in (0, .25, .5, .75, 1)]
            fish.tube(path, [.019, .0165, .0125, .0075, .0012], 5, {"jaw" if low else "spine0": 1}, 8)
    for side in (1, -1):
        centre = Vector((EYE.x, side * EYE.y, EYE.z))
        look = Vector((.62, side * .76, .06)).normalized()
        for ball, r, paint in ((centre, .116, 6), (centre + look * .068, .054, 7)):
            rings = [(ball + look * r * math.cos(math.pi * k / 14), max(r * math.sin(math.pi * k / 14), 1e-4))
                     for k in range(15)]
            fish.tube([p for p, _ in rings], [w for _, w in rings], paint, {"spine0": 1}, 22)
        # A lid like the peel of the eye, heavy at the back.
        across = Vector((-look.y, look.x, 0))
        top = (Vector((0, 0, 1)) - look * .34 + across * .16 * side).normalized()
        u, v = top.orthogonal().normalized(), top.cross(top.orthogonal()).normalized()
        lid = [centre + (top * math.cos(a) + (u * math.cos(b) + v * math.sin(b)) * math.sin(a)) * .130
               for a in [math.radians(76) * i / 9 for i in range(10)] for b in [math.tau * k / 28 for k in range(28)]]
        fish.add(lid, [(i * 28 + k, i * 28 + (k + 1) % 28, (i + 1) * 28 + (k + 1) % 28, (i + 1) * 28 + k)
                       for i in range(9) for k in range(28)], 0, {"lidL" if side > 0 else "lidR": 1})
    # Fins.
    fish.fin([(-.06 - .13 * i, 0, .50 - .045 * i) for i in range(5)],
             [(-.30 - .20 * i, .02 * (-1) ** i, .98 - .13 * i) for i in range(5)], 3, 4, spine)
    fish.fin([(-1.18, 0, .12 + .012 * i) for i in range(-4, 5)],
             [(-1.18 - .62 * math.cos(.21 * i), .015 * (-1) ** i, .12 + .62 * math.sin(.21 * i)) for i in range(-4, 5)],
             3, 4, lambda p: {"spine4": max(0., 1 - (-1.18 - p[0]) / .35), "spine5": min(1., (-1.18 - p[0]) / .35)}
             if p[0] < -1.18 else {"spine4": 1})
    for side, name in ((1, "L"), (-1, "R")):
        fish.fin([(-.10 - .02 * i, side * .41, -.02 - .045 * i) for i in range(6)],
                 [(-.30 - .10 * math.sin(.5 * i), side * (.86 - .035 * i * i * .6), .10 - .13 * i) for i in range(6)],
                 3, 4, {"fin" + name: 1})
    fine = curve(ROD, 25)

    def along(p):
        k = min(range(25), key=lambda i: (fine[i] - Vector(p)).length) / 6
        i = min(int(k), 3)
        t = float(smooth(k - i, .5, 1.)) if i < 3 else 0.
        return {f"rod{i}": 1 - t, f"rod{min(i + 1, 3)}": t} if t else {f"rod{i}": 1}
    fish.tube(fine, [.034 - .022 * i / 24 for i in range(25)], 0, along, 9)
    tip = Vector(ROD[-1])
    rings = [(tip + Vector((0, 0, -.055)) * math.cos(math.pi * k / 14) * 1.15 - Vector((0, 0, .04)),
              max(.055 * math.sin(math.pi * k / 14), 1e-4)) for k in range(15)]
    fish.tube([p for p, _ in rings], [w for _, w in rings], 8, {"rod3": 1}, 20)
    fish.build("Anglerfish", paints, rig)

    # Swimming: a wave that grows towards the tail. The jaw drops when somebody comes close.
    for b in rig.pose.bones:
        b.rotation_mode = "XYZ"
    for frame in range(0, END + 2, 2):
        t = frame / FPS

        def turn(name, angles):
            b = rig.pose.bones[name]
            b.rotation_euler = angles
            b.keyframe_insert("rotation_euler", frame=frame)
        for i in range(6):
            turn(f"spine{i}", (0, 0, math.radians(1.2 + 2.3 * i) * math.sin(math.tau * t / 2 - .75 * i)))
        gape = 3 + 2 * math.sin(math.tau * t / 3) + 15 * float(smooth(t, 3.3, 4.6)) - 14 * float(smooth(t, 5.25, 5.45))
        turn("jaw", (math.radians(-gape), 0, 0))
        shut = max(max(0., 1 - abs(frame - blink) / 4) for blink in (38, 104, 128))
        for name in ("lidL", "lidR"):
            turn(name, (0, math.radians(66) * shut, 0))
        for i in range(4):
            turn(f"rod{i}", (math.radians(3.5 * math.sin(math.tau * t / 3 - .5 * i)), 0,
                             math.radians(4 * math.sin(math.tau * t / 2 - .6 * i))))
        for side, name in ((1, "finL"), (-1, "finR")):
            turn(name, (math.radians(16 * math.sin(math.tau * t / 1.5 + .4 * side)), 0, 0))
        key(rig, "location", frame, (-.25 + .05 * t, 0, .03 * math.sin(math.tau * t / 3)))
    lamp = light("Lure", "POINT", (0, 0, 0), None, 70, (1, .66, .30), shadow_soft_size=.11)
    lamp.parent, lamp.parent_type, lamp.parent_bone = rig, "BONE", "rod3"
    size = (Vector(ROD[4]) - Vector(ROD[3])).length
    lamp.location = (0, size * .02, 0)
    for frame in range(0, END + 2, 3):  # a flame of a kind
        key(lamp.data, "energy", frame, 70 * (1 + .13 * math.sin(2.1 * frame) * math.sin(.37 * frame)))
    return rig


# ---- the others

def small_fish(rig):
    def shape(p):
        d = egg(p, (0, 0, 0), (.105, .026, .042))
        return join(d, limb(p, (-.08, 0, 0), (-.125, 0, 0), .010, .006), .03)
    points, faces = solid(shape, (-.16, -.05, -.07), (.13, .05, .07), .0085)
    side, back = material("Scales", (.55, .66, .70), .20, .65), material("Backs", (.05, .16, .22), .3, .3)
    dark = bpy.data.materials["Pupils"]
    tail = Soup()
    tail.points, tail.faces, tail.bones = [], [], []
    tail.add(points, faces, lambda f: 1 if sum(points[i][2] for i in faces[f]) / len(faces[f]) > .012 else 0, {})
    for up in (1, -1):
        tail.fin([(-.115, 0, 0), (-.118, 0, up * .004)], [(-.15, 0, up * .004), (-.185, 0, up * .062)], 1, 1, {}, 4, 0, .003)
    tail.fin([(.02, 0, .036), (-.03, 0, .036)], [(-.015, 0, .072), (-.055, 0, .050)], 1, 1, {}, 3, .1, .002)
    for s in (1, -1):
        eye = Vector((.066, s * .0185, .010))
        ring = [(eye + Vector((0, s * .0065 * math.cos(math.pi * k / 6), 0)), max(.0085 * math.sin(math.pi * k / 6), 1e-4))
                for k in range(7)]
        tail.tube([p for p, _ in ring], [w for _, w in ring], 2, {}, 10)
    first = thing("Small fish", tail.points, tail.faces, [side, back, dark])
    for f, k in zip(first.data.polygons, tail.paint):
        f.material_index = k
    # They circle the light, each on a ring of its own. One of them comes too close.
    for i in range(7):
        o = first if not i else bpy.data.objects.new(f"Small fish {i + 1}", first.data)
        if i:
            bpy.context.scene.collection.objects.link(o)
        o.rotation_mode = "QUATERNION"
        reach, tall, speed, start = (.52 + .10 * (i % 3), .16 * math.sin(2.4 * i), .92 + .03 * (i % 3), .9 * i)
        o.scale = (1 + .12 * math.sin(3 * i),) * 3

        def place(t):
            a = start - speed * t
            ring = Vector((1.24 + reach * math.cos(a) * .78, reach * math.sin(a), .67 + tall + .10 * math.sin(a * 2 + i)))
            if i == 3:  # past the light, down to the teeth, and away in time
                ring = ring.lerp(Vector((1.62, -.10, .16)), float(smooth(t, 2.2, 3.9)))
                ring = ring.lerp(Vector((1.02, .0, .04)), float(smooth(t, 3.7, 5.1)))
                ring = ring.lerp(Vector((2.10, -.55, .75)), float(smooth(t, 5.08, 5.75)))
            return ring
        for frame in range(0, END + 2, 2):
            t = frame / FPS
            ahead = (place(t + .04) - place(t - .04)).normalized()
            wiggle = Quaternion((0, 0, 1), math.radians(13) * math.sin(math.tau * t * 2.6 + i))
            key(o, "location", frame, place(t))
            q = ahead.to_track_quat("X", "Z") @ wiggle
            key(o, "rotation_quaternion", frame, q if q.dot(o.rotation_quaternion) >= 0 else -q)


def seabed():
    sand = material("Sand", (.17, .16, .14), .9)
    rocks = material("Rock", (.080, .090, .105), .75), material("Green rock", (.055, .100, .090), .8)

    def height(x, y):
        return -1.35 + .22 * noise.noise((x * .35, y * .35, 3)) + .05 * noise.noise((x * 1.7, y * 1.7, 9)) + \
            2.6 * float(smooth(math.hypot(x, y), 5.5, 14)) * (.55 + noise.noise((x * .16, y * .16, 5)))
    # Fine under the fish and coarse where the water hides it.
    n, size = 80, 45.
    line = [size * abs(2 * i / n - 1) ** 2.4 * math.copysign(1, 2 * i - n) for i in range(n + 1)]
    points = [(x, y) for x in line for y in line]
    points = [(x, y, height(x, y) + .012 * math.sin(5 * (x + 2 * noise.noise((x, y, 0))) + 2 * y)) for x, y in points]
    faces = [(i * (n + 1) + j, (i + 1) * (n + 1) + j, (i + 1) * (n + 1) + j + 1, i * (n + 1) + j + 1)
             for i in range(n) for j in range(n)]
    thing("Seabed", points, faces, [sand])
    # Spires of rock, taller at the back.
    for i, (x, y, tall, wide) in enumerate([(-2.6, 3.4, 4.6, .95), (-.6, 4.6, 5.6, 1.2), (2.3, 4.1, 3.9, .85),
                                            (4.4, 3.0, 5.0, 1.1), (-4.9, 1.9, 4.0, 1.0), (.9, 2.7, 1.1, .75),
                                            (-1.9, 1.8, .75, .6), (2.9, .35, .34, .34), (-1.1, -1.35, .30, .34),
                                            (3.6, 1.6, .9, .6)]):
        points, faces, sides, steps = [], [], 44, 52
        for k in range(steps + 1):
            t = k / steps
            r = wide * (1 - t) ** .62 * (1 + .25 * math.sin(7 * t + i))
            for s in range(sides):
                a = math.tau * s / sides
                p = Vector((math.cos(a), math.sin(a), 0))
                bump = noise.noise((p.x * 1.6 + 5 * i, p.y * 1.6, tall * t * 1.1)) * .62 + \
                    noise.noise((p.x * 2.6 + i, p.y * 2.6, tall * t * 1.9)) * .26
                q = p * max(r * (1 + bump), .002)
                points.append((x + q.x + .22 * tall * t * t * math.sin(2.1 * i), y + q.y, height(x, y) - .2 + (tall + .2) * t))
        faces = [(k * sides + s, k * sides + (s + 1) % sides, (k + 1) * sides + (s + 1) % sides, (k + 1) * sides + s)
                 for k in range(steps) for s in range(sides)]
        thing(f"Rock {i + 1}", points, faces, [rocks[i % 2]])
    return height


def kelp(height):
    """Ribbons in one mesh. Two shape keys a quarter of a turn apart make a wave that travels up."""
    points, faces, bends = [], [], []
    for i, (x, y) in enumerate([(-1.9, 2.3), (-1.65, 2.5), (-2.1, 2.65), (1.75, 2.2), (2.0, 2.45), (1.6, 2.6), (2.25, 2.1),
                                (-3.4, 1.0), (-3.6, 1.3), (3.3, .6), (3.55, .85), (3.1, .95), (-.2, 3.1), (.1, 3.3)]):
        tall, wide, turn, steps = rng.uniform(1.5, 3.1), rng.uniform(.05, .085), rng.uniform(0, math.tau), 26
        for k in range(steps + 1):
            t = k / steps
            half = wide * min(1, 5 * t + .3) * (1 - t ** 3) * (1 + .22 * math.sin(tall * t * 17 + i)) + .002
            twist = turn + 1.6 * t
            for s in (-1, 0, 1):
                points.append(Vector((x + s * half * math.cos(twist), y + s * half * math.sin(twist),
                                      height(x, y) - .05 + tall * t + .012 * (s == 0))))
                bends.append((.40 * t * t, 3.4 * t + .7 * i))
            if k:
                b = len(points) - 6
                faces += [(b, b + 1, b + 4, b + 3), (b + 1, b + 2, b + 5, b + 4)]
    o = thing("Kelp", points, faces, [material("Kelp", (.05, .15, .06), .5)])
    o.shape_key_add(name="Basis")
    for name, phase in (("Sway", 0), ("Sway later", math.pi / 2)):
        shape = o.shape_key_add(name=name)
        shape.slider_min = -1
        for v, p, (far, at) in zip(shape.data, points, bends):
            v.co = p + Vector((far * math.sin(at + phase), .5 * far * math.cos(1.3 * at + phase), 0))
        for frame in range(0, END + 2, 4):
            shape.value = math.sin(math.tau * frame / FPS / 4 + phase)
            shape.keyframe_insert("value", frame=frame)


def bubbles():
    glass = material("Bubble", (1, 1, 1), .02, glass=True)
    bpy.ops.mesh.primitive_uv_sphere_add(segments=20, ring_count=12, radius=1)
    first = bpy.context.object
    first.name = "Bubble"
    first.data.materials.append(glass)
    first.data.shade_smooth()
    for i in range(16):
        o = first if not i else bpy.data.objects.new(f"Bubble {i + 1}", first.data)
        if i:
            bpy.context.scene.collection.objects.link(o)
        size, x, y = rng.uniform(.010, .030), rng.uniform(-1.6, 2.2), rng.uniform(-.2, 1.7)
        o.scale = (size,) * 3
        z, speed = rng.uniform(-1.6, 1.6), .28 + 9 * size
        for frame in range(0, END + 2, 6):
            t = frame / FPS
            key(o, "location", frame, (x + .05 * math.sin(3 * t + i), y + .04 * math.cos(2.4 * t + 2 * i), z + speed * t))


# ---- light, water and cameras

def light(name, kind, at, aim, watts, color, **more):
    data = bpy.data.lights.new(name, kind)
    data.energy, data.color = watts, color
    for k, v in more.items():
        setattr(data, k, v)
    o = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(o)
    o.location = at
    if aim:
        o.rotation_euler = (Vector(aim) - Vector(at)).to_track_quat("-Z", "Y").to_euler()
    return o


def water():
    world = bpy.data.worlds.new("Deep water")
    bpy.context.scene.world = world
    tree = world.node_tree
    tree.nodes["Background"].inputs["Color"].default_value = (.010, .055, .085, 1)
    tree.nodes["Background"].inputs["Strength"].default_value = .55
    mist = tree.nodes.new("ShaderNodeVolumeScatter")
    mist.inputs["Color"].default_value = (.55, .85, 1, 1)
    mist.inputs["Density"].default_value = .11
    tree.links.new(mist.outputs["Volume"], tree.nodes["World Output"].inputs["Volume"])
    light("Surface", "AREA", (-1.2, 2.6, 5.4), (.1, .2, 0), 420, (.24, .62, 1), shape="RECTANGLE", size=3.4, size_y=2.2)
    light("Behind", "SPOT", (-3.4, 2.6, 2.2), (-.2, 0, .1), 330, (.16, .72, .95), spot_size=math.radians(52), spot_blend=.6,
          shadow_soft_size=.25)
    light("Front", "AREA", (1.6, -3.4, 2.6), (.3, 0, .1), 95, (.42, .74, 1), shape="DISK", size=2.4)
    light("Dusk", "SUN", (0, 0, 6), (.8, .9, 0), .10, (.35, .65, 1), angle=math.radians(12))


def cameras(rig):
    scene = bpy.context.scene

    def camera(name, lens, stops, focus):
        data = bpy.data.cameras.new(name)
        data.lens, data.dof.use_dof, data.dof.aperture_fstop, data.dof.focus_object = lens, True, stops, focus
        o = bpy.data.objects.new(name, data)
        scene.collection.objects.link(o)
        o.rotation_mode = "QUATERNION"
        return o

    def path(o, frames, places, aims):
        for frame in frames:
            u = float(smooth((frame - frames[0]) / (frames[-1] - frames[0])))
            at, aim = Vector(places[0]).lerp(Vector(places[1]), u), Vector(aims[0]).lerp(Vector(aims[1]), u)
            key(o, "location", frame, at)
            key(o, "rotation_quaternion", frame, (aim - at).to_track_quat("-Z", "Y"))
    eye = bpy.data.objects.new("Eye", None)
    scene.collection.objects.link(eye)
    eye.parent, eye.location = rig, (.45, -.34, .22)
    wide, close = camera("Wide", 38, 2.8, eye), camera("Close", 44, 2.0, eye)
    cutting = int(FPS * 3.4)
    path(wide, range(0, END + 2, 4), [(3.3, -3.5, .75), (2.35, -3.15, .42)], [(.30, 0, .18), (.34, 0, .20)])
    path(close, range(0, END + 2, 4), [(3.10, -2.10, .22), (2.80, -1.90, .12)], [(.66, 0, .24), (.72, 0, .23)])
    for frame, o in ((1, wide), (cutting + 1, close)):
        scene.timeline_markers.new(o.name, frame=frame).camera = o
    scene.camera = wide


def build():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.fps, scene.frame_start, scene.frame_end = FPS, 1, END
    scene.render.resolution_x, scene.render.resolution_y = 1920, 1080
    scene.render.use_motion_blur = True
    scene.view_settings.exposure = .4
    rig = anglerfish()
    small_fish(rig)
    kelp(seabed())
    bubbles()
    water()
    cameras(rig)
    scene.frame_set(1)


if __name__ == "__main__":
    build()
    if "--" in sys.argv:
        file = pathlib.Path(sys.argv[sys.argv.index("--") + 1]).resolve()
        bpy.ops.wm.save_as_mainfile(filepath=str(file))
        print(f"Saved {file}")
