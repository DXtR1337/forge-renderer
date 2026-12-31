#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Render whole minutes of film to finished files and time them.

  python benchmarks/minute.py measure ./build/forge   render every row, write the report and the tables
  python benchmarks/minute.py table                   write the tables again from the report, no GPU
  python benchmarks/minute.py check                   compare the tables with the report, no GPU

Every row goes through tools/film.py, the same helper that the README uses, and ends with a closed MP4.
The clock starts before that helper does. The script needs FFmpeg and an NVIDIA encoder, or --software.
Close everything else first. The script waits up to ten minutes for a quiet card and processor before
each row, and repeats a row when others worked on the processor meanwhile. Use --force to time it anyway.
The report is saved after every row. --rows measures single rows, which join the report of the same build.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import statistics
import subprocess as sp
import sys
import tempfile
import time
from pathlib import Path

from film_look import busy, program

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT / "docs" / "benchmarks" / "minute.json"
CPUINFO, STAT = Path("/proc/cpuinfo"), Path("/proc/stat")
LIMIT = 10  # percent of the card or of the processor that others may use
TRIES = 6  # of one row, when others disturb it
FPS, MINUTE, SHORT = 24, 1440, 48
FHD, UHD = (1920, 1080), (3840, 2160)
DRAWN = ("Drawn, `--path ink`", ["--path", "ink"])
LIT = ("Lit, `--path film`, 9 shutter phases", ["--path", "film", "--shutter", "9", "--spp", "9"])
TRACED = ("Path traced, `--path packed`, 24 samples", ["--path", "packed", "--shutter", "3", "--spp", "24"])
# Scene, how, size, frames. The README shows the whole minutes, docs/performance.md shows every row.
ROWS = [("kite", DRAWN, FHD, MINUTE), ("kite", DRAWN, UHD, MINUTE),
        ("meridian", LIT, FHD, MINUTE), ("keeper", LIT, FHD, MINUTE),
        ("meridian", LIT, UHD, SHORT), ("keeper", LIT, UHD, SHORT),
        ("meridian", TRACED, FHD, SHORT)]
TITLES = {"kite": "The Kite", "meridian": "Meridian", "keeper": "The Keeper"}


def processor():
    name = re.search(r"model name\s*:\s*(.+)", CPUINFO.read_text()) if CPUINFO.exists() else None
    return f"{name.group(1) if name else platform.processor()}, {os.cpu_count()} threads"


def spent():
    """Seconds since the start of the machine: of all threads, busy ones, and busy with our own children."""
    if not STAT.exists():
        return None
    numbers = list(map(int, STAT.read_text().split("\n")[0].split()[1:9]))
    own = os.times()
    ticks = os.sysconf("SC_CLK_TCK")
    return sum(numbers) / ticks, (sum(numbers) - numbers[3] - numbers[4]) / ticks, own[2] + own[3]


def others(before):
    """Share of the processor that others used since then, in percent. Only Linux tells."""
    now = spent()
    if not now:
        return None
    every, busy_, own = (b - a for a, b in zip(before, now))
    return max(0, round(100 * (busy_ - own) / max(every, .01)))


def quiet(force):
    """Wait up to ten minutes until nobody else needs the machine. Returns what others use, in percent."""
    for _ in range(300):
        before = spent()
        time.sleep(2)
        card, cpu = busy(), others(before)
        if force or ((card or 0) <= LIMIT and (cpu or 0) <= LIMIT):
            return card, cpu
    raise SystemExit(f"Others use {card}% of the card and {cpu}% of the processor. Times would be wrong.")


def probe(movie):
    tool = shutil.which("ffprobe")
    if not tool:
        raise SystemExit("ffprobe is missing. It comes with FFmpeg")
    data = json.loads(sp.run([tool, "-v", "error", "-count_packets", "-select_streams", "v:0", "-show_entries",
                              "stream=codec_name,width,height,nb_read_packets,duration", "-of", "json", movie],
                             check=True, capture_output=True, text=True).stdout)["streams"][0]
    return data["codec_name"], data["width"], data["height"], int(data["nb_read_packets"]), float(data["duration"])


