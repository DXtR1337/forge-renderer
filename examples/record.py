#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Write one recorded shot: a lamplighter lifts her lantern above a town at night. See docs/record.md.

Bones, shapes on top of them, a face painted as a map, a prop in her hand and a painted set, made from
nothing but the Python standard library.

python examples/record.py night
forge render --record night/ujecia/lamplighter.json --path ink --start 40 --out drawn.png
forge render --record night/ujecia/lamplighter.json --path packed --spp 64 --start 40 --out traced.png
"""

import argparse
import json
import math
import struct
import zlib
from array import array
from pathlib import Path

FRAMES = 48
TAU = 2 * math.pi
GROUPS = ["cialo", "twarz", "oko", "wlosy", "brwi"]
# field: group, colour, how strong the light from behind draws its edge
FIELDS = {
    "tlo": ("cialo", "#000000", 0), "skora": ("twarz", "#f0bd9c", 1.2), "wlosy": ("wlosy", "#a4472c", 1.35),
    "brwi": ("brwi", "#5a2418", .4), "bialko": ("oko", "#f6f1e6", 0), "teczowka": ("oko", "#2f7f86", 0),
    "zrenica": ("oko", "#10262b", 0), "blik": ("oko", "#ffffff", 0), "jama": ("oko", "#6d1f26", 0),
    "jezyk": ("oko", "#d9726c", 0), "rzesy": ("oko", "#3a1712", 0), "policzek": ("twarz", "#ec957c", 1),
    "szyja": ("twarz", "#f0bd9c", 1), "plaszcz": ("cialo", "#2f6173", 1), "lamowka": ("cialo", "#d8c49a", 1),
    "guzik": ("cialo", "#c98a3a", .5), "szalik": ("cialo", "#d99a2b", 1.1), "pasek": ("cialo", "#b9741f", 1),
    "rekawiczka": ("cialo", "#8f3b34", 1.1), "spodnie": ("cialo", "#3a3440", 1), "buty": ("cialo", "#4a2c22", 1),
    "spinka": ("cialo", "#ffd976", .5), "haft": ("cialo", "#d8c49a", 1),
}
NAMES = list(FIELDS) + [""] * (64 - len(FIELDS))
NR = {n: i for i, n in enumerate(NAMES) if n}
BONES = ["root", "chest", "head", "arm_R", "fore_R", "hand_R", "arm_L", "fore_L", "hand_L"]
PIVOTS = [(0, 0, 0), (0, 0, .62), (0, .01, 1.07), (-.135, .01, .985), (-.262, -.005, .845), (-.372, -.02, .715),
          (.135, .01, .985), (.262, -.005, .845), (.372, -.02, .715)]
PARENTS = [-1, 0, 1, 1, 3, 4, 1, 6, 7]
SKULL, RADII = (0., 0., 1.27), (.168, .160, .182)  # the head, and the egg that its light falls on
FACE = dict(z0=1.05, z1=1.46, kat=1.5, prom=.165, os=0., sz=0., dol=1.098, w=640, h=530)


def add(a, b, s=1.):
    return tuple(x + y * s for x, y in zip(a, b))


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]


def unit(a):
    size = math.sqrt(dot(a, a)) or 1.
    return tuple(x / size for x in a)


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def ease(a, b, x):
    x = min(1., max(0., (x - a) / (b - a)))
    return x * x * (3 - 2 * x)


def rgb(text):
    return tuple(int(text[i:i + 2], 16) / 255 for i in (1, 3, 5))


def turn(axis, angle, pivot=(0, 0, 0)):  # three rows of four
    x, y, z = unit(axis)
    c, s = math.cos(angle), math.sin(angle)
    r = [[c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
         [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
         [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)]]
    return [(*row, p - dot(row, pivot)) for row, p in zip(r, pivot)]


def times(a, b):
    b = [*b, (0, 0, 0, 1)]
    return [tuple(sum(row[k] * b[k][j] for k in range(4)) for j in range(4)) for row in a]


def apply(m, p):
    return tuple(dot(row[:3], p) + row[3] for row in m)


def png(width, height, channels, pixels):
    def part(name, body):
        return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))
    rows = b"".join(b"\0" + bytes(pixels[y * width * channels:(y + 1) * width * channels]) for y in range(height))
    head = struct.pack(">2I5B", width, height, 8, 2 if channels == 3 else 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", head) + part(b"IDAT", zlib.compress(rows, 6)) + part(b"IEND", b"")


class Store:
    """The block of numbers next to a JSON file, and the index that says what lies where."""
    KINDS = {"f": "float32", "B": "uint8", "b": "int8", "h": "int16", "I": "uint32"}

    def __init__(self):
        self.bytes, self.index = bytearray(), {}

    def put(self, name, kind, shape, values):
        body = bytes(values) if kind == "B" else array(kind, values).tobytes()
        assert len(body) == struct.calcsize(kind) * math.prod(shape), name
        self.bytes += b"\0" * (-len(self.bytes) % 16)
        self.index[name] = [len(self.bytes), self.KINDS[kind], list(shape)]
        self.bytes += body

    def save(self, path, info):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.with_suffix(".bin").write_bytes(self.bytes)
        path.write_text(json.dumps({**info, "spis": self.index}, ensure_ascii=False), "utf-8")


class Mesh:
    def __init__(self):
        self.points, self.weights, self.faces = [], [], []  # a face: three corners, field, its flags

    def grid(self, rows, field, weigh, loop=True, **flags):
        # Rows of points become a surface. A row of one point closes it.
        first = []
        for row in rows:
            first.append(len(self.points))
            self.points += row
            self.weights += [weigh(p) for p in row]
        for i in range(len(rows) - 1):
            n = max(len(rows[i]), len(rows[i + 1]))
            for j in range(n if loop else n - 1):
                def at(row, k):
                    size = len(rows[row])
                    return first[row] + (k % size if loop else min(k, size - 1))
                a, b, c, d = at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i + 1, j)
                for t in ((a, b, c), (a, c, d)):
                    if len({self.points[q] for q in t}) == 3:
                        middle = tuple(sum(self.points[q][k] for q in t) / 3 for k in range(3))
                        self.faces.append((t, field(middle, i, j) if callable(field) else field, flags))

    def lathe(self, outline, sides, field, weigh, fold=None, **flags):
        def ring(r, z, y=0.):
            if r < 1e-6:
                return [(0., y, z)]
            out = []
            for k in range(sides):
                a = TAU * k / sides
                s = r * (1 + (fold(a, z) if fold else 0))
                out.append((s * math.sin(a), y - .86 * s * math.cos(a), z))
            return out
        self.grid([ring(*o) for o in outline], field, weigh, **flags)

    def tube(self, path, wide, thick, side, sides, field, weigh, **flags):
        # Swept along a path; `side(i)` is the direction in which it is wide.
        rows = []
        for i, p in enumerate(path):
            way = unit(add(path[min(i + 1, len(path) - 1)], path[max(i - 1, 0)], -1))
            u = side(i) if callable(side) else side
            u = unit(add(u, way, -dot(u, way)))
            v = cross(way, u)
            if wide[i] < 1e-6:
                rows.append([p])
                continue
            rows.append([add(add(p, u, wide[i] * math.cos(TAU * k / sides)), v, thick[i] * math.sin(TAU * k / sides))
                         for k in range(sides)])
        self.grid(rows, field, weigh, **flags)

    def ball(self, centre, radii, field, weigh, sides=24, low=-90, high=90, shape=lambda p: p, **flags):
        rows, steps = [], sides // 2
        for i in range(steps + 1):
            e = math.radians(low + (high - low) * i / steps)
            r = math.cos(e)
            ring = [(0., 0., math.sin(e))] if r < 1e-6 else [
                (r * math.sin(TAU * k / sides), -r * math.cos(TAU * k / sides), math.sin(e)) for k in range(sides)]
            rows.append([shape(tuple(c + q * s for c, q, s in zip(centre, p, radii))) for p in ring])
        self.grid(rows, field, weigh, **flags)

    def normals(self):
        # One normal for every place, also where two parts of the mesh only touch.
        same, weld, sums = {}, [], []
        for p in self.points:
            key = tuple(round(x, 5) for x in p)
            if key not in same:
                same[key] = len(sums)
                sums.append([0., 0., 0.])
            weld.append(same[key])
        for t, *_ in self.faces:
            a, b, c = (self.points[q] for q in t)
            n = cross(add(b, a, -1), add(c, a, -1))
            for q in t:
                for k in range(3):
                    sums[weld[q]][k] += n[k]
        first = [0] * len(sums)
        for i, w in reversed(list(enumerate(weld))):
            first[w] = i
        return weld, first, [unit(n) for n in sums]


def bones(**share):
    return [(BONES.index(n), w) for n, w in share.items() if w > .002]


def on_body(p):
    up = ease(.5, .8, p[2])
    return bones(root=1 - up, chest=up)


def on_arm(sign):
    side = "R" if sign < 0 else "L"

    def weigh(p):
        x = abs(p[0])
        upper, fore, hand = ease(.10, .165, x), ease(.225, .30, x), ease(.350, .385, x)
        return bones(chest=1 - upper, **{"arm_" + side: upper * (1 - fore), "fore_" + side: fore * (1 - hand),
                                         "hand_" + side: hand})
    return weigh


def figure():
    m = Mesh()

    def on_head(p):
        return bones(head=1)

    # Legs and boots, then the coat with its folds, the trim along the hem and the front, the buttons.
    for s in (-1, 1):
        m.tube([(s * .062, 0, z) for z in (.60, .40, .22, .12)], [.052, .047, .043, .043], [.052, .047, .043, .043],
               (1, 0, 0), 16, "spodnie", lambda p: bones(root=1))
        m.tube([(s * .062, 0, .20), (s * .062, 0, .12), (s * .063, -.012, .055), (s * .064, -.02, .012)],
               [.056, .054, .060, .062], [.056, .056, .082, .088], (1, 0, 0), 18, "buty", lambda p: bones(root=1))
        m.ball((s * .064, -.02, .012), (.062, .088, .012), "buty", lambda p: bones(root=1), 18)

    def coat(p, i, j):  # a band along the hem and one down the front, embroidery above the hem
        if i < 3 or j in (0, 71):
            return "lamowka"
        return "tablica" if i < 5 else "plaszcz"

    def folds(a, z):
        return .055 * (1 - ease(.36, .78, z)) * math.sin(5 * a + 1.1) + .02 * (1 - ease(.36, .6, z)) * math.sin(9 * a)
    profile = [(.150, .372), (.236, .338), (.240, .342), (.236, .365), (.222, .43), (.211, .475), (.200, .52), (.178, .62),
               (.160, .71), (.150, .79), (.148, .86), (.150, .92), (.146, .97), (.128, 1.012), (.090, 1.045),
               (.060, 1.06)]
    m.lathe(profile, 72, coat, on_body, folds)
    for z in (.62, .72, .82, .92):
        front = -.86 * next(a[0] + (b[0] - a[0]) * (z - a[1]) / (b[1] - a[1])
                            for a, b in zip(profile[3:], profile[4:]) if a[1] <= z <= b[1])
        m.ball((.036, front + .003, z), (.0125, .008, .0125), "guzik", on_body, 14)

    for s in (-1, 1):
        w = on_arm(s)
        shoulder, elbow, wrist = ((s * abs(PIVOTS[i][0]), *PIVOTS[i][1:]) for i in (3, 4, 5))
        way = unit(add(wrist, elbow, -1))
        path = [add(shoulder, (-s * .045, 0, .012)), shoulder, mix(shoulder, elbow, .35), mix(shoulder, elbow, .7),
                elbow, mix(elbow, wrist, .3), mix(elbow, wrist, .6), mix(elbow, wrist, .9)]
        size = [.040, .056, .056, .053, .051, .052, .057, .062]
        m.tube(path, size, size, (0, 1, 0), 24, "plaszcz", w)
        cuff = [mix(elbow, wrist, t) for t in (.80, .82, .95, .97, .93)]
        m.tube(cuff, [.060, .067, .070, .066, .040], [.060, .067, .070, .066, .040], (0, 1, 0), 24, "lamowka", w)
        # A mitten closed around a handle: the palm, the folded fingers and the thumb across them.
        m.tube([mix(elbow, wrist, t) for t in (.84, .95, 1.03)], [.030, .032, .036], [.030, .032, .036], (0, 1, 0), 18,
               "rekawiczka", w, dlon=1 if s < 0 else 9)
        palm = add(wrist, way, .034)
        if s < 0:
            m.ball(palm, (.049, .047, .052), "rekawiczka", w, 24, dlon=1)
        else:  # the other hand hangs: a palm that ends in the soft bag of the four fingers
            bag = [add(add(wrist, way, q), (0, -.006, 0)) for q in (-.004, .012, .034, .060, .084, .102, .112, .115)]
            m.tube(bag, [.034, .042, .048, .048, .042, .030, .015, 0], [.030, .034, .036, .034, .029, .021, .010, 0],
                   (0, -1, .35), 20, "rekawiczka", w, dlon=9)
        steps = ((.018, -.030, .036), (.004, -.049, .026), (-.012, -.056, .008), (-.024, -.052, -.010),
                 (-.030, -.045, -.022)) if s < 0 else (
            (-.020, -.028, .034), (-.036, -.040, .014), (-.042, -.044, -.010), (-.040, -.044, -.032), (-.036, -.042, -.046))
        thumb = [add(palm, q) for q in steps]
        m.tube(thumb, [.010, .0165, .0175, .015, 0], [.010, .015, .016, .013, 0], (0, 0, 1) if s < 0 else (0, 1, 0), 14,
               "rekawiczka", w, dlon=2 if s < 0 else 10)

    # Scarf: a thick ring that leans, and one end that hangs down over the coat.
    ring = []
    for i in range(14):
        a = TAU * i / 14
        ring.append((.098 + .034 * math.cos(a), 1.055 + .036 * math.sin(a)))
    m.grid([[(r * math.sin(TAU * k / 40) * 1.06, -.95 * r * math.cos(TAU * k / 40),
              z + .012 * math.sin(TAU * k / 40 + .6) + .005 * math.sin(3 * TAU * k / 40))
             for k in range(40)] for r, z in ring + ring[:1]], "szalik", on_body)
    tail = [(-.050, -.118, 1.050), (-.066, -.150, 1.000), (-.074, -.152, .930), (-.079, -.158, .860), (-.081, -.161, .828),
            (-.082, -.164, .800), (-.083, -.167, .772), (-.084, -.171, .744), (-.085, -.174, .720), (-.085, -.174, .716)]
    m.tube(tail, [.022, .038, .041, .044, .045, .046, .047, .048, .048, 0], [.012, .013, .012, .011, .011, .010, .010, .010, .009, 0],
           (1, 0, 0), 16, lambda p, i, j: "pasek" if i in (4, 6, 8) else "szalik", on_body)

    # Neck and head. The chin is narrower than the forehead and the nose is a small bump.
    m.tube([(0, .01, z) for z in (1.03, 1.08, 1.13, 1.17)], [.052] * 4, [.052] * 4, (1, 0, 0), 24, "skora",
           lambda p: bones(chest=1 - ease(1.05, 1.12, p[2]), head=ease(1.05, 1.12, p[2])), glowa=1)

    def skull(p):
        x, y, z = p
        low = ease(0, 1, (SKULL[2] - .02 - z) / .17)
        x, y = x * (1 - .30 * low), y * (1 - .12 * low) - .012 * low
        if y < 0:
            y -= .019 * math.exp(-(x / .013) ** 2 - ((z - 1.216) / (.013 if z < 1.216 else .024)) ** 2)
        return x, y, z
    m.ball(SKULL, RADII, "skora", on_head, 72, shape=skull, twarz=1, glowa=1)
    for s in (-1, 1):
        m.ball((s * .158, .012, 1.235), (.016, .028, .038), "skora", on_head, 16, glowa=1)

    # Hair: a cap down to the hairline, then locks with pointed ends that lie on it.
    def shell(azimuth, height, lift):
        a, e = math.radians(azimuth), math.radians(height)
        out = (math.cos(e) * math.sin(a), -math.cos(e) * math.cos(a), math.sin(e))
        return tuple(c + (r + lift) * q for c, r, q in zip(SKULL, RADII, out))

    def hairline(azimuth):  # its height as an angle: over the forehead at the front, down to the neck behind
        front = (1 + math.cos(math.radians(azimuth))) / 2
        return -38 + 80 * ease(.30, .92, front)
    m.grid([[shell(q * 5, hairline(q * 5) + (90 - hairline(q * 5)) * (i / 20), .004 + .015 * ease(0, .25, i / 20))
             for q in range(72)] if i < 20 else [shell(0, 90, .019)] for i in range(21)], "wlosy", on_head, glowa=1)

    def lock(azimuth, start, end, wide, lift, sweep=0., flick=0., n=13):
        path = []
        for i in range(n):
            t = i / (n - 1)
            height = start + (end - start) * t
            below = min(0., height + 8)  # past the widest place a lock falls straight down
            p = shell(azimuth + sweep * t * t, max(height, -8), lift + .012 * math.sin(math.pi * min(1, t * 1.15)))
            out = unit((p[0] - SKULL[0], p[1] - SKULL[1], 0))
            path.append(add(add(p, (0, 0, .0032 * below)), out, flick * ease(.55, 1, t)))
        size = [wide * (.45 + .55 * ease(0, .35, i / (n - 1))) * (1 - ease(.45, 1.02, i / (n - 1))) for i in range(n)]
        size[-1] = 0
        m.tube(path, size, [.30 * s + .003 for s in size], lambda i: cross((0, 0, 1), add(path[i], SKULL, -1)), 12,
               "wlosy", on_head, glowa=1)
    for azimuth, start, end, wide, lift, sweep, flick in (
            (-72, 58, -34, .052, .016, -4, .010), (72, 58, -34, .052, .016, 4, .010),
            (-104, 52, -46, .056, .014, -6, .022), (104, 52, -46, .056, .014, 6, .022),
            (-136, 48, -44, .058, .012, -6, .026), (136, 48, -44, .058, .012, 6, .026),
            (-164, 48, -46, .056, .012, -4, .024), (168, 48, -42, .056, .012, 4, .030),
            (-44, 74, 17, .044, .020, -14, .004), (-22, 78, 13, .046, .024, -13, .003), (2, 80, 19, .042, .027, -11, .003),
            (24, 78, 14, .044, .023, 9, .003), (46, 74, 18, .042, .019, 14, .004)):
        lock(azimuth, start, end, wide, lift, sweep, flick)
    # One lock stands up on the crown, and a star holds the hair on the left.
    m.tube([(.012, .03, 1.440), (.0, .02, 1.476), (.006, .0, 1.506), (.032, -.018, 1.526), (.066, -.03, 1.522),
            (.090, -.036, 1.502)], [.030, .025, .021, .016, .009, 0], [.016, .015, .013, .010, .006, 0], (1, 0, 0), 14,
           "wlosy", on_head, glowa=1)
    c = shell(57, 14, .040)
    out, side = unit(add(c, SKULL, -1)), unit(cross((0, 0, 1), add(c, SKULL, -1)))
    up = cross(out, side)
    star = [add(add(c, side, (.0125 if k % 2 else .027) * math.sin(TAU * k / 10)), up,
                (.0125 if k % 2 else .027) * math.cos(TAU * k / 10)) for k in range(10)]
    m.grid([[add(p, out, -.012) for p in star], star, [add(c, out, .007)]], "spinka", on_head, glowa=1)
    return m


def lantern():
    # Hangs from the point where it is held, which is the origin of its mesh.
    m, still = Mesh(), lambda p: [(0, 1.)]
    arc = [(.040 * math.sin(a), 0, -.045 + .045 * math.cos(a) if math.cos(a) > 0 else -.045 + .040 * math.cos(a))
           for a in (math.radians(q) for q in range(-150, 151, 20))]
    m.tube(arc, [.0045] * len(arc), [.0045] * len(arc), (0, 1, 0), 10, "zelazo", still)
    m.lathe([(0, -.066), (.012, -.068), (.014, -.080), (.030, -.092), (.062, -.112), (.066, -.120), (.060, -.124),
             (0, -.124)], 8, "zelazo", still)
    m.lathe([(.046, -.122), (.052, -.140), (.052, -.215), (.046, -.232)], 8, "szklo", still)
    m.lathe([(0, -.230), (.060, -.230), (.066, -.236), (.066, -.250), (.050, -.258), (0, -.258)], 8, "zelazo", still)
    for k in range(8):
        a = TAU * k / 8
        x, y = .0535 * math.sin(a), -.86 * .0535 * math.cos(a)
        m.tube([(x, y, -.122), (x, y, -.234)], [.0042] * 2, [.0042] * 2, (1, 0, 0), 8, "zelazo", still)
    return m


def face(time, blink, smile):
    """The face as a map around a cylinder: field + 1 (128: no stroke at its edge), tone, stroke."""
    w, h = FACE["w"], FACE["h"]
    wide = 2 * FACE["kat"] * FACE["prom"]
    image = bytearray(w * h * 3)
    dense = w / wide

    def paint(x0, x1, z0, z1, inside, field, tone=None, stroke=False, over=None):
        # x runs along the skin, z up, both in metres.
        allowed = over and {NR[n] + 1 for n in over}
        for y in range(max(0, int((FACE["z1"] - z1) * dense)), min(h, int((FACE["z1"] - z0) * dense) + 1)):
            z = FACE["z1"] - (y + .5) / dense
            for x in range(max(0, int((x0 + wide / 2) * dense)), min(w, int((x1 + wide / 2) * dense) + 1)):
                u = (x + .5) / dense - wide / 2
                at = 3 * (y * w + x)
                if not inside(u, z) or allowed and (image[at] & 127) not in allowed:
                    continue
                if stroke:
                    image[at] = image[at] or NR["skora"] + 1
                    image[at + 2] = 255
                    continue
                image[at] = NR[field] + 1 | 128
                image[at + 1] = 0 if tone is None else int((tone + 1.25) * 98 + 1)
    ground = NR["skora"] + 1
    for i in range(0, len(image), 3):
        image[i] = ground

    for s in (-1, 1):
        cx, cz, rx, rz = s * .066, 1.243, .0290, .0335 * (1 - .93 * blink)
        cheek = (s * .099, 1.188)
        paint(cheek[0] - .03, cheek[0] + .03, 1.16, 1.22,
              lambda u, z: ((u - cheek[0]) / .026) ** 2 + ((z - cheek[1]) / .015) ** 2 < 1, "policzek", .6)

        def eye(u, z, grow=0.):
            x, y = (u - cx) / (rx + grow), (z - cz) / (rz + grow)
            return abs(x) ** 2.4 + abs(y) ** (2. if y > 0 else 2.6) < 1
        if blink < .8:
            paint(cx - .04, cx + .04, cz - .05, cz + .05, eye, "bialko", .6)
            look = cx + .004 - .010 * ease(8, 30, time)
            for field, r, dx, dz in (("teczowka", .0205, 0, .002), ("zrenica", .0115, 0, .003), ("blik", .0062, -.008, .012),
                                     ("blik", .0030, .009, -.007)):
                paint(cx - .04, cx + .04, cz - .05, cz + .05,
                      lambda u, z: ((u - look - dx) / r) ** 2 + ((z - cz - dz) / r / 1.22) ** 2 < 1, field, .6,
                      over=("bialko", "teczowka", "zrenica"))
            paint(cx - .04, cx + .04, cz, cz + .05, lambda u, z: z > cz + rz * .52, "bialko", -.3, over=("bialko",))

        def lash(u, z):  # the upper lid: thick in the middle, with a wing on the outer side
            x = (u - cx) / rx * s
            if not -1.02 < x < 1.32:
                return False
            top = cz + (rz * math.sqrt(max(0., 1 - min(1, abs(x)) ** 2.4)) if blink < .8 else -.004 - .006 * (1 - x * x))
            thick = .0052 * (1.02 + x) * (1.32 - x) ** .6
            return top - .0012 + .010 * max(0., x - .92) <= z <= top + thick + .010 * max(0., x - .92)
        paint(cx - .045, cx + .045, cz - .05, cz + .06, lash, "rzesy", .6)
        paint(cx - .03, cx + .03, cz - .045, cz, lambda u, z: abs(math.hypot((u - cx) / rx, (z - cz) / max(rz, .004)) - 1.03) < .035 and
              z < cz - .55 * rz, "skora", stroke=True, over=("skora", "policzek"))
        lift = .006 * smile

        def brow(u, z):
            x = (u - s * .034) * s / .058
            if not 0 < x < 1:
                return False
            middle = 1.302 + lift + .011 * math.sin(math.pi * (.15 + .75 * x)) - .003 * x
            return abs(z - middle) < .0046 * (1 - x) ** .55 * min(1, x * 6) + .0009
        paint(s * .066 - .05, s * .066 + .05, 1.28, 1.34, brow, "brwi", .6)
    # The mouth opens with the smile; its corners rise.
    half, deep = .021 + .009 * smile, .002 + .017 * smile

    def mouth(u, z):
        x = u / half
        line = 1.158 + .008 * x * x * (.4 + smile)
        return abs(x) < 1 and line - deep * (1 - x * x) ** .8 < z < line
    if smile > .15:
        paint(-.04, .04, 1.12, 1.18, mouth, "jama", .6)
        paint(-.04, .04, 1.12, 1.18, lambda u, z: (u / .017) ** 2 + ((z - 1.158 + deep) / (.55 * deep)) ** 2 < 1, "jezyk",
              .6, over=("jama",))
    paint(-.04, .04, 1.12, 1.18, lambda u, z: abs(u) < half * 1.05 and
          abs(z - 1.158 - .008 * (u / half) ** 2 * (.4 + smile)) < .0013, "skora", stroke=True, over=("skora",))
    paint(-.02, .02, 1.19, 1.21, lambda u, z: abs(math.hypot(u, (z - 1.211) * 1.2) - .009) < .0009 and z < 1.2055 and
          u > -.003, "skora", stroke=True, over=("skora",))
    return bytes(image)


def change(base, image):
    # Only what differs from the first map: zeros mean the same, a lone 127 that there is nothing.
    out = bytearray(len(base))
    for i in range(0, len(base), 3):
        if image[i:i + 3] != base[i:i + 3]:
            out[i:i + 3] = image[i:i + 3] if image[i] else b"\x7f\0\0"
    return bytes(out)


def noise(x, seed=0):
    def value(i):
        return (math.sin(i * 127.1 + seed * 311.7) * 43758.5453) % 1
    i = math.floor(x)
    return value(i) + (value(i + 1) - value(i)) * ease(0, 1, x - i)


def card(width, height, box, paint):
    """A painting: `paint` takes metres and gives colour and cover."""
    x0, x1, y0, y1 = box
    out = bytearray()
    for j in range(height):
        y = y1 - (j + .5) / height * (y1 - y0)
        for i in range(width):
            color, cover = paint(x0 + (i + .5) / width * (x1 - x0), y)
            out += bytes((*(round(255 * min(1, max(0, c))) for c in color), round(255 * min(1, max(0, cover)))))
    return png(width, height, 4, out), list(box)


def town(x, y, step, seed, low, high, wall, roof, light):
    # A row of houses with pointed roofs. Some windows are lit.
    i = math.floor(x / step)
    r = [(math.sin((i + seed) * q) * 43758.5453) % 1 for q in (12.99, 78.23, 37.72, 9.17)]
    f = x / step - i
    eaves, peak = low + (high - low) * r[0], step * (.55 + .5 * r[1])
    top = eaves + peak * (1 - abs(2 * f - 1))
    if .68 < f < .80 and r[3] > .4:  # a chimney
        top = max(top, eaves + peak * .78)
    cover = (top - y) / .02 + .5
    if y > eaves + .02:
        return mix(roof, wall, .25 * ease(.5, .52, f)), cover
    u, v = f * 4 % 1, (y - low) / .42 % 1
    column, floor = int(f * 4), int((y - low) / .42 + 50)
    lit = (math.sin((i * 7 + column * 3 + floor * 5 + seed) * 91.7) * 43758.5453) % 1 > .62
    if .25 < u < .75 and .2 < v < .75 and column in (0, 1, 2, 3):
        return (light if lit else mix(wall, (0, 0, 0), .35)), cover
    return mix(wall, roof, .25 * ease(eaves - .3, eaves, y)), cover


def paintings():
    def hills(x, y):
        top = 1.3 + 1.6 * noise(x * .16, 3) + .5 * noise(x * .5, 5)
        return mix(rgb("#1c2d52"), rgb("#2a4169"), ease(-1, 2.2, y)), (top - y) / .03 + .5

    def snow(x, y):
        return mix(rgb("#7f94c4"), rgb("#4a5f97"), ease(-1.2, 1.4, y) + .10 * noise(x * 3, 2) * noise(y * 5, 4)), 1

    def wall(x, y):
        top = .02 * noise(x * 6, 9)
        if y > .52 + top:
            return mix(rgb("#8fa3d2"), rgb("#c2cfee"), ease(.52, .60, y)), (.60 + top - y) / .004 + .5
        row = math.floor(y / .13)
        u, v = (x / .30 + .5 * (row % 2)) % 1, y / .13 % 1
        stone = noise(math.floor(x / .30 + .5 * (row % 2)) * 3.7 + row * 11.3, 6)
        seam = min(u * .30, (1 - u) * .30, v * .13, (1 - v) * .13) < .006
        return (rgb("#1b2747") if seam else mix(rgb("#2c3c66"), rgb("#3a4d7c"), stone)), 1
    warm = rgb("#ffc46b")
    return {
        "hills": card(512, 128, (-14, 14, -1, 4), hills),
        "far": card(1024, 256, (-9, 9, -.5, 4), lambda x, y: town(
            x, y, .95, 4, .9, 1.7, rgb("#26375f"), rgb("#1b294b"), mix(warm, rgb("#26375f"), .25))),
        "near": card(1024, 288, (-6, 6, -.5, 3.5), lambda x, y: town(
            x + .2, y, 1.25, 11, .7, 1.5, rgb("#2b355c"), rgb("#1a2140"), warm)),
        "snow": card(256, 128, (-9, 9, -3, 9), snow),
        "wall": card(768, 192, (-3, 3, -.1, .65), wall),
    }


def write(folder, frames=FRAMES):
    folder = Path(folder)
    actor, shape, shot = Store(), Store(), Store()

    # What never changes about her.
    m = figure()
    weld, first, normals = m.normals()
    n, count = len(m.points), len(m.faces)
    actor.put("spoczynek", "f", (n, 3), (x for p in m.points for x in p))
    ids, shares = [], []
    for w in m.weights:
        w = sorted(w, key=lambda q: -q[1])[:4]
        total = sum(q[1] for q in w)
        part = [round(255 * q[1] / total) for q in w]
        part[0] += 255 - sum(part)
        ids += [q[0] for q in w] + [0] * (4 - len(w))
        shares += part + [0] * (4 - len(w))
    actor.put("kosci_nr", "B", (n, 4), ids)
    actor.put("kosci_waga", "B", (n, 4), shares)
    # The hem of her coat takes its fields from a small picture that is laid on by UV: embroidered diamonds.
    actor.put("uv", "f", (n, 2), (x for p in m.points for x in (
        abs(math.atan2(p[0], -p[1])) / TAU * 14, min(.99, max(0., (p[2] - .36) / .16)))))
    actor.put("spaw", "I", (n,), weld)
    actor.put("trojkaty", "I", (count, 3), (q for f in m.faces for q in f[0]))
    actor.put("reprezentant", "I", (len(first),), first)
    for flag in ("twarz", "glowa", "dlon"):
        actor.put(flag, "B", (count,), (f[2].get(flag, 0) for f in m.faces))
    actor.put("pole", "h", (count,), (NR.get(f[1], -1) for f in m.faces))  # -1: look into the first picture
    actor.put("tablica", "B", (1, 64, 64), (
        NR["haft" if .10 < abs(x - 31.5) / 26 + abs(y - 28) / 16 < .55 or .85 < abs(x - 31.5) / 26 + abs(y - 28) / 16 < 1.1
           else "plaszcz"] for y in range(64) for x in range(64)))
    # How strong a stroke between two fields is: full between things, thin where a patch of paint ends.
    def stroke(a, b):
        both = {NAMES[a], NAMES[b]}
        if a == b or both <= {"skora", "policzek", "szyja"} or both <= {"plaszcz", "haft"}:
            return 0
        return 165 if both <= {"szalik", "pasek"} else 255
    pairs = [stroke(a, b) for a in range(64) for b in range(64)]
    actor.put("wagi_kresek", "B", (64, 64), pairs)
    chin = FACE["dol"]
    actor.save(folder / "aktorzy" / "lamplighter.json", dict(
        id="lamplighter", nazwa="Lamplighter", skala=1, kosci=BONES, rodzice=PARENTS, pola=NAMES, grupy=GROUPS,
        grupa=[GROUPS.index(FIELDS[x][0]) if x else 0 for x in NAMES],
        # A field may name its light, shade and deep shade instead of one colour.
        barwy={x: [f[1], "#5c3a3c", "#2c1c2c"] if x == "guzik" else f[1] for x, f in FIELDS.items()},
        swieci=[], rim=[FIELDS[x][2] if x else 0 for x in NAMES], skoki=[[0, 0, 0]] * 64, blask=None, wyspa_twarzy=.3,
        uprosc=0, zastepcza=dict(srodek=SKULL, promien=RADII, ile=.85, dol=chin),
        malarz=dict(szyja=dict(zuchwa=[chin + .10 * (1 - i / 31) ** 2 + .004 for i in range(32)]))))

    # Two shapes on top of the bones: she breathes in, and her hair sways. The unit is one step of a byte.
    places = [m.points[i] for i in first]
    hair = {weld[q] for f in m.faces if f[1] in ("wlosy", "spinka") for q in f[0]}
    breath = [(127 * p[0] / .16, 127 * min(0., p[1]) / .14, 30, 0) if .70 < p[2] < 1.0 and abs(p[0]) < .16 else (0,) * 4
              for p in places]
    sway = [(127 * ease(0, 1, (1.30 - p[2]) / .20), 0, 0, 0) if i in hair else (0,) * 4 for i, p in enumerate(places)]
    size = len(first)
    shape.put("ksztalt_srednia", "f", (size, 4), (x for i in range(size) for x in (0, 0, 0, 1 if i in hair else 0)))
    shape.put("normalne_srednia", "f", (size, 4), (x for q in normals for x in (*q, 0)))
    shape.put("ksztalt_baza", "b", (2, size, 4), (max(-127, min(127, round(x))) for s in (breath, sway) for q in s for x in q))
    shape.put("normalne_baza", "b", (1, size, 4), [0] * (4 * size))
    shape.save(folder / "aktorzy" / "lamplighter-example.baza.json", dict(aktor="lamplighter"))

    # The lantern in her hand.
    prop = lantern()
    weld, first, normals = prop.normals()
    parts = ["zelazo", "szklo"]
    shot.put("lantern.P", "f", (len(prop.points), 3), (x for p in prop.points for x in p))
    shot.put("lantern.N", "f", (len(prop.points), 3), (x for w in weld for x in normals[w]))
    shot.put("lantern.T", "I", (len(prop.faces), 3), (q for f in prop.faces for q in f[0]))
    shot.put("lantern.pole", "B", (len(prop.faces),), (parts.index(f[1]) for f in prop.faces))

    # Light: hers comes from the lantern, the set has the moon behind it.
    def tones(colours, light, shade, deep, shines=()):
        out = []
        for i, c in enumerate(colours):
            for f in (light, shade, deep):
                out += [round(255 * min(1, x * (1 if i in shines else y))) for x, y in zip(rgb(c), f)]
        return out
    glow, shade, deep = (1., .93, .80), (.50, .52, .76), (.27, .29, .48)
    shot.put("tony.figure", "B", (64, 3, 3), tones([FIELDS[x][1] if x else "#000000" for x in NAMES], glow, shade, deep))
    shot.put("tony.lantern", "B", (2, 3, 3), tones(["#3b3a4a", "#ffe08a"], glow, shade, deep, {1}))
    lamp = dict(kier=[-.45, -.72, .53], punkt=None, rim_kier=[.62, .70, .35], swiatlo=glow, cien=shade, gleboki=deep,
                prog=.04, prog2=-.52, rim=[.72, .84, 1.], rim_szer=8., kreska=[.10, .07, .16], kreska_ile=.7, rzucony=True)
    lights = [lamp]

    shot.put("hidden", "B", ((count + 7) // 8,), bytes((count + 7) // 8))
    moments, camera, faces, drawings = [], [], {}, []
    for k in range(frames):
        drawing = k // 2  # she is drawn on twos, the camera moves on every frame
        t = drawing * 2
        eye = mix((.34, -2.75, 1.16), (.20, -2.45, 1.17), ease(0, FRAMES, k))
        ahead = unit(add((-.055, 0, 1.055), eye, -1))
        right = unit(cross(ahead, (0, 0, 1)))
        camera += [*eye, *right, *cross(right, ahead), *ahead, 25., 0, 0]
        if drawing in drawings:
            continue
        drawings.append(drawing)
        lift, back = ease(4, 26, t), .10 * math.exp(-max(0, t - 26) / 5) * math.sin(max(0, t - 26) * .55)
        breathe, wind = math.sin(TAU * t / 48), math.sin(TAU * t / 40 + .6)
        local = [turn((0, 0, 1), 0), turn((0, 1, 0), .030 * lift - .012 * breathe, PIVOTS[1]),
                 times(turn((0, 0, 1), -.30 * lift, PIVOTS[2]), turn((0, 1, 0), -.10 * lift + .02 * wind, PIVOTS[2])),
                 times(turn((0, 1, 0), 1.10 * lift + back, PIVOTS[3]), turn((0, 0, 1), .75 * lift, PIVOTS[3])),
                 times(turn((0, 1, 0), 1.02 * lift + .5 * back, PIVOTS[4]), turn((0, 0, 1), .35 * lift, PIVOTS[4])),
                 turn((0, 1, 0), -.25 * lift, PIVOTS[5]),
                 turn((0, 1, 0), .16 + .03 * breathe, PIVOTS[6]), turn((0, 1, 0), .30, PIVOTS[7]), turn((0, 1, 0), .1, PIVOTS[8])]
        world = []
        for parent, mat in zip(PARENTS, local):
            world.append(mat if parent < 0 else times(world[parent], mat))
        shot.put(f"{drawing}.bones", "f", (len(BONES), 3, 4), (x for mat in world for row in mat for x in row))
        blink = max(0., 1 - abs(t - 14) / 3) + max(0., 1 - abs(t - 42) / 3)
        key = (min(1, round(blink, 2)), round(ease(18, 32, t), 1), round(8 * ease(8, 30, t)))
        if key not in faces:
            image = face(t, *key[:2])
            if faces:
                base = next(iter(faces.values()))
                layer = png(FACE["w"], FACE["h"], 3, change(base[1], image))
                names = [base[0][0], f"face.{len(faces)}"]
            else:
                layer, names = png(FACE["w"], FACE["h"], 3, image), ["face.0"]
            shot.put(names[-1], "B", (len(layer),), layer)
            faces[key] = names, image
        # The lantern hangs from the hand that holds it and keeps upright, but for a swing.
        wrist, elbow = PIVOTS[5], PIVOTS[4]
        grip = apply(world[5], add(wrist, unit(add(wrist, elbow, -1)), .034))
        swing = turn((0, 1, 0), .16 * math.sin(TAU * t / 22 + 1) * (1 - .6 * lift) + 1.4 * back)
        held = [(*row[:3], p) for row, p in zip(swing, grip)]
        flame = apply(held, (0, 0, -.17))
        lights.append({**lamp, "punkt": [round(x, 5) for x in add(flame, (.05, -.55, .10))]})
        lights.append({**lamp, "punkt": [round(x, 5) for x in flame]})
        rows = [round(x, 6) for row in (*held, (0, 0, 0, 1)) for x in row]
        moments.append(dict(ob=[
            dict(typ="postac", aktor="lamplighter", id="lamplighter", odk=drawing, pola=0,
                 M=[1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
                 glowa=[x for row in (*world[2], (0, 0, 0, 1)) for x in row], srodek=[0, 0, .8], skala=1,
                 swiatlo=len(lights) - 2, wlasne_sw=True, prog=0, blask=1, kosci=f"{drawing}.bones", ukryte="hidden",
                 tony="tony.figure", twarz=dict(front=dict(warstwy=faces[key][0], oczy=[])), twarz_film="front",
                 twarz_uklad=FACE),
            dict(typ="bryla", id="lantern", siatka="lantern", M=rows, swiatlo=len(lights) - 1, wlasne_sw=True, rzuca=False,
                 kreska=.9, swieci=False, tony="tony.lantern")]))
    row = [[.010 * math.sin(TAU * d / 24), 0, 0, .014 * math.sin(TAU * d / 20 + .6)] for d in drawings]
    shot.put("lamplighter.wsp_ksztalt", "f", (len(drawings), 4), (x / 127 for r in row for x in r))
    shot.put("lamplighter.wsp_normalne", "f", (len(drawings), 2), [0] * (2 * len(drawings)))
    shot.put("camera", "f", (frames, 15), camera)

    # The set: paintings that stand in space, the sky with a moon, the halo of the lantern in the air.
    folder.joinpath("plotna").mkdir(parents=True, exist_ok=True)
    cards, sheets = {}, []
    for name, (picture, box) in paintings().items():
        (folder / "plotna" / f"{name}.png").write_bytes(picture)
        cards[name] = dict(W=box)
        flat = name == "snow"  # lies on the ground, the others stand behind her
        sheets.append(dict(id=name, O=[0, dict(hills=16, far=9, near=5.5, snow=0, wall=1.1)[name], 0], U=[1, 0, 0],
                           V=[0, 1, 0] if flat else [0, 0, 1], B=box, ton=[1, 1, 1], kr=1, tol=0, pisz=True))
    (folder / "plotna.json").write_text(json.dumps(cards), "utf-8")
    zero = [0] * frames
    shot.save(folder / "ujecia" / "lamplighter.json", dict(
        wersja=2, grupa="example", nieznane=[], chwile=moments, swiatla=lights, kulisy=sheets, zmiany=[],
        prace=[dict(faza="tlo", op="Plan.do.tlo", param={}), dict(faza="tlo", op="rozmyj", param=dict(od=4., sigma=2.6))],
        listy=[[0, 1]],
        sceny=[dict(gruba=1, kreska=1, kontur=1, kryje_kreska=.92, bias=.012, prog_glebi=.012, sig_ton=7, krag=7, wyspa=.003,
                    min_kreska=40, uprosc=0, poswiata=.35, prog_poswiaty=.72, ziarno=.012, winieta=.16)],
        miejsca=[dict(pora="noc", mokro=0, niebo=[[.055, .085, .20], [.12, .19, .36], [.36, .44, .62]],
                      ksiezyc=dict(P=[4.6, 22, 7.0], r=.95, faza=.42),
                      strony=[dict(kulisy=list(range(len(sheets))), lampy=[], mgla=[[.20, .27, .45], .012, 3.])])],
        tory=dict(h=dict(klatki=list(range(frames)), chwila=[k // 2 for k in range(frames)], miejsce=zero, prace=zero,
                         scena=zero, swiatlo=zero, kamera="camera"))))
    return folder / "ujecia" / "lamplighter.json"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--frames", type=int, default=FRAMES, help=f"1 to {FRAMES}, 24 to the second")
    args = parser.parse_args()
    if not 1 <= args.frames <= FRAMES:
        parser.error(f"--frames takes 1 to {FRAMES}")
    print(write(args.folder, args.frames))


if __name__ == "__main__":
    main()
