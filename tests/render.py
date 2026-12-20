#!/usr/bin/env python3
"""Exercise the CLI, shaders and interchange together. No stored vendor golden images."""

import array
import csv
import hashlib
import io
import math
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(ROOT / "examples"))
sys.dont_write_bytecode = True
import scene  # noqa: E402

W, H = 97, 57


def run(*args, data=b"", success=True):
    p = subprocess.run([EXE, *map(str, args)], cwd=work, input=data, capture_output=True, timeout=100)
    if (p.returncode == 0) != success or p.returncode not in (0, 1):
        raise RuntimeError(f"Unexpected exit {p.returncode}: {args}\n{p.stderr.decode(errors='replace')}")
    return p.stdout


def require(value, reason):
    if not value:
        raise AssertionError(reason)


def decode_png(path):
    payload = path.read_bytes()
    require(payload.startswith(b"\x89PNG\r\n\x1a\n"), "PNG signature")
    i = 8
    stream = bytearray()
    while i < len(payload):
        size, tag = struct.unpack_from(">I4s", payload, i)
        end = i + 8 + size
        chunk = payload[i + 8:end]
        crc, = struct.unpack_from(">I", payload, end)
        require(zlib.crc32(tag + chunk) == crc, "bad PNG checksum")
        if tag == b"IHDR":
            require(struct.unpack(">IIBBBBB", chunk) == (W, H, 8, 2, 0, 0, 0), "PNG header")
        if tag == b"IDAT":
            stream.extend(chunk)
        i = end + 4
    raw = zlib.decompress(stream)
    stride = 3 * W + 1
    require(len(raw) == stride * H and not any(raw[::stride]), "PNG scanlines")
    return b"".join(raw[i + 1:i + stride] for i in range(0, len(raw), stride))


def check_parity():
    # A non-aligned width, height, stripe boundary and initial frame index.
    common = ("render", "--width", W, "--height", H, "--start", 95,
              "--frames", 2, "--spp", 6, "--shutter", 3, "--audit", "--out", "-")
    ref = run(*common, "--path", "reference", "--sums", "ref.f32", "--stats", "timing.csv")
    require(len(ref) == 2 * W * H * 4, "RGBA size or stdout contamination")
    require(ref[:len(ref)//2] != ref[len(ref)//2:], "frozen animation")
    require(len(set(ref[::4])) > 48, "scene did not develop")
    require(set(ref[3::4]) == {255}, "alpha is not opaque")
    with (work / "timing.csv").open(newline="") as file:
        timing = list(csv.DictReader(file))
    require([int(r["frame"]) for r in timing] == [95, 96], "frame numbering")
    require(all(float(r["frame_ms"]) > 0 for r in timing), "missing timing")
    for mode in ("packed", "tiles"):
        actual = run(*common, "--path", mode, "--sums", mode + ".f32", "--rows", 16, "--batch", 2)
        require(actual == ref, f"RGBA mismatch, {mode}")
        for frame in ("000095", "000096"):
            truth = (work / f"ref-{frame}.f32").read_bytes()
            test = (work / f"{mode}-{frame}.f32").read_bytes()
            require(len(truth) == W * H * 16, "RGBA32F length")
            require(truth == test, f"Accumulation mismatch, {mode}, {frame}")
    # Resume in a fresh process. Post effects must use the absolute index.
    resume = run("render", "--width", W, "--height", H, "--start", 96, "--spp", 6,
                 "--shutter", 3, "--out", "-")
    require(resume == ref[len(resume):], "resume changed the image")
    run("render", "--width", W, "--height", H, "--start", 96, "--spp", 6,
        "--shutter", 3, "--out", "resume.png", "--pfm", "resume.pfm")
    image = decode_png(work / "resume.png")
    rgb = bytearray(W * H * 3)
    for i in range(3):
        rgb[i::3] = resume[i::4]
    require(image == rgb, "PNG differs from RGBA")
    header = f"PF\n{W} {H}\n-1.0\n".encode("ascii")
    pfm = (work / "resume.pfm").read_bytes()
    require(pfm.startswith(header) and len(pfm) == len(header) + W*H*12, "invalid PFM")
    hdr = array.array("f", pfm[len(header):])
    require(all(math.isfinite(x) for x in hdr), "PFM contains nonfinite values")
    run("render", "--out", "resume.png", success=False)
    require(decode_png(work / "resume.png") == image, "unrequested overwrite")
    print("Moving camera, HDR and display", hashlib.sha256(ref).hexdigest())


def check_interchange():
    args = ("render", "--width", 81, "--height", 47, "--spp", 4, "--out", "-", "--audit")
    blob = run("export", "--out", "-", "--scene", "eclipse", "--start", 13)
    expected = run(*args, "--scene", "eclipse", "--start", 13)
    replayed = run(*args, "--input", "-", "--effect", "horizon", "--start", 13, data=blob)
    require(expected == replayed, "scene stream replay changed Eclipse")
    run(*args, "--input", "-", data=blob[:-1], success=False)
    run(*args, "--input", "-", data=b"bad", success=False)
    card = io.BytesIO()
    scene.scene(card, 2, 3)
    flags = ("render", "--width", 127, "--height", 73, "--spp", 6, "--frames", 2, "--shutter", 3,
             "--input", "-", "--out", "-", "--audit", "--filter", "off")
    ref = run(*flags, "--path", "reference", data=card.getvalue())
    for tile in (2, 4, 8):
        result = run(*flags, "--path", "tiles", "--tile", tile, "--rows", 24, data=card.getvalue())
        require(ref == result, f"cutout/glass regression at tile {tile}")
    test = run(*args, "--obj", ROOT / "examples/beacon.obj")
    require(len(test) == 81*47*4 and len(set(test[::4])) > 32, "OBJ studio failed")


def check_center():
    # Only the last pose's display exposure changes. Using it for post would shift
    # every pixel even though the shutter-centre camera and raw radiance match.
    first = scene.pose(0)
    last = bytearray(scene.pose(.02))
    flags = ("render", "--width", 80, "--height", 50, "--shutter", 3, "--spp", 3,
             "--input", "-", "--out", "-")
    prefix = scene.assets() + first + scene.pose(-.02)
    expected = run(*flags, data=prefix + last)
    struct.pack_into("<f", last, 16*7+8, .01)
    require(run(*flags, data=prefix + last) == expected, "post used the last phase")
    # Now verify that a malicious light count is caught before any shader sees it.
    struct.pack_into("<f", last, 16*8+8, 33.)
    run(*flags, data=prefix + last, success=False)


with tempfile.TemporaryDirectory(prefix="tmp-forge-test-") as directory:
    work = Path(directory)
    check_parity()
    check_interchange()
    check_center()
print("Render checks passed")