def film(exe, scene, how, size, frames, software):
    label, flags = how
    args = ["--scene", scene, *flags, "--frames", str(frames), "--fps", str(FPS), "--width", str(size[0]),
            "--height", str(size[1]), "--pipe-nv12", *([] if software else ["--nvenc"])]
    with tempfile.TemporaryDirectory(prefix="tmp-forge-minute-", dir=".") as d:
        movie, stats = Path(d) / f"{scene}.mp4", Path(d) / "frames.json"
        before, start = spent(), time.perf_counter()
        sp.run([sys.executable, "-B", ROOT / "tools" / "film.py", exe, movie, *args, "--stats-json", stats],
               check=True, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
        wall, alien = time.perf_counter() - start, others(before)
        codec, w, h, packets, seconds = probe(movie)
        data = json.loads(stats.read_text(encoding="utf-8"))
        weight = movie.stat().st_size
    if (w, h, packets) != (*size, frames) or abs(seconds - frames / FPS) > .01:
        raise SystemExit(f"The movie of {scene} has {packets} frames of {w} x {h} and lasts {seconds} s")
    if not data["complete"] or data["written"] != frames:
        raise SystemExit("Incomplete run: " + scene)
    each = [round(f["frame_ms"], 1) for f in data["frames"]]
    gpu = [round(f["gpu_trace_ms"] + f["gpu_post_ms"], 1) for f in data["frames"]]
    pose = [f["cpu_pose_ms"] for f in data["frames"]]
    return dict(scene=scene, how=label, width=w, height=h, frames=frames, command=["tools/film.py", *args],
                wall_s=round(wall, 2), others_processor_percent=alien, mean_ms=round(statistics.fmean(each[1:]), 1),
                p95_ms=sorted(each[1:])[int(.95 * (frames - 1))], mean_gpu_ms=round(statistics.fmean(gpu[1:]), 1),
                mean_pose_ms=round(statistics.fmean(pose[1:]), 1), codec=codec, file_bytes=weight, movie_s=seconds,
                frame_ms=each, gpu_ms=gpu, renderer=data["frames"][0]["renderer"], 
                driver=data["frames"][0]["driver"])


def clock(seconds):
    whole = round(seconds)
    return f"{whole // 60} min {whole % 60} s" if whole >= 60 else f"{whole} s"


def caption(report):
    encoder = "on the processor with libx264" if report["software"] else "on the same card"
    return (f"{report['renderer'].split('/')[0]}, driver {report['driver'].split()[-1]}, {report['processor']}. "
            f"H.264, encoded {encoder}.")


def short_table(report):
    out = ["| Scene | How | Size | One frame | One minute of film, saved |", "|---|---|---:|---:|---:|"]
    for r in report["rows"]:
        if r["frames"] == MINUTE:
            out.append(f"| {TITLES[r['scene']]} | {r['how']} | {r['width']} × {r['height']} | {r['mean_ms']:.0f} ms | "
                       f"**{clock(r['wall_s'])}** |")
    return "\n".join([*out, "", caption(report)])


def long_table(report):
    out = ["| Scene | How | Size | Frames | Mean frame | Slowest 5% from | Card | Start to finished file | File |",
           "|---|---|---:|---:|---:|---:|---:|---:|---:|"]
    for r in report["rows"]:
        out.append(f"| {TITLES[r['scene']]} | {r['how']} | {r['width']} × {r['height']} | {r['frames']:,} | "
                   f"{r['mean_ms']:.1f} ms | {r['p95_ms']:.1f} ms | {r['mean_gpu_ms']:.1f} ms | {r['wall_s']:.1f} s | "
                   f"{r['file_bytes'] / 1e6:.0f} MB |")
    return "\n".join([*out, "", caption(report)])


def polish_table(report):
    names = {DRAWN[0]: "Rysunek, `--path ink`", LIT[0]: "Światło, `--path film`, 9 faz migawki"}
    out = ["| Scena | Jak | Rozmiar | Jedna klatka | Minuta filmu z zapisem |", "|---|---|---:|---:|---:|"]
    for r in report["rows"]:
        if r["frames"] == MINUTE:
            out.append(f"| {TITLES[r['scene']]} | {names[r['how']]} | {r['width']} × {r['height']} | "
                       f"{r['mean_ms']:.0f} ms | **{clock(r['wall_s'])}** |")
    return "\n".join([*out, "", f"{report['renderer'].split('/')[0]}, sterownik {report['driver'].split()[-1]}, "
                                f"{report['processor'].replace('threads', 'wątków')}. H.264, "
                                f"{'libx264 na procesorze' if report['software'] else 'koduje ta sama karta'}."])


TABLES = {"README.md": short_table, "docs/performance.md": long_table, "docs/pl.md": polish_table}


def tables(report, write):
    if len(report["rows"]) != len(ROWS):
        raise SystemExit(f"{REPORT.name} has {len(report['rows'])} of {len(ROWS)} rows. Measure the rest.")
    for name, make in TABLES.items():
        path = ROOT / name
        text = path.read_text(encoding="utf-8")
        first, last = "<!-- minute-table -->\n", "<!-- /minute-table -->"
        a, b = text.index(first) + len(first), text.index(last)
        if write:
            path.write_text(text[:a] + make(report) + "\n" + text[b:], encoding="utf-8", newline="\n")
        elif text[a:b] != make(report) + "\n":
            raise SystemExit(f"The table in {name} does not match {REPORT.name}. Run measure again.")


def commit():
    p = sp.run(["git", "-C", ROOT, "rev-parse", "HEAD"], capture_output=True, text=True)
    return p.stdout.strip() if p.returncode == 0 else None


def key(row):
    return row["scene"], row["how"], row["width"], row["height"], row["frames"]


def save(report):
    text = json.dumps(report, indent=1, ensure_ascii=False)
    # One line for each long list of numbers.
    text = re.sub(r"\[\s+([-\d.,\s]+?)\s+\]", lambda m: "[" + re.sub(r"\s+", " ", m.group(1)) + "]", text)
    REPORT.write_text(text + "\n", encoding="utf-8", newline="\n")


def measure(exe, software, force, only):
    ffmpeg = sp.run(["ffmpeg", "-version"], capture_output=True, text=True).stdout.split("\n")[0].split(" Copyright")[0]
    build = dict(schema="forge-minute/1", commit=commit(), executable=hashlib.sha256(exe.read_bytes()).hexdigest(),
                 system=platform.platform(), processor=processor(), ffmpeg=ffmpeg, software=software, fps=FPS)
    rows = {}
    if only and REPORT.exists():
        old = json.loads(REPORT.read_text(encoding="utf-8"))
        if any(old[k] != v for k, v in build.items()):
            raise SystemExit(f"{REPORT.name} comes from another build or machine. Measure all rows again.")
        rows = {key(r): r for r in old["rows"]}
    order = [(scene, how[0], *size, frames) for scene, how, size, frames in ROWS]
    for i, (scene, how, size, frames) in enumerate(ROWS):
        if only and i not in only:
            continue
        film(exe, scene, how, size, 2, software)  # the driver compiles what it has not seen yet
        disturbed = []
        for _ in range(TRIES):
            card, cpu = quiet(force)
            r = film(exe, scene, how, size, frames, software)
            if force or (r["others_processor_percent"] or 0) <= LIMIT:
                break
            # The load decides, never the time. What was thrown away stays in the report.
            disturbed.append(dict(wall_s=r["wall_s"], mean_ms=r["mean_ms"],
                                  others_processor_percent=r["others_processor_percent"]))
            print(f"{scene:9} again: others took {r['others_processor_percent']}% of the processor", flush=True)
        else:
            raise SystemExit("Somebody else works on this machine all the time. The times would be wrong.")
        if any((r["renderer"], r["driver"]) != (o["renderer"], o["driver"]) for o in rows.values()):
            raise SystemExit("The rows come from different cards or drivers. Measure all rows again.")
        rows[order[i]] = dict(measured=time.strftime("%Y-%m-%d"), others_card_percent_before=card,
                              others_processor_percent_before=cpu, disturbed=disturbed, **r)
        print(f"{scene:9} {size[0]:4} x {size[1]:4} {frames:5} frames {r['mean_ms']:8.1f} ms each, "
              f"pose {r['mean_pose_ms']:6.1f} ms, card {r['mean_gpu_ms']:7.1f} ms, file after {r['wall_s']:7.1f} s, "
              f"others took {r['others_processor_percent']}% of the processor", flush=True)
        report = dict(build, renderer=r["renderer"], driver=r["driver"], rows=[rows[k] for k in order if k in rows])
        save(report)
    if len(rows) < len(ROWS):
        print(f"{len(rows)} of {len(ROWS)} rows are in {REPORT.name}. The tables wait for the rest.")
        return
    tables(report, write=True)
    print("Wrote", REPORT.relative_to(ROOT), "and the tables in", ", ".join(TABLES))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("measure", "table", "check"))
    parser.add_argument("forge", type=Path, nargs="?")
    parser.add_argument("--software", action="store_true", help="encode with libx264 on the processor")
    parser.add_argument("--force", action="store_true", help="measure although the machine is busy")
    parser.add_argument("--rows", type=lambda s: [int(v) for v in s.split(",")], help="only these, from 0. They join the report of the same build")
    args = parser.parse_args()
    if args.action != "measure":
        tables(json.loads(REPORT.read_text(encoding="utf-8")), write=args.action == "table")
        print("The tables match", REPORT.name)
        return
    if not args.forge:
        parser.error("Give the path of the forge executable")
    measure(program(args.forge), args.software, args.force, args.rows)


if __name__ == "__main__":
    main()
