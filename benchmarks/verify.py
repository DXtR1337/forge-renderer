#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recompute the Meridian tables from post-write markers. Only the standard library is needed."""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import re
from statistics import median
from struct import pack

from suite import MAIN, RASTER, SWEEP, ENGINES, schedule, repeats

ROOT = Path(__file__).resolve().parent
TAGS = {12: MAIN, **{n: [tag] for n, tag in SWEEP.items()}}


def require(ok, label):
    if not ok:
        raise ValueError(f"Invalid record: {label}")


def aggregate(jobs, extra=False):
    def med(x):
        return round(median(x), 4)

    rows = {}
    for spp, tags in TAGS.items():
        if extra and spp > 12:
            tags = [tags[0] + suffix for suffix in ("", "b", "c")]
        for engine in ENGINES:
            if spp != 12 and engine == RASTER:
                continue
            group = [jobs[f"{tag}-{engine}"] for tag in tags if f"{tag}-{engine}" in jobs]
            values = [dt for run in group for dt in run["next_ms"]]
            length = str(1 if engine == RASTER else spp)
            row = {
                "processes": len(group),
                "intervals": len(values),
                "first_ms": med([r["first_ms"] for r in group]),
                "next_ms": med(values),
                "total_ms": med([r["total_ms"] for r in group]),
                "per_process_next_ms": [med(r["next_ms"]) for r in group],
                "min_ms": min(values), "max_ms": max(values),
            }
            if engine.startswith("webgl"):
                row["draw_read_ms"] = med([dt for r in group for dt in r["webgl"]["frameMs"][1:]])
            rows.setdefault(engine, {})[length] = row
    return rows


def check(report, base=None):
    spec = report["settings"]
    expected = list(schedule())
    require(spec["order"] == [list(v) for v in expected], "schedule")
    if "repeat_settings" in report:
        extra = report["repeat_settings"]
        require(extra["order"] == [list(v) for v in repeats()], "repeat schedule")
        for key, value in spec["files"].items():
            require(extra["files"].get(key, extra["files"].get("build/" + key)) == value, key)
        expected += list(repeats())
    sha = spec["files"]["meridian.forge"]
    jobs = report["runs"]
    # A stopped campaign must be explicitly identified and can omit only the final job.
    interrupted = report.get("interrupted")
    if interrupted is not None:
        final = expected[-1]
        require(interrupted.get("job") == f"{final[0]}-{final[3][-1]}" and
                interrupted.get("saved_frames") == 0 and interrupted.get("reason"), "stop record")
        expected[-1] = (*final[:3], final[3][:-1])
    require(len(jobs) == sum(len(v[3]) for v in expected), "run count")
    for tag, spp, count, engines in expected:
        for engine in engines:
            key = f"{tag}-{engine}"
            row = jobs[key]
            require((row["width"], row["height"]) == (512, 288), key)
            require(row["tag"] == tag and row["engine"] == engine, key)
            require(row["scene_sha256"] == sha and row["input_frames"] == count, key)
            require(row["spp"] == (1 if engine == RASTER else spp), key)
            markers = row["finish_ms"]
            require(len(markers) == count and markers[0] == row["first_ms"] > 0, key)
            require(math.isfinite(row["total_ms"]) and row["total_ms"] >= markers[-1], key)
            require(all(b > a for a, b in zip(markers, markers[1:])), key)
            require([round(b-a, 4) for a, b in zip(markers, markers[1:])] == row["next_ms"], key)
            outputs = row["outputs"]
            require(len(outputs) == len(set(outputs.values())) == count, key)
            require(all(re.fullmatch(r"[a-f0-9]{64}", v) for v in outputs.values()), key)
            if engine.startswith("webgl"):
                g = row["webgl"]
                require(g["count"] == count and g["spp"] == row["spp"], key)
                require(len(g["frameMs"]) == count and all(0 < v < 1e6 for v in g["frameMs"]), key)
                require(len(g["projectionErrors"]) == count and max(g["projectionErrors"]) < .001, key)
                require(not re.search(r"swiftshader|llvmpipe|basic render", g["gpu"], re.I), key)
            else:
                require([int(r["frame"]) for r in row["internal_frames"]] == list(range(95, 95+count)), key)
    summary = aggregate(jobs, "repeat_settings" in report)
    require(report["results"] == summary, "aggregates")
    require(set(report["views"]) == {f"{m}-{n}" for m, samples in summary.items() for n in samples}, "views")
    for key, entry in report["views"].items():
        name, size = key.rsplit("-", 1)
        tag = TAGS[max(12, int(size))][0]
        require(entry["source_sha256"] == next(iter(jobs[f"{tag}-{name}"]["outputs"].values())), key)
        if base:
            view = base / "views" / (key + ".png")
            raw = view.read_bytes()
            require(raw[:8] == b"\x89PNG\r\n\x1a\n" and raw[16:24] == pack(">II", 512, 288), key)
            require(sha256(raw).hexdigest() == entry["png_sha256"], key)
    return summary


