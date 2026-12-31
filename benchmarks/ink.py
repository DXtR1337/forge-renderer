"""Time and picture of --path ink.

python benchmarks/ink.py measure FORGE   times every row and writes the chapter on cost in docs/ink.md
python benchmarks/ink.py picture FORGE   renders docs/images/kite.jpg and kite-both.jpg again, needs FFmpeg
python benchmarks/ink.py since OLD NEW   compares two builds in turns: same bytes, then the time of a frame
python benchmarks/ink.py check           compares that chapter with benchmarks/results/ink.json
"""
import argparse
import hashlib
import json
import platform
import re
import shutil
import statistics
import subprocess as sp
import tempfile
import time
from pathlib import Path

from film_look import program
from minute import LIMIT, TRIES, commit, others, processor, quiet, spent

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT / "benchmarks" / "results" / "ink.json"
SINCE = ROOT / "docs" / "benchmarks" / "ink-ahead.json"
MANUAL = ROOT / "docs" / "ink.md"
IMAGES = ROOT / "docs" / "images"
SIZES = {"1080p": (1920, 1080), "2160p": (3840, 2160)}
WARM, FRAMES, ROUNDS = 4, 24, 5
ROWS = [("kite", "a new drawing in every frame", ["--ink", "hold=1"]),
        ("kite", "drawn on twos, the default", []),
        ("keeper", "drawn on twos, the default", [])]


