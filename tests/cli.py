#!/usr/bin/env python3
"""Exercise the installed command and stream format without opening a GL context."""

import io
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools"))
from inspect_scene import inspect_scene  # noqa: E402

sys.path.insert(0, str(ROOT / "examples"))
from reel import fill, segments  # noqa: E402


def invoke(*args, expected=0):
    p = subprocess.run([EXE, *map(str, args)], cwd=cwd, stdin=subprocess.DEVNULL,
                       capture_output=True, timeout=30)
    if p.returncode != expected:
        raise AssertionError(f"Unexpected exit {p.returncode} for {args}\n{p.stderr!r}")
    if expected and (p.stdout or b"Forge:" not in p.stderr):
        raise AssertionError(f"Missing diagnostic or contaminated stdout for {args}")
    return p.stdout


def require(condition, message):
    if not condition:
        raise AssertionError(message)


with tempfile.TemporaryDirectory(prefix="tmp-forge-cli-") as work:
    cwd = Path(work)
    require(invoke("--version").strip() == f"Forge {sys.argv[2]}".encode(), "version drift")
    obj = cwd / "próba 01.obj"
    original = (ROOT / "examples" / "beacon.obj").read_bytes()
    obj.write_bytes(original)

    for phases in (1, 3, 5, 7, 9):
        args = ("export", "--obj", obj, "--fps", 24, "--out", "-", "--shutter", phases)
        together = invoke(*args, "--start", 95, "--frames", 2)
        first = invoke(*args, "--start", 95)
        last = invoke(*args, "--start", 96)
        # OBJ moves the camera only. A pose is the stage and an empty mesh.
        size = phases * (2304 + 8)
        require(first[:-size] == last[:-size], "static model changed")
        require(together == first + last[-size:], "resuming an OBJ orbit changed its bytes")
        report = inspect_scene(io.BytesIO(together), shutter=phases, frames=2)
        require(abs(report["first_camera"]["time_s"] - 95/24) < 1e-6, "first time")
        require(abs(report["last_center_camera"]["time_s"] - 96/24) < 1e-6, "central time")
        require(report["last_camera"]["pose"] == 2*phases-1, "wrong final pose")

    # A range that straddles both cuts must preserve each source mesh and every shutter phase.
    ranges = list(segments(24, 47, 145))
    require([r[2] for r in ranges] == [1, 96, 1], "reel cut counts")
    for shot, start, _, cut, scene, _ in ranges:
        index = start if scene == "meridian" else start-cut
        offset = cut/24 if scene == "meridian" else 0
        data = invoke("export", "--scene", scene, "--start", index, "--shutter", 3, "--out", "-")
        output = io.BytesIO()
        fill(io.BytesIO(data), output, shot, offset, 1, 3)
        changed = output.getvalue()
        require(len(changed) == len(data) and changed != data, "camera replacement")
        report = inspect_scene(io.BytesIO(changed), shutter=3, frames=1)
        require(abs(report["first_camera"]["time_s"] - index/24) < 1e-6, "reel clock")
        require(report["last_camera"]["pose"] == 2, "reel lost a shutter phase")
        try:
            fill(io.BytesIO(data[:-1]), io.BytesIO(), shot, offset, 1, 3)
        except EOFError:
            pass
        else:
            raise AssertionError("truncated scene passed the camera editor")

    invoke("export", "--static-hub", "--out", "-", expected=1)
    invoke("export", "--refit", "--out", "-", expected=1)
    record = cwd / "prior.json"
    record.write_text("protected")
    invoke("render", "--stats-json", record, "--discard", expected=1)
    invoke("render", "--stats-json", record, "--input", record, "--force", "--discard", expected=1)
    require(record.read_text() == "protected", "overwrote a JSON report")
    invoke("export", "--obj", obj, "--out", obj, "--force", expected=1)
    require(obj.read_bytes() == original, "overwrote the input model")
    invoke("export", "--obj", obj, "--out", "orbit.forge")
    invoke("export", "--obj", obj, "--out", "orbit.forge", expected=1)
    for args in (("--count-rays",), ("--light-a", "1"), ("--negative", "raw.png"), ("--negative", "x.fneg", "--light-a", "0xf"),
                 ("--negative", "x.fneg", "--light-a", "ffffffff", "--light-b", "1"),
                 ("--negative", "x.fneg", "--light-b", "100000000"), ("--static-hub", "--scene", "eclipse"), ("--obj", obj, "--static-hub"),
                 ("--batch", "X"), ("--upload", "reuse"), ("--flush", "frame"),
                 ("--stats-json", "x.csv"), ("--rows", "7"), ("--tile", "4"), ("--shutter", "2"), ("--width", "19.5"),
                 ("--shutter", "9", "--spp", "4"), ("--discard", "--out", "-"),
                 ("--scene", "meridian", "--obj", obj), ("--frames", "1", "--frames", "1"),
                 ("--path", "reference", "--local-stack"), ("--exposure", "nan"),
                 ("--filter", "oidn"), ("--effect", "horizon"), ("--spp", "0")):
        invoke("render", *args, expected=1)
print("Command line, file protection and resumed exports passed")
