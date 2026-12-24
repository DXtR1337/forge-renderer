#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Render a ten-second camera study. Stream the procedural shots directly into H.264."""
import argparse
from math import cos, dist, hypot, sin
from pathlib import Path
import shutil
import struct
import subprocess as sp
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from film import encoder_command


def unit(v):
    size = hypot(*v)
    return tuple(x / size for x in v)


def cross(a, b):
    x, y, z = a
    u, v, w = b
    return (y*w-z*v, z*u-x*w, x*v-y*u)


def ease(x):
    t = min(1., max(0., x))
    return t*t*(3.-2.*t)


def lens(eye, aim, mm, fstop, roll=0., shift=0.):
    forward = unit(tuple(b-a for a, b in zip(eye, aim)))
    right = unit(cross(forward, (0, 0, 1)))
    up = cross(right, forward)
    c, s = cos(roll), sin(roll)
    x = [r*c-u*s for r, u in zip(right, up)]
    y = [u*c+r*s for r, u in zip(right, up)]
    return (*eye, mm, *x, dist(eye, aim)+shift, *y, .0005*mm/fstop, *forward, 0.)


def camera(shot, t):
    """The shot label stays fixed through the shutter, including on the cut frame."""
    if shot == "dial":
        p = t / 2
        a = 2.32 - 1.22*(.64*p + .36*ease(p))
        aim = (1.09*cos(a), -.095, 1.604+1.09*sin(a))
        eye = (aim[0]+.72-.50*p, -1.65-.22*p, aim[2]+.47-.43*p)
        return lens(eye, aim, 70.-9.*p, 2.15, -.17+.25*p, .02-.08*p)
    if shot == "orbit":
        p = t / 4
        push = ease((t-2.85)/1.22)
        a = -.63 + 1.12*(.78*p+.22*ease(p))
        r = 6.42-.30*ease(p)-3.07*push
        eye = (r*sin(a), -r*cos(a), 1.604 + (1.-push)*(.66+.62*sin(3.14*p)))
        aim = (0., 0., 1.474+.13*push)
        return lens(eye, aim, 37.5+28.5*push, .91+1.12*push, -.047*cos(3.14*p), -.18)
    if shot == "horizon":
        p = t / 4
        pull = 1.-(1.-ease(p))**2
        eye = (-.43+.97*ease(p), -7.73-.22*sin(3.14*p), .984+.10*sin(3.14*p))
        aim = (0., 7.27-.55*pull, 3.44-1.07*pull)
        return lens(eye, aim, 78.-39.5*pull, 2.78, .032*(1.-pull))
    raise ValueError(shot)


def segments(fps, start, stop):
    for name, a, b, scene, fx in (("dial", 0, 2, "meridian", "none"),
                                ("orbit", 2, 6, "meridian", "none"),
                                ("horizon", 6, 10, "eclipse", "horizon")):
        first, end = max(start, a*fps), min(stop, b*fps)
        if end > first:
            yield name, first, end-first, a*fps, scene, fx


def fill(source, target, shot, offset, length, shutter):
    def take(n):
        data = source.read(n)
        if len(data) != n:
            raise EOFError("Incomplete export from Forge")
        return data

    def mesh():
        counts = take(8)
        v, f = struct.unpack("<II", counts)
        if v > 1_000_000 or f > 1_000_000:
            raise ValueError("Unexpected demo mesh")
        target.write(counts)
        target.write(take(32*v+16*f))

    header = take(32)
    magic, *textures, materials = struct.unpack("<8I", header)
    if magic != 0x46534c41 or any(textures) or not 1 <= materials <= 1024:
        raise ValueError("Use the original Forge demos without file textures")
    target.write(header)
    target.write(take(64*materials))
    mesh()
    for _ in range(length*shutter):
        stage = bytearray(take(2304))
        time, = struct.unpack_from("<f", stage, 128)
        struct.pack_into("<16f", stage, 0, *camera(shot, time-offset))
        target.write(stage)
        mesh()
    if source.read(1):
        raise ValueError("Unexpected trailing frame")


