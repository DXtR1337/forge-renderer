#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Time the film path and make the pictures of the README.

  python benchmarks/film_look.py measure ./forge     time every row, write the report and the tables
  python benchmarks/film_look.py pictures ./forge    render docs/images again, needs FFmpeg
  python benchmarks/film_look.py check               compare the tables with the report, no GPU

Close everything else that uses the graphics card before you measure. The script
stops when an NVIDIA card is already busy. Use --force to time it anyway.
"""
import argparse
import hashlib
import json
import platform
import shutil
import statistics
import subprocess as sp
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT / "benchmarks" / "results" / "film-look.json"
IMAGES = ROOT / "docs" / "images"
EMPTY = "to be measured"
FRAMES, WARM = 14, 2
SIZES = {"1080p": (1920, 1080), "2160p": (3840, 2160)}
PHASES = 9

# What docs/performance.md shows: scene, how, extra arguments.
ROWS = [
    ("keeper", "Path tracer, `packed`", ["--path", "packed"]),
    ("keeper", "Film path, `--look classic`", ["--path", "film", "--look", "classic"]),
    ("keeper", "Film path", ["--path", "film"]),
    ("chronometer", "Path tracer, `packed`", ["--path", "packed"]),
    ("chronometer", "Film path, `--look classic`", ["--path", "film", "--look", "classic"]),
    ("chronometer", "Film path", ["--path", "film"]),
]
# What docs/film-look.md shows: the cost of one control is the time saved without it.
CONTROLS = [("ao", "ao=0"), ("contact", "contact=0"), ("air", "air=0"), ("skin", "skin=0"),
            ("cream", "cream=0"), ("smear", "smear=0"), ("lamp tolerance", "--strict-reuse")]
# No maps in a scene with glass, no skin on a clock.
UNUSED = {("keeper", "contact"), ("chronometer", "skin")}
# Name, arguments of the left half, crop as x, y, width, height in fractions of the frame.
PAIRS = [
    ("look", ["--look", "classic"], (0., 0., 1., 1.)),
    ("streaks", ["--film", "smear=0"], (.00, .10, .22, .44)),
    ("lens", ["--film", "cream=0,cat=0,core=0"], (.74, .0, .26, .52)),
    ("skin", ["--film", "skin=0"], (.455, .25, .19, .38)),
    ("air", ["--film", "air=0"], (.00, .06, .46, .92)),
]


def program(path):
    """The renderer as somebody typed it: on Windows ./forge means ./forge.exe."""
    exe = path.with_name(path.name + ".exe")
    return (exe if exe.is_file() and not path.is_file() else path).resolve(strict=True)


def busy():
    tool = shutil.which("nvidia-smi")
    if not tool:
        return None
    p = sp.run([tool, "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"], capture_output=True, text=True)
    return max(map(int, p.stdout.split()), default=None) if p.returncode == 0 else None


def timing(exe, scene, size, flags):
    w, h = SIZES[size]
    with tempfile.TemporaryDirectory(prefix="tmp-forge-look-") as d:
        report = Path(d) / "frames.json"
        cmd = ["render", "--scene", scene, "--width", w, "--height", h, "--spp", PHASES, "--shutter", PHASES,
               "--frames", FRAMES, "--start", 0, "--discard", "--stats-json", report, *flags]
        sp.run([exe, *map(str, cmd)], check=True, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
        data = json.loads(report.read_text())
    if not data["complete"] or data["written"] != FRAMES:
        raise SystemExit("Incomplete run: " + scene)
    frames = data["frames"][WARM:]
    gpu = [f["gpu_trace_ms"] + f["gpu_post_ms"] for f in frames]
    whole = [f["frame_ms"] for f in frames]
    return dict(scene=scene, size=size, flags=flags, frame_ms=whole, gpu_ms=gpu,
                median_ms=round(statistics.median(whole), 1), median_gpu_ms=round(statistics.median(gpu), 1),
                renderer=frames[0]["renderer"], driver=frames[0]["driver"])


def main_table(report):
    cells = {(r["scene"], tuple(r["flags"]), r["size"]): r["median_ms"] for r in report["rows"]} if report else {}
    out = ["| Scene | How | " + " | ".join(SIZES) + " |", "|---|---|" + "---:|" * len(SIZES)]
    for scene, label, flags in ROWS:
        values = [cells.get((scene, tuple(flags), s)) for s in SIZES]
        out.append(f"| {scene.capitalize()} | {label} | " +
                   " | ".join(EMPTY if v is None else f"{v:.0f} ms" for v in values) + " |")
    where = f"{report['renderer'].split('/')[0]}, driver {report['driver'].split()[-1]}" if report else EMPTY
    return "\n".join(out + ["", f"Card and driver: {where}. {PHASES} shutter phases, one sample each, median of "
                            f"{FRAMES - WARM} consecutive frames from the first command to the pixels in memory."])


def control_table(report):
    saved = {r["name"]: r["saved_gpu_ms"] for r in report["controls"]} if report else {}
    out = ["| Without | GPU time saved, Keeper | GPU time saved, Chronometer |", "|---|---:|---:|"]
    for name, _ in CONTROLS:
        cells = ["not used" if (s, name) in UNUSED else saved.get(f"{s} {name}") for s in ("keeper", "chronometer")]
        out.append(f"| `{name}` | " + " | ".join(
            EMPTY if v is None else v if isinstance(v, str) else f"{v:+.1f} ms" for v in cells) + " |")
    return "\n".join(out)


TABLES = {"docs/performance.md": ("film-table", main_table), "docs/film-look.md": ("control-table", control_table)}


def tables(report, write):
    for name, (tag, make) in TABLES.items():
        path = ROOT / name
        text = path.read_text(encoding="utf-8")
        first, last = f"<!-- {tag} -->\n", f"<!-- /{tag} -->"
        a, b = text.index(first) + len(first), text.index(last)
        if write:
            path.write_text(text[:a] + make(report) + "\n" + text[b:], encoding="utf-8", newline="\n")
        elif text[a:b] != make(report) + "\n":
            raise SystemExit(f"The table in {name} does not match {REPORT.name}. Run measure again.")


def measure(exe, force):
    load = busy()
    if load is not None and load > 10 and not force:
        raise SystemExit(f"The graphics card is {load}% busy. Times would be wrong.")
    rows, controls = [], []
    for size in SIZES:
        for scene, label, flags in ROWS:
            rows.append(timing(exe, scene, size, flags))
            print(f"{size} {scene:12} {label:32} {rows[-1]['median_ms']:8.1f} ms", flush=True)
    for scene in ("keeper", "chronometer"):
        full = timing(exe, scene, "2160p", ["--path", "film"])
        for name, change in CONTROLS:
            if (scene, name) in UNUSED:
                continue
            flags = ["--path", "film", *([change] if change.startswith("--") else ["--film", change])]
            # A strict run costs time. Report the saving of the default against it.
            other = timing(exe, scene, "2160p", flags)
            saved = round(full["median_gpu_ms"] - other["median_gpu_ms"], 1)
            controls.append(dict(name=f"{scene} {name}", saved_gpu_ms=saved, full=full["median_gpu_ms"], **other))
            print(f"2160p {scene:12} without {name:24} {saved:+8.1f} ms GPU", flush=True)
    report = dict(schema="forge-film-look/1", executable=hashlib.sha256(exe.read_bytes()).hexdigest(),
                  system=platform.platform(), renderer=rows[0]["renderer"], driver=rows[0]["driver"],
                  phases=PHASES, frames=FRAMES, warm_up=WARM, rows=rows, controls=controls)
    REPORT.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")
    tables(report, write=True)
    print("Wrote", REPORT.relative_to(ROOT), "and both tables")


def pictures(exe, width):
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise SystemExit("Install FFmpeg or add it to PATH")
    height = width * 9 // 16 // 2 * 2
    with tempfile.TemporaryDirectory(prefix="tmp-forge-look-") as d:
        def render(name, flags=()):
            out = Path(d) / (name + ".png")
            sp.run([exe, "render", "--scene", "keeper", "--path", "film", "--shutter", str(PHASES), "--spp", str(PHASES),
                    "--width", str(width), "--height", str(height), "--out", out, *flags], check=True)
            return out
        full = render("keeper")
        jpeg = ["-frames:v", "1", "-q:v", "2", "-pix_fmt", "yuvj444p"]
        sp.run([ffmpeg, "-v", "error", "-y", "-i", full, *jpeg, IMAGES / "keeper.jpg"], check=True)
        for name, flags, (x, y, w, h) in PAIRS:
            box = [round(v / 2) * 2 for v in (w * width, h * height, x * width, y * height)]
            half = "crop={}:{}:{}:{},scale=960:-2:flags=lanczos".format(*box)
            gap = "pad=iw+12:ih:0:0:white"
            sp.run([ffmpeg, "-v", "error", "-y", "-i", render(name, flags), "-i", full, "-filter_complex",
                    f"[0]{half},{gap}[a];[1]{half}[b];[a][b]hstack", *jpeg, IMAGES / f"keeper-{name}.jpg"], check=True)
    print("Wrote", 1 + len(PAIRS), "pictures to", IMAGES.relative_to(ROOT))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("measure", "pictures", "check"))
    parser.add_argument("forge", type=Path, nargs="?")
    parser.add_argument("--width", type=int, default=3840, help="for pictures, default 3840")
    parser.add_argument("--force", action="store_true", help="measure although the card is busy")
    args = parser.parse_args()
    if args.action == "check":
        tables(json.loads(REPORT.read_text(encoding="utf-8")) if REPORT.exists() else None, write=False)
        print("The tables match", REPORT.name if REPORT.exists() else "an empty report")
        return
    if not args.forge:
        parser.error("Give the path of the forge executable")
    exe = program(args.forge)
    if args.action == "measure":
        measure(exe, args.force)
    else:
        if not 640 <= args.width <= 7680 or args.width % 16:
            parser.error("Use a width from 640 to 7680, divisible by 16")
        pictures(exe, args.width)


if __name__ == "__main__":
    sys.exit(main())
