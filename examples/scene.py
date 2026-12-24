#!/usr/bin/env python3
"""A complete animated scene writer using only the Python standard library.

python examples/scene.py example.forge --frames 12 --shutter 3
forge render --input example.forge --frames 12 --shutter 3 --spp 24 --out shot.png
"""

import argparse
import math
import struct
import sys
from pathlib import Path


def integers(*values):
    return struct.pack(f"<{len(values)}I", *values)


def floats(*values):
    return struct.pack(f"<{len(values)}f", *values)


def material(rgb, metal=0, rough=.42, kind=0, emission=(0, 0, 0), texture=-1, cutout=0):
    return floats(*rgb, metal, *emission, rough, texture, -1, -1, -1, kind, cutout, .49, 1)


def mesh(objects):
    vertices, triangles = [], []
    for positions, normal, mat in objects:
        i = len(vertices)
        for pos, uv in zip(positions, ((0, 0), (1, 0), (1, 1), (0, 1))):
            vertices.append(floats(*pos, *normal, *uv))
        triangles.append(integers(i, i + 1, i + 2, mat))
        triangles.append(integers(i, i + 2, i + 3, mat))
    return integers(len(vertices), len(triangles)) + b"".join(vertices + triangles)


def assets():
    # A perforated card casts a cutout shadow on the floor. Texture zero
    # is the first RGBA layer of the 128x128 bank.
    image = bytearray()
    for y in range(128):
        for x in range(128):
            radius = math.hypot((x + 2) % 16 - 8, (y + 2) % 16 - 8)
            image.extend((255, 195, 106, 255 if radius > 4.5 else 0))
    surfaces = [
        material((.19, .29, .45), metal=.25, rough=.19),
        material((1, 1, 1), metal=.54, texture=0, cutout=.5),
        material((.02, .08, .1), kind=7),
        material((0, 0, 0), kind=1, emission=(5, .82, .18)),
    ]
    fixed = [
        ([(-6, -5, 0), (6, -5, 0), (6, 6, 0), (-6, 6, 0)], (0, 0, 1), 0),
        ([(-1.6, .2, 0), (.1, .2, 0), (.1, .2, 1.8), (-1.6, .2, 1.8)], (0, -1, 0), 1),
        ([(.2, -.3, .1), (1.3, .2, .1), (1.3, .2, 1.4), (.2, -.3, 1.4)], (.414, -.91, 0), 2),
    ]
    return (integers(0x46534C41, 1) + image + integers(0, 0, 0, 0, 0, len(surfaces))
            + b"".join(surfaces) + mesh(fixed))


def pose(time):
    # Camera looks along +Y. Handedness is right, up, forward with Z up.
    rows = [(0., 0., 0., 0.)] * 144
    rows[0:4] = [
        (.18 * math.sin(time * 2), -4.55, .91, 38),
        (1, 0, 0, 4.65), (0, 0, 1, .011), (0, 1, 0, 0),
    ]
    rows[4:8] = [
        (.029, .057, .121, .012), (.21, .29, .53, 1),
        (.067, .092, .124, 0), (.65, 1, 1.1, .21),
    ]
    rows[8] = (time, 1, 2, 0)
    rows[9] = (.14, .16, .21, 0)
    rows[10] = (.09, .074, .063, 0)
    rows[16:18] = [(-1, 2.2, 2.6, .24), (1, .71, .35, 29)]
    rows[20:22] = [(2, -2, 2.4, .44), (.26, .67, 1, 19)]
    x = math.sin(2 * time) * .68
    moving = [
        ([(x - .1, 1, .1), (x + .1, 1, .1), (x + .1, 1, 1.61), (x - .1, 1, 1.61)], (0, -1, 0), 3)
    ]
    return b"".join(floats(*row) for row in rows) + mesh(moving)


def scene(out, frames, shutter):
    out.write(assets())
    for i in range(frames):
        for k in range(shutter):
            offset = ((k + 1) // 2) * (-1 if k % 2 else 1)
            out.write(pose((i + offset * .5 / shutter) / 24))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", help="a new .forge file, or - for stdout")
    parser.add_argument("--frames", type=int, default=1)
    parser.add_argument("--shutter", type=int, choices=range(1, 16, 2), default=1)
    args = parser.parse_args()
    if args.frames < 1:
        parser.error("--frames must be positive")
    if args.output == "-":
        scene(sys.stdout.buffer, args.frames, args.shutter)
    else:
        with Path(args.output).open("xb") as file:
            scene(file, args.frames, args.shutter)
