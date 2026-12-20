#!/usr/bin/env python3
"""Exercise the CLI, shaders and interchange together. No stored vendor golden images."""

import array
import csv
import hashlib
import json
import io
import math
import shutil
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
    ref = run(*common, "--path", "reference", "--builder", "scalar", "--sums", "ref.f32", "--stats", "timing.csv")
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
    measured = run(*common, "--path", "packed", "--rows", 16, "--batch", 2, "--count-rays",
                   "--stats-json", "raycounts.json", "--sums", "count.f32")
    require(measured == ref, "diagnostics changed RGBA")
    doc = json.loads((work / "raycounts.json").read_text())
    require(doc["instrumented"] and doc["complete"] and doc["written"] == 2, "diagnostics flags")
    for row in doc["frames"]:
        idx = row["frame"]
        require((work / f"ref-{idx:06d}.f32").read_bytes() == (work / f"count-{idx:06d}.f32").read_bytes(),
                "diagnostics changed accumulation")
        q = row["rays"]
        visible = q["primary"] + q["continuation"]
        require(q["primary"] == W*H*6, "primary rays")
        require(visible + q["shadow"] == q["moving_walks"], "moving root tests")
        require(visible <= q["static_walks"] <= q["moving_walks"], "static root tests")
        require(0 < q["peak_stack"] <= 43, "peak deferred stack size")
        require(q["boxes"] >= q["static_walks"] + q["moving_walks"], "box tests")
        require(q["triangles"] >= q["surfaces"] > 0, "triangle tests")
        require(q["lamps"] >= q["weighted_lamps"] >= q["shadow"] >= q["occluded"] > 0,
                "occlusion accounting")
    loose = run(*common, "--shaders", ROOT / "shaders")
    require(loose == ref, "embedded shaders differ from source")
    run(*common, "--shaders", "no-such-folder", success=False)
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


def check_incomplete():
    # Simulate a single missing write in an otherwise valid display pass.
    folder = work / "incomplete"
    shutil.copytree(ROOT / "shaders", folder)
    path = folder / "develop.glsl"
    text = path.read_text()
    require(text.count("imageStore(dest, ij,") == 1, "test needs an updated display shader")
    path.write_text(text.replace("imageStore(dest, ij,", "if (ij.x != 17 || ij.y != 3) imageStore(dest, ij,"))
    run("render", "--shaders", folder, "--width", 55, "--height", 33, "--spp", 2, "--out", "missing.png",
        "--stats-json", "missing.json", success=False)
    report = json.loads((work / "missing.json").read_text())
    require(not report["complete"] and report["written"] == 0, "missing pixel marked complete")
    require(not (work / "missing.png").exists(), "partial image escaped")


def check_uploads():
    # Five phases force reuse within each frame. Keep phase count and sample order identical.
    options = ("render", "--width", 97, "--height", 57, "--start", 95,
               "--frames", 2, "--spp", 23, "--shutter", 5, "--audit", "--out", "-", "--rows", 16)
    expected = run(*options, "--sums", "driver.f32", "--stats-json", "driver.json")
    actual = run(*options, "--upload", "ring", "--flush", "phase", "--batch", "auto",
                 "--stats", "ring.csv", "--stats-json", "ring.json", "--sums", "ring.f32")
    require(actual == expected, "ring changed RGBA")
    for frame in ("000095", "000096"):
        require((work / f"driver-{frame}.f32").read_bytes() == (work / f"ring-{frame}.f32").read_bytes(),
                "ring changed floating point sums")
    for name in ("ring", "driver"):
        info = json.loads((work / (name + ".json")).read_text())
        require(info["upload"] == name and info["complete"] and info["written"] == 2, name)
        require([r["frame"] for r in info["frames"]] == [95, 96], "frame indices")
        for r in info["frames"]:
            require(not info["instrumented"] and "rays" not in r, "unrequested ray counters")
            require(r["renderer"] and r["driver"] and r["rows"] == 16, name)
            require(r["batch"] == (5 if name == "ring" else 1), "step size")
            require(r["dispatches"] == (20 if name == "ring" else 92), "dispatch count")
            require(r["flushes"] == (5 if name == "ring" else 97), "flush count")
            require(r["cpu_pose_ms"] >= r["cpu_build_ms"] > 0, "pose timer")
            require(r["upload_ms"] >= r["fence_wait_ms"] >= 0, "upload timer")
            require(r["pose_bytes"] > 0 and r["buffer_bytes"] > 0 and r["pose_triangles"] > 0, "bytes")
    with (work / "ring.csv").open(newline="") as src:
        rows = list(csv.DictReader(src))
    require(len(rows) == 2 and int(rows[1]["batch"]) == 5, "simultaneous CSV and JSON")