def render(args, out, shot, start, length, cut, scene, effect):
    # The scene clock restarts on Eclipse. Film grain follows the absolute output frame.
    source_start = start if scene == "meridian" else start-cut
    offset = cut/args.fps if scene == "meridian" else 0
    common = ["--fps", args.fps, "--shutter", args.shutter, "--frames", length, "--out", "-"]
    src = [args.forge, "export", "--scene", scene, "--start", source_start, *common]
    cmd = [args.forge, "render", "--input", "-", "--effect", effect, "--start", start,
           "--width", args.width, "--height", args.height, "--spp", args.spp,
           "--filter", args.filter, "--audit", *common]
    if args.oidn_lib:
        cmd.extend(["--oidn-lib", args.oidn_lib.resolve(strict=True)])
    if args.stats:
        cmd.extend(["--stats", args.stats / (shot + ".csv")])
    print("Shot", shot, "frames", start, "through", start+length-1, flush=True)
    with sp.Popen(list(map(str, src)), stdout=sp.PIPE) as producer:
        with sp.Popen(list(map(str, cmd)), stdin=sp.PIPE, stdout=out) as renderer:
            try:
                fill(producer.stdout, renderer.stdin, shot, offset, length, args.shutter)
            finally:
                producer.stdout.close()
                renderer.stdin.close()
        if producer.wait() or renderer.returncode:
            raise RuntimeError(f"Export exit {producer.returncode}, render exit {renderer.returncode}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--fps", type=int, default=24)
    parser.add_argument("--width", type=int, default=1920)
    parser.add_argument("--height", type=int, default=1080)
    parser.add_argument("--spp", type=int, default=48)
    parser.add_argument("--shutter", type=int, default=3, choices=range(1, 16, 2))
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--frames", type=int)
    parser.add_argument("--filter", choices=("guided", "off", "oidn", "cuda"), default="guided")
    parser.add_argument("--oidn-lib", type=Path)
    parser.add_argument("--stats", type=Path, help="New folder for per-shot timings")
    parser.add_argument("--nvenc", action="store_true")
    args = parser.parse_args()
    args.forge = args.forge.resolve(strict=True)
    stop = args.fps * 10 if args.frames is None else args.start + args.frames
    if not (1 <= args.fps <= 1000 and 0 <= args.start < stop <= args.fps*10):
        parser.error("Choose frames inside the ten-second reel")
    if min(args.width, args.height) < 2 or args.width % 2 or args.height % 2:
        parser.error("Use positive even dimensions")
    if args.width * args.height > 33554432 or max(args.width, args.height) > 16384:
        parser.error("Frame exceeds the renderer limits")
    if not args.shutter <= args.spp <= 4096 or args.spp % args.shutter:
        parser.error("Use a multiple of the shutter phase count up to 4096")
    if (args.filter in ("cuda", "oidn")) != bool(args.oidn_lib):
        parser.error("Supply --oidn-lib for CUDA or CPU OIDN")
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        parser.error("Install FFmpeg first")
    partial = args.output.with_suffix(".partial.mp4")
    if args.output.suffix.lower() != ".mp4" or partial.exists() or args.output.exists():
        parser.error("Choose a new .mp4 filename")
    if args.stats:
        args.stats.mkdir(parents=True, exist_ok=False)
    enc = encoder_command(ffmpeg, partial, args.width, args.height, args.fps, args.nvenc)
    with sp.Popen(enc, stdin=sp.PIPE) as encoder:
        for seg in segments(args.fps, args.start, stop):
            render(args, encoder.stdin, *seg)
    if encoder.returncode or not partial.exists() or partial.stat().st_size < 128 or args.output.exists():
        raise SystemExit(f"Encoding failed or output exists. Inspect {partial}")
    partial.rename(args.output)
    print("Written", args.output, flush=True)


if __name__ == "__main__":
    main()