def timing(exe, scene, size, flags):
    w, h = SIZES[size]
    with tempfile.TemporaryDirectory(prefix="tmp-forge-ink-") as d:
        stats = Path(d) / "stats.json"
        sp.run([exe, "render", "--scene", scene, "--path", "ink", "--width", str(w), "--height", str(h), "--start", "24",
                "--frames", str(WARM + FRAMES), "--discard", "--stats-json", stats, *flags],
               check=True, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
        frames = json.loads(stats.read_text(encoding="utf-8"))["frames"][WARM:]
    card = [f["gpu_trace_ms"] + f["gpu_post_ms"] for f in frames]
    whole = [f["frame_ms"] for f in frames]
    # Held and new drawings alternate, so a median would show only one of them.
    return dict(scene=scene, size=size, flags=flags, renderer=frames[0]["renderer"], driver=frames[0]["driver"],
                triangles=frames[0]["pose_triangles"], mean_gpu_ms=round(statistics.fmean(card), 1),
                mean_ms=round(statistics.fmean(whole), 1), worst_ms=round(max(whole), 1))


def table(report):
    lines = ["| Scene | How | 1080p, card | 1080p, frame | 2160p, card | 2160p, frame |", "|---|---|---:|---:|---:|---:|"]
    for i, (scene, label, _) in enumerate(ROWS):
        cells = [next(r for r in report["rows"] if (r["row"], r["size"]) == (i, size)) for size in SIZES]
        lines.append(f"| {scene.capitalize()} | {label} | " + " | ".join(
            f"{c['mean_gpu_ms']:.0f} ms | {c['mean_ms']:.0f} ms" for c in cells) + " |")
    first = report["rows"][0]
    card, driver = first["renderer"].split("/")[0], first["driver"].split()[-1]
    return "\n".join([*lines, "", f"Card and driver: {card}, driver {driver}. Mean of {report['frames']} consecutive frames after "
                      f"{report['warm_up']} for warm-up. *Frame* runs from the first command to the pixels in memory and "
                      "includes the animation of the mesh on the processor."])


def fill(report, write):
    """The chapter exists only with numbers in it: `measure` puts it before the limits of the path."""
    text = MANUAL.read_text(encoding="utf-8")
    chapter = f"## What it costs\n\n{table(report)}\n\n"
    new = re.sub(r"(?s)## What it costs\n.*?(?=## Limits\n)", "", text)
    if new.count("## Limits\n") != 1:
        raise SystemExit("docs/ink.md has no chapter on limits to put the table before")
    new = new.replace("## Limits\n", chapter + "## Limits\n")
    if write:
        MANUAL.write_text(new, encoding="utf-8", newline="\n")
    elif new != text:
        raise SystemExit("docs/ink.md does not match benchmarks/results/ink.json")


def since(old, new, force):
    """Two builds take turns on the same frames. Their pictures have to be the same, byte for byte."""
    rows = []
    for scene, size, frames in ("kite", "1080p", 240), ("kite", "2160p", 96), ("keeper", "1080p", 96):
        w, h = SIZES[size]
        clip = ["render", "--scene", scene, "--path", "ink", "--width", str(w), "--height", str(h)]
        seen = [sp.run([exe, *clip, "--start", "7", "--frames", "5", "--out", "-"], check=True, capture_output=True).stdout
                for exe in (old, new)]
        if seen[0] != seen[1]:
            raise SystemExit(f"The two builds draw {scene} differently")
        runs = {"old": [], "new": []}
        for _ in range(ROUNDS):
            for name, exe in ("old", old), ("new", new):
                card, cpu = quiet(force)
                with tempfile.TemporaryDirectory(prefix="tmp-forge-ink-") as d:
                    stats = Path(d) / "stats.json"
                    sp.run([exe, *clip, "--frames", str(frames), "--pipe-nv12", "--out", "-", "--stats-json", stats],
                           check=True, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
                    data = json.loads(stats.read_text(encoding="utf-8"))["frames"][WARM:]
                runs[name].append(dict(mean_ms=round(statistics.fmean(f["frame_ms"] for f in data), 2),
                                       mean_gpu_ms=round(statistics.fmean(f["gpu_trace_ms"] + f["gpu_post_ms"] for f in data), 2),
                                       others_card_percent=card, others_processor_percent=cpu))
        middle = {name: statistics.median(r["mean_ms"] for r in all_) for name, all_ in runs.items()}
        rows.append(dict(scene=scene, size=size, frames=frames, same_bytes=len(seen[0]), median_ms=middle, runs=runs))
        print(f"{scene} {size}: {middle['old']:.1f} ms before, {middle['new']:.1f} ms now, the same {len(seen[0])} bytes",
              flush=True)
    report = dict(schema="forge-ink-since/1", commit=commit(), measured=time.strftime("%Y-%m-%d"),
                  old=hashlib.sha256(old.read_bytes()).hexdigest(), new=hashlib.sha256(new.read_bytes()).hexdigest(),
                  system=platform.platform(), processor=processor(), renderer=data[0]["renderer"], driver=data[0]["driver"],
                  warm_up=WARM, rows=rows)
    SINCE.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("measure", "picture", "check", "since"))
    parser.add_argument("forge", type=Path, nargs="?")
    parser.add_argument("newer", type=Path, nargs="?", help="with since: the build to compare with the first one")
    parser.add_argument("--force", action="store_true", help="measure although the machine is busy")
    args = parser.parse_args()
    if args.action == "check":
        if not REPORT.exists():
            raise SystemExit("There is no benchmarks/results/ink.json: run measure on the card first")
        fill(json.loads(REPORT.read_text(encoding="utf-8")), write=False)
        print("The table matches")
        return
    if not args.forge:
        parser.error("name the forge executable")
    exe = program(args.forge)
    if args.action == "since":
        if not args.newer:
            parser.error("name two builds, the older one first")
        since(exe, program(args.newer), args.force)
        return
    if args.action == "picture":
        ffmpeg = shutil.which("ffmpeg")
        if not ffmpeg:
            raise SystemExit("Install FFmpeg or add it to PATH")
        with tempfile.TemporaryDirectory(prefix="tmp-forge-ink-") as d:
            drawn, lit = Path(d) / "drawn.png", Path(d) / "lit.png"
            for out, how in ((drawn, ["--path", "ink"]), (lit, ["--path", "film", "--shutter", "9", "--spp", "9"])):
                sp.run([exe, "render", "--scene", "kite", *how, "--width", "3840", "--height", "2160", "--out", out],
                       check=True)
            jpeg = ["-frames:v", "1", "-q:v", "3", "-pix_fmt", "yuvj444p"]
            sp.run([ffmpeg, "-v", "error", "-y", "-i", drawn, "-vf", "scale=2560:-2:flags=lanczos", *jpeg,
                    IMAGES / "kite.jpg"], check=True)
            half = "crop=1180:1180:900:800,scale=960:-2:flags=lanczos"
            sp.run([ffmpeg, "-v", "error", "-y", "-i", lit, "-i", drawn, "-filter_complex",
                    f"[0]{half},pad=iw+12:ih:0:0:white[a];[1]{half}[b];[a][b]hstack", *jpeg,
                    IMAGES / "kite-both.jpg"], check=True)
        return
    rows = []
    for size in SIZES:
        for i, (scene, label, flags) in enumerate(ROWS):
            timing(exe, scene, size, flags)  # the driver compiles what it has not seen yet
            for _ in range(TRIES):
                quiet(args.force)
                before = spent()
                row = timing(exe, scene, size, flags)
                alien = others(before)
                if args.force or (alien or 0) <= LIMIT:
                    break
            else:
                raise SystemExit("Somebody else works on this machine all the time. The times would be wrong.")
            rows.append(dict(row=i, others_processor_percent=alien, **row))
            print(f"{size} {scene:8} {label:30} {rows[-1]['mean_gpu_ms']:7.1f} ms card {rows[-1]['mean_ms']:7.1f} ms", flush=True)
    report = dict(schema="forge-ink/1", commit=commit(), system=platform.platform(), processor=processor(),
                  frames=FRAMES, warm_up=WARM, rows=rows)
    REPORT.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")
    fill(report, write=True)


if __name__ == "__main__":
    main()