def check_refit():
    # A different leaf order may resolve tied surfaces differently. Require restart stability instead.
    args = ("render", "--width", 81, "--height", 47, "--spp", 7, "--shutter", 3, "--audit",
            "--refit", "--static-hub", "--out", "-")
    pair = run(*args, "--start", 95, "--frames", 2, "--sums", "both.f32", "--stats-json", "both.json")
    second = run(*args, "--start", 96, "--sums", "second.f32")
    require(len(second) == 81 * 47 * 4 and len(pair) == 2 * len(second) and pair.endswith(second), "restart")
    require((work / "both-000096.f32").read_bytes() == (work / "second.f32").read_bytes(), "HDR restart")
    info = json.loads((work / "both.json").read_text())
    require(info["refit"] and info["static_hub"] and info["complete"], "refit flags")
    require([r["refits"] for r in info["frames"]] == [2, 2], "expected two refits per frame")


def check_interchange():
    args = ("render", "--width", 81, "--height", 47, "--spp", 4, "--out", "-", "--audit")
    blob = run("export", "--out", "-", "--scene", "eclipse", "--start", 13)
    expected = run(*args, "--scene", "eclipse", "--start", 13)
    replayed = run(*args, "--input", "-", "--effect", "horizon", "--start", 13, data=blob)
    require(expected == replayed, "scene stream replay changed Eclipse")
    run(*args, "--input", "-", "--stats-json", "cut.json", data=blob[:-1], success=False)
    partial = json.loads((work / "cut.json").read_text())
    require(not partial["complete"] and partial["written"] == 0, "missing partial report")
    run(*args, "--input", "-", data=b"bad", success=False)
    card = io.BytesIO()
    scene.scene(card, 2, 3)
    flags = ("render", "--width", 127, "--height", 73, "--spp", 6, "--frames", 2, "--shutter", 3,
             "--input", "-", "--out", "-", "--audit", "--filter", "off")
    ref = run(*flags, "--path", "reference", data=card.getvalue())
    for tile in (2, 4, 8):
        result = run(*flags, "--path", "tiles", "--tile", tile, "--rows", 24, data=card.getvalue())
        require(ref == result, f"cutout/glass regression at tile {tile}")
    # A missing moving mesh still needs valid empty SSBO bindings.
    test = run(*args, "--obj", ROOT / "examples/beacon.obj", "--upload", "ring")
    require(len(test) == 81*47*4 and len(set(test[::4])) > 32, "OBJ studio failed")


