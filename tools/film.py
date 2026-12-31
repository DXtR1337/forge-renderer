#!/usr/bin/env python3
"""Pipe a Forge animation to FFmpeg without writing an intermediate frame sequence."""

import argparse
import json
import os
import shutil
import subprocess
from pathlib import Path


def program(path):
    """The renderer as somebody typed it: on Windows ./forge means ./forge.exe."""
    exe = path.with_name(path.name + ".exe")
    return (exe if exe.is_file() and not path.is_file() else path).resolve(strict=True)


def encoder_command(ffmpeg, partial, width, height, fps, nvenc, pipe_nv12=False, pipe_p010=False):
    if pipe_p010:
        # Ten bits from the print to the file. Players on Apple devices want the hvc1 tag.
        # No B-frames: NVIDIA cards before Turing refuse them in HEVC.
        video = (["-c:v", "hevc_nvenc", "-preset", "p5", "-profile:v", "main10", "-rc", "constqp", "-qp", "18",
                  "-g", str(fps), "-bf", "0", "-pix_fmt", "p010le"] if nvenc else
                 ["-c:v", "libx265", "-crf", "16", "-preset", "medium", "-pix_fmt", "yuv420p10le",
                  "-x265-params", "pools=4:log-level=error"])
        tags = ["-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709",
                "-color_trc", "bt709", "-chroma_sample_location", "center"]
        vui = ("hevc_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1"
               ":video_full_range_flag=0:chroma_sample_loc_type=1")
        return [ffmpeg, "-nostdin", "-v", "error", "-xerror", "-n", "-f", "rawvideo", "-pixel_format", "p010le",
                "-video_size", f"{width}x{height}", "-framerate", str(fps), *tags, "-i", "pipe:0",
                "-an", *video, *tags, "-tag:v", "hvc1", "-bsf:v", vui, "-movflags", "+faststart", str(partial)]
    if pipe_nv12:
        # Already limited-range, centred 4:2:0 BT.709. No second RGB conversion.
        video = (["-c:v", "h264_nvenc", "-preset", "p5", "-rc", "constqp", "-qp", "16",
                  "-g", str(fps), "-bf", "2", "-pix_fmt", "nv12"] if nvenc else
                 ["-c:v", "libx264", "-threads", "4", "-crf", "16", "-preset", "medium", "-pix_fmt", "yuv420p"])
        tags = ["-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709",
                "-color_trc", "bt709", "-chroma_sample_location", "center"]
        vui = ("h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1"
               ":video_full_range_flag=0:chroma_sample_loc_type=1")
        return [ffmpeg, "-nostdin", "-v", "error", "-xerror", "-n", "-f", "rawvideo", "-pixel_format", "nv12",
                "-video_size", f"{width}x{height}", "-framerate", str(fps), *tags, "-i", "pipe:0",
                "-an", *video, *tags, "-bsf:v", vui, "-movflags", "+faststart", str(partial)]
    encoder = (["-c:v", "h264_nvenc", "-preset", "p6", "-rc", "vbr", "-cq", "15", "-b:v", "0"]
               if nvenc else ["-c:v", "libx264", "-threads", "4", "-crf", "16", "-preset", "medium"])
    return [ffmpeg, "-nostdin", "-v", "error", "-n", "-f", "rawvideo", "-pixel_format", "rgba",
               "-video_size", f"{width}x{height}", "-framerate", str(fps), "-i", "pipe:0",
               "-an", "-vf", "scale=in_range=full:out_range=tv:out_color_matrix=bt709,format=yuv420p",
               "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
               *encoder, "-movflags", "+faststart", str(partial)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output", type=Path, help="new .mp4 file")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--scene", choices=["keeper", "kite", "chronometer", "meridian", "eclipse"])
    source.add_argument("--obj", type=Path)
    source.add_argument("--gltf", type=Path, help=".glb or .gltf file with its animation, also from Blender")
    source.add_argument("--input", type=Path, help="Forge file or - for stdin, one pose per shutter phase from the first pose. --start does not seek.")
    parser.add_argument("--up", choices=("y", "z"), help="vertical axis for an OBJ")
    parser.add_argument("--camera", metavar="NAME", help="camera of a glTF file")
    parser.add_argument("--clip", metavar="NAME", help="single animation of a glTF file")
    parser.add_argument("--effect", choices=("none", "horizon", "embers", "jet"), help="stream effect")
    parser.add_argument("--exposure", type=float, default=.5, help="fraction of frame for procedural motion")
    parser.add_argument("--tile", type=int, choices=(2, 4, 8))
    parser.add_argument("--stats", type=Path, help="new .csv file with per-frame timings")
    parser.add_argument("--stats-json", type=Path, help="new .json file with renderer timings and delivery counters")
    parser.add_argument("--plan", action="store_true", help="print exact argv and source requirements as JSON without rendering")
    parser.add_argument("--fps", type=int, default=24)
    parser.add_argument("--frames", type=int, default=192)
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--spp", type=int, help="default 24, or max(5, shutter) on the film path")
    parser.add_argument("--shutter", type=int, choices=range(1, 16, 2), help="odd, default 3, or 5 on the film path")
    parser.add_argument("--path", choices=["reference", "packed", "tiles", "film", "ink"], default="packed")
    video = parser.add_mutually_exclusive_group()
    video.add_argument("--pipe-nv12", action="store_true", help="GPU conversion to BT.709 NV12, width divisible by four")
    video.add_argument("--pipe-p010", action="store_true", help="the same in ten bits, encoded as HEVC Main 10")
    parser.add_argument("--look", choices=("film", "classic"), help="film path only, see docs/film-look.md")
    parser.add_argument("--film", metavar="KEY=N[,KEY=N]", help="film path only, single controls of the look")
    parser.add_argument("--ink", metavar="KEY=N[,KEY=N]", help="ink path only, single controls of the drawing, see docs/ink.md")
    parser.add_argument("--ink-style", type=Path, help="ink path only, palettes and strokes per material")
    parser.add_argument("--batch", type=int, default=1)
    parser.add_argument("--nvenc", action="store_true", help="encode on an NVIDIA GPU instead of the CPU")
    parser.add_argument("--filter", choices=["guided", "off", "oidn", "cuda", "shared"], default="guided")
    parser.add_argument("--oidn-lib", type=Path)
    args = parser.parse_args()
    ink = args.path == "ink"
    if ink:
        # A drawing has one exposure and one sample. The renderer rejects these too, but only after a start.
        for name in ("spp", "shutter", "exposure", "batch", "filter", "effect"):
            if getattr(args, name) != parser.get_default(name):
                parser.error(f"--{name} has no meaning with --path ink")
        args.shutter = args.spp = 1
    elif args.ink or args.ink_style:
        parser.error("--ink and --ink-style require --path ink")
    if args.shutter is None:
        args.shutter = 5 if args.path == "film" else 3
    if args.spp is None:
        args.spp = max(5, args.shutter) if args.path == "film" else 24
    if (args.pipe_nv12 or args.pipe_p010) and args.width % 4:
        parser.error("Piped video requires a width divisible by four")
    if (args.look or args.film) and args.path != "film":
        parser.error("--look and --film require --path film")
    if args.width % 2 or args.height % 2 or min(args.width, args.height, args.fps, args.frames) <= 0:
        parser.error("Use positive fps and frame count, plus even positive dimensions")
    if not args.shutter <= args.spp <= 4096 or not 1 <= args.batch <= 16:
        parser.error("Use shutter <= spp <= 4096 and 1 <= batch <= 16")
    if args.width * args.height > 33554432 or max(args.width, args.height) > 16384:
        parser.error("Frame exceeds the renderer limits")
    if not 0 <= args.start <= 1000000000 or args.frames > 1000000 or args.fps > 1000:
        parser.error("Invalid start, frame count or frame rate")
    if not 0. <= args.exposure <= 1.:
        parser.error("Exposure must be between zero and one")
    if args.up and not args.obj:
        parser.error("--up requires --obj")
    if (args.camera or args.clip) and not args.gltf:
        parser.error("--camera and --clip require --gltf")
    if args.effect and not args.input:
        parser.error("--effect requires --input")
    if args.tile and args.path != "tiles":
        parser.error("--tile requires --path tiles")
    if (args.filter in ("cuda", "oidn", "shared")) != bool(args.oidn_lib):
        parser.error("Supply --oidn-lib exactly when using --filter oidn, cuda or shared")
    if args.stats and (args.stats.exists() or args.stats.suffix != ".csv"):
        parser.error("--stats requires a new .csv file")
    if args.stats_json and (args.stats_json.exists() or args.stats_json.is_symlink() or args.stats_json.suffix != ".json"):
        parser.error("--stats-json requires a new .json file")
    if args.output.exists() or args.output.suffix.lower() != ".mp4":
        parser.error("Choose a new .mp4 file")
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        parser.error("Install FFmpeg or add it to PATH")
    if args.input:
        source_args = ["--input", args.input]
    elif args.obj:
        source_args = ["--obj", args.obj]
    elif args.gltf:
        source_args = ["--gltf", args.gltf]
        for key in ("camera", "clip"):
            if getattr(args, key):
                source_args.extend(["--" + key, getattr(args, key)])
    else:
        source_args = ["--scene", args.scene or "meridian"]
    renderer = [program(args.executable), "render", *source_args, "--out", "-",
                "--frames", args.frames, "--start", args.start, "--fps", args.fps,
                "--width", args.width, "--height", args.height, "--path", args.path]
    if not ink:
        renderer.extend(["--spp", args.spp, "--shutter", args.shutter, "--batch", args.batch,
                         "--filter", args.filter, "--exposure", args.exposure])
    for key in ("tile", "up", "effect", "stats", "look", "film", "ink"):
        value = getattr(args, key)
        if value is not None:
            renderer.extend(["--" + key, value])
    if args.ink_style:
        renderer.extend(["--ink-style", args.ink_style])
    if args.oidn_lib:
        renderer.extend(["--oidn-lib", args.oidn_lib.resolve(strict=True)])
    if args.stats_json:
        renderer.extend(["--stats-json", args.stats_json])
    if args.path == "film":
        renderer.extend(["--refit", "--flush", "phase", "--upload", "ring", "--sequence", "--rows", "176",
                         "--motion-window", "8"])
        if args.input != Path("-") and args.frames > 1:
            renderer.append("--pose-ahead")
    if args.pipe_nv12:
        renderer.append("--pipe-nv12")
    if args.pipe_p010:
        renderer.append("--pipe-p010")
    partial = args.output.absolute().with_name(args.output.stem + ".partial.mp4")
    if partial.exists():
        parser.error(f"An earlier partial export exists at {partial}")
    command = encoder_command(ffmpeg, partial, args.width, args.height, args.fps, args.nvenc, args.pipe_nv12,
                              args.pipe_p010)
    if args.plan:
        print(json.dumps(dict(schema="forge-film-pipe/1", renderer=list(map(str, renderer)), encoder=command,
                              pixel_format="p010le" if args.pipe_p010 else "nv12" if args.pipe_nv12 else "rgba",
                              bytes_per_frame=args.width * args.height * (3 if args.pipe_nv12 else 6 if args.pipe_p010 else 8) // 2,
                              source_poses=args.frames * args.shutter if args.input else None,
                              output=str(args.output.absolute()))))
        return
    with subprocess.Popen(list(map(str, renderer)), stdout=subprocess.PIPE) as render:
        try:
            proc = subprocess.Popen(command, stdin=render.stdout)
            render.stdout.close()
            with proc:
                encoded = proc.wait()
            status = render.wait()
        finally:
            render.stdout.close()
    if status or encoded:
        raise SystemExit(f"Render exit {status}, FFmpeg exit {encoded}. Check {partial} before retrying.")
    if not partial.is_file() or partial.stat().st_size < 128 or args.output.exists():
        raise SystemExit("Cannot install the completed movie")
    os.rename(partial, args.output)
    print(args.output)


if __name__ == "__main__":
    main()
