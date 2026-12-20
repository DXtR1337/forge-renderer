#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Validate the raw log and save timings and common-curve previews to a new directory."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import statistics

from native.compare import read, quality, cv2, display, np
from suite import schedule, repeats
from verify import aggregate, check, require, TAGS


def read_json(p):
    def invalid(value):
        raise ValueError(f"Nonfinite JSON value {value}")
    return json.loads(p.read_text(encoding="utf-8"), parse_constant=invalid)


def frame(directory, name, digest):
    require(Path(name).name == name and name.startswith("rgb") and Path(name).suffix in (".pfm", ".exr"), name)
    p = directory / name
    require(sha256(p.read_bytes()).hexdigest() == digest, name)
    pixels = read(p)
    require(pixels.shape == (288, 512, 3) and np.isfinite(pixels).all() and
            pixels.std() > .01 and pixels.mean() > .0001, name)
    return pixels


def collect(root, dest, extra=None, stop=None):
    spec = read_json(root / "settings.json")
    jobs = {}
    inputs = {tag: root for tag, *_ in schedule()}
    plan = list(schedule())
    if extra:
        inputs.update({tag: extra for tag, *_ in repeats()})
        plan += list(repeats())
    if stop:
        require(extra and stop.strip(), "a stop reason and a second block are required")
        tag, spp, count, engines = plan[-1]
        last = tag + "-" + engines[-1]
        require(not (extra / last / "times.json").exists() and
                not list((extra / last).glob("rgb*")), "final job must have saved zero frames")
        plan[-1] = (tag, spp, count, engines[:-1])
    for tag, _, _, engines in plan:
        for engine in engines:
            key = tag + "-" + engine
            directory = inputs[tag] / key
            row = read_json(directory / "times.json")
            if engine in ("cycles", "eevee"):
                meta = read_json(directory / "blender.json")
                require(meta["triangles"] == 109240 and meta["frames"] == row["internal_frames"], key)
                row["blender"] = {k: meta[k] for k in ("engine", "version", "device")}
            row["outputs"] = dict(sorted(row["outputs"].items()))
            checked = [frame(directory, name, h) for name, h in row["outputs"].items()]
            require(all(not np.array_equal(a, b) for a, b in zip(checked, checked[1:])), key)
            jobs[key] = row

    def images(tag, engine):
        key = tag + "-" + engine
        for name, digest in jobs[key]["outputs"].items():
            yield frame(root / key, name, digest)

    report = {"format": 1, "settings": spec, "runs": jobs, "results": aggregate(jobs, bool(extra)), "views": {}}
    if stop:
        report["interrupted"] = {"job": last, "reason": stop, "saved_frames": 0}
    if extra:
        report["repeat_settings"] = read_json(extra / "settings.json")
    dest.mkdir(parents=True, exist_ok=False)
    (dest / "views").mkdir()
    for engine, samples in report["results"].items():
        for n in samples:
            tag = TAGS[max(12, int(n))][0]
            key = f"{engine}-{n}"
            linear = next(images(tag, engine))
            rgb = display(linear)
            ok, encoded = cv2.imencode(".png", rgb[:, :, ::-1], [cv2.IMWRITE_PNG_COMPRESSION, 9])
            require(ok and np.array_equal(cv2.imdecode(encoded, -1)[:, :, ::-1], rgb), key)
            (dest / "views" / (key + ".png")).write_bytes(encoded.tobytes())
            detail = {
                "source_sha256": next(iter(jobs[f"{tag}-{engine}"]["outputs"].values())),
                "png_sha256": sha256(encoded.tobytes()).hexdigest(),
            }
            if int(n) < 256:
                # The single-pass raster is compared to the same raster with subpixel sampling.
                ref = "webgl-aa" if engine == "webgl-1" else engine
                errors = [quality(a, b) for a, b in zip(images(tag, engine), images("hq", ref))]
                detail["reference"] = ref + "-256"
                detail["mean_over_six_frames"] = {k: statistics.mean(e[k] for e in errors) for k in errors[0]}
            report["views"][key] = detail
    check(report, dest)
    name = dest / "meridian.json"
    name.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    print("Validated", len(jobs), "processes and", len(report["views"]), "views", name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--extra", type=Path, help="Second measurement block from suite.py --extra")
    parser.add_argument("--stopped-last", metavar="REASON", help="Document a final job stopped before its first image")
    args = parser.parse_args()
    collect(args.raw, args.output, args.extra, args.stopped_last)


if __name__ == "__main__":
    main()