def check_negative():
    w, h = 79, 45
    options = ["render", "--scene", "meridian", "--spp", 11, "--shutter", 3, "--frames", 2, "--start", 95,
               "--width", w, "--height", h, "--rows", 16, "--discard", "--batch", 2, "--audit"]
    run(*options, "--negative", "negative.fneg", "--stats-json", "negative.json", "--sums", "negative.f32")
    report = json.loads((work / "negative.json").read_text())
    require(report["complete"] and report["negative"], "missing negative metadata")
    for frame in [95, 96]:
        src = (work / f"negative-{frame:06}.fneg").read_bytes()
        header = struct.unpack_from("<8s8I4f2I", src)
        require(header[:9] == (b"FGENEG1\n", w, h, 11, 3, frame, 24, 49, 0xffffffce), "negative header")
        require(header[-2:] == (3, 4) and src[-8:] == b"FGENEND\n", "negative footer")
        size = 12 * w * h
        offset, samples, times = 64, [], []
        for phase in range(3):
            n, time = struct.unpack_from("<If", src, offset)
            samples.append(n)
            times.append(time)
            offset += 8
            plane = src[offset:offset+size]
            for group in range(1, 4):
                layer = src[offset+group*size:offset+(group+1)*size]
                require(any(layer), "empty lamp or emission group")
            offset += 4 * size
        require(offset + 8 == len(src) and samples == [3, 4, 4], "phase boundaries")
        require(times[1] < times[0] < times[2], "phase time")
        original = (work / f"negative-{frame:06}.f32").read_bytes()
        reference = b"".join(original[i:i+12] for i in range(0, len(original), 16))
        require(plane == reference, "neutral RGB differs from the original accumulator")
    run(*options, "--negative", "negative.fneg", success=False)


def check_lamp_replay():
    # Single-lamp phases allow an independent full retrace with two different gains.
    # No sky, fill, fog or firefly caps are active. A red key, blue kicker and green
    # material emission can also be identified independently by channel.
    w, h = 61, 35
    wall = [([(-6, 0, -6), (6, 0, -6), (6, 0, 6), (-6, 0, 6)], (0, -1, 0), 0)]

    def source(red, blue, glow):
        data = scene.integers(0x46534C41, 0, 0, 0, 0, 0, 0, 1)
        data += scene.material((.45, .45, .45), emission=(0., .03125*glow, 0.)) + scene.mesh(wall)
        for i in [0, -1, 1]:
            stage = [(0.,)*4]*144
            stage[:4] = [(0, -2, 0, 38), (1, 0, 0, 2), (0, 0, 1, 0), (0, 1, 0, 0)]
            stage[7] = (.86, 1, 1, 0)
            stage[8] = (i, 1, 2, 0)
            stage[16:18] = [(-1, -2, 1, .2), (1, 0, 0, red if i != 1 else 0.)]
            stage[20:22] = [(1, -1.5, 1, .3), (0, 0, 1, blue if i == 1 else 0.)]
            data += b"".join(scene.floats(*row) for row in stage)+scene.mesh([])
        return data

    opts = ["render", "--input", "-", "--width", w, "--height", h, "--shutter", 3, "--spp", 11,
            "--batch", 2, "--discard", "--filter", "off"]
    run(*opts, "--negative", "lamps.fneg", data=source(1., 1., 1.))
    run(*opts, "--sums", "relit.f32", data=source(2., .25, .5))
    data = (work / "lamps.fneg").read_bytes()
    target = struct.unpack(f"<{w*h*4}f", (work / "relit.f32").read_bytes())
    values = [0.]*(w*h*3)
    offset = 64
    for i in range(3):
        offset += 8
        for group, gain in enumerate((0., 2., .25, .5)):
            rgb = struct.unpack_from(f"<{w*h*3}f", data, offset)
            offset += w*h*12
            if group:
                channel = (0, 2, 1)[group-1]
                for k, value in enumerate(rgb):
                    if k % 3 != channel:
                        require(value == 0., "energy leaked between lamp groups")
                    values[k] += gain*value
    for c in range(3):
        require(sum(values[c::3]) > 1., "missing lamp or emission")
    error = max(abs(v-target[4*(k//3)+k%3]) for k, v in enumerate(values))
    print("Lamp and emission replay vs independent retrace, max linear error", error/11)
    require(error/11 < 1e-6, "lamp replay did not track the controlled retrace")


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
    check_incomplete()
    check_uploads()
    check_refit()
    check_interchange()
    check_center()
    check_negative()
    check_lamp_replay()
print("Render checks passed")