def check_slabs(data, report):
    """Check the separate two-kernel campaign against matched frame digests in the suite."""
    files = report["settings"]["files"]
    require(data["scene_sha256"] == files["meridian.forge"], "slab test scene")
    require(data["executable_sha256"] == files["forge.exe"], "slab test executable")
    before, after = data["before"], data["after"]
    require(set(before["shaders"]) == set(after["shaders"]) == {"common.glsl", "intersect.glsl"},
            "slab test shaders")
    for name in after["shaders"]:
        require(before["shaders"][name] != after["shaders"][name] == files[name], name)
    require(before["revision"] != after["revision"], "slab test revisions")
    plan = {"warm": (12, 1), **{tag: (12, 6) for tag in MAIN + ["postcheck"]},
            **{tag: (n, 6) for n, tag in SWEEP.items()},
            **{f"check{n}": (n, 3) for n in (32, 64, 128)}, "hq2": (256, 3)}
    keys = {tag + "-forge" for tag in plan}
    count = 0
    for series in (before, after):
        require(set(series["runs"]) == keys, "slab test schedule")
        for tag, (n, length) in plan.items():
            key = tag + "-forge"
            run = series["runs"][key]
            require((run["tag"], run["spp"], run["input_frames"]) == (tag, n, length), key)
            require((run["engine"], run["width"], run["height"]) == ("forge", 512, 288), key)
            require(run["scene_sha256"] == data["scene_sha256"], key)
            markers = run["finish_ms"]
            require(len(markers) == length and run["first_ms"] == markers[0] > 0, key)
            require(math.isfinite(run["total_ms"]) and run["total_ms"] >= markers[-1], key)
            require(all(b > a for a, b in zip(markers, markers[1:])), key)
            require([round(b-a, 4) for a, b in zip(markers, markers[1:])] == run["next_ms"], key)
            reference = report["runs"][TAGS[n][0] + "-forge"]["outputs"]
            require(len(run["outputs"]) == length, key)
            expected = {f"rgb-{i:06d}.pfm": reference[f"rgb-{i:06d}.pfm"]
                        for i in range(95, 95+length)}
            if length == 1:
                expected = {"rgb.pfm": reference["rgb-000095.pfm"]}
            require(run["outputs"] == expected, key)
            if series is after:
                count += length
    return count, [median(s["runs"]["hq-forge"]["next_ms"]) for s in (before, after)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path, nargs="?", default=ROOT / "results" / "meridian.json")
    parser.add_argument("--slabs", type=Path, help="Paired before/after slab timing records for this report")
    args = parser.parse_args()
    data = json.loads(args.report.read_text(encoding="utf-8"))
    results = check(data, args.report.parent)
    if args.slabs:
        count, times = check_slabs(json.loads(args.slabs.read_text(encoding="utf-8")), data)
        print(f"{count} matching file digest pairs. Median at 256 spp, {times[0]:.2f} to {times[1]:.2f} ms")
    if "interrupted" in data:
        print("Stopped before the first image of", data["interrupted"]["job"])
    print("Engine       spp    first ms     next ms   total ms   intervals")
    for engine, samples in results.items():
        for n, row in samples.items():
            print(f"{engine:10} {n:>5} {row['first_ms']:11.2f} {row['next_ms']:11.2f} "
                  f"{row['total_ms']:10.2f} {row['intervals']:11}")
    print(len(data["runs"]), "processes,", sum(r["input_frames"] for r in data["runs"].values()),
          "saved frames,", len(data["views"]), "images verified")


if __name__ == "__main__":
    main()
