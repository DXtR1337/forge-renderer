# SPDX-License-Identifier: MIT
"""Project the untextured Forge Meridian scene onto a common lighting model."""
import hashlib
import struct
from pathlib import Path
import numpy as np


def parse(path):
    raw = bytearray(Path(path).read_bytes())
    if struct.unpack_from("<7I", raw) != (0x46534c41, 0, 0, 0, 0, 0, 0):
        raise ValueError("This adapter expects texture-free Meridian")
    pos = 28
    def rows(dtype, n, stride):
        nonlocal pos
        data = np.frombuffer(raw, dtype=dtype, count=n*stride, offset=pos).reshape((n, stride))
        pos += 4*n*stride
        return data
    def mesh():
        verts, faces = map(int, rows("<u4", 1, 2)[0])
        v, f = rows("<f4", verts, 8), rows("<u4", faces, 4)
        assert f[:,3].max() < len(materials), "Unexpected tint or bad material"
        return v, f
    materials = rows("<f4", int(rows("<u4", 1, 1)[0,0]), 16)
    fixed = mesh()
    poses = []
    while pos < len(raw):
        poses.append((rows("<f4", 144, 4), mesh()))
    assert pos == len(raw) and poses
    return raw, materials, fixed, poses


def prepare(source, dest):
    raw, mats, fixed, poses = parse(source)
    mats[:,12] = np.where(mats[:,12] == 1, 1, 0)
    for stage, mesh in poses:
        stage[2,3] = 0  # pinhole
        stage[4:8] = [[.055, .082, .132, 0], [.055, .082, .132, 1],
                      [0,0,0,0], [0,1,1,0]]
        stage[9:16] = 0
        # Point intensities, in RGB per steradian. Blender uses total radiant power.
        stage[8,2] = 4
        stage[16:] = 0
        for i, (loc,rgb,power) in enumerate((
            ((-2.45,-2.62,4.92), (1,.702,.48), 38),
            ((2.28,1.53,3.04), (.134,.713,1), 45),
            ((-.47,3.89,2.50), (.09,.48,.65), 19),
            ((2.36,-2.91,1.13), (.63,.78,1), 7.22))):
            stage[16+4*i] = [*loc,0]
            stage[17+4*i] = [*rgb,power]
        assert np.array_equal(mesh[1],poses[0][1][1])
    with Path(dest).open("xb") as out:
        out.write(raw)
    print("poses",len(poses),"triangles",len(fixed[1]),len(poses[0][1][1]),hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    import sys
    prepare(*sys.argv[1:])
