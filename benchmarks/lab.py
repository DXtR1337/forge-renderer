#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Validate a Forge timing suite and optionally write an offline, bilingual report."""
import argparse
from contextlib import redirect_stdout
import csv
from hashlib import sha256
import io
import json
import math
from pathlib import Path

import probes
import tune
from tune import require

HERE = Path(__file__).resolve().parent
ARCHIVE = HERE / "results/t4"
FIXTURE = "5f5ab4b6726a1abc232214612d742eb6b619f84313ad39ff936eed056e9725c8"
ORDER = ("paired", "orbit", "horizon", "motion", "submit", "shader", "heavy", "high",
         "geometry", "geometry64", "geometry-motion", "seed", "sequence")


def file_data(path):
    raw = path.read_bytes()
    return json.loads(raw), sha256(raw).hexdigest()


def compact(data):
    """Include every measured timing, and audit images including the first frame and warm-ups."""
    sweep = data["sweep"]
    width, height, samples, phases, strip, baseline, labels = tune.SWEEPS[sweep]
    modes = {}
    for label in labels:
        jobs = [j for j in data["jobs"] if j["name"] == label]
        counted = jobs[1:]
        audit = [r for j in jobs for r in j["frames"]]
        rows = [r for j in counted for r in j["frames"][1:]]
        stable = all(len({r[k] for r in audit if r["frame"] == f}) == 1
                     for k in ("rgba", "f32") for f in {r["frame"] for r in audit})
        config, _ = tune.settings(sweep, label, data["frames"])
        values = {t: [r[t] for r in rows] for t in tune.TIMES}
        values["process_ms"] = [j["process_ms"] for j in counted]
        counts = {k: [min(r[k] for r in rows), max(r[k] for r in rows)] for k in tune.COUNTS}
        ray_check = data["rays"][tune.shader(label)]
        cfg = ["--rows", str(tune.dispatch_rows(rows[0]["rows"])), *jobs[0]["flags"]]
        changed = {k: sum(r[k + "_diff"] for r in audit) for k in ("rgba", "f32")}
        valid = stable and ray_check and not any(changed.values())
        modes[label] = dict(values=values, counts=counts, flags=" ".join(cfg),
                            shader=tune.shader(label), stable=stable, rays=ray_check, changes=changed,
                            valid=valid, checked=len(audit), filter=config["filter"])
    return dict(width=width, height=height, samples=samples, phases=phases, strip=strip,
                first=tune.first_frame(sweep), frames=data["frames"], rounds=data["rounds"],
                baseline=baseline, labels=labels, modes=modes, processes=len(data["jobs"]),
                rendered=sum(len(j["frames"]) for j in data["jobs"]))


def atlas_data(data):
    probes.verify(data)
    result = {}
    for mode in ("planes", "atlas"):
        jobs = [j for j in data["jobs"] if j["mode"] == mode and j["round"]]
        job = jobs[0]
        result[mode] = dict(total=[j["total_s"] for j in jobs], field=[j["field_s"] for j in jobs],
                            gpu=[sum(j["field"]["trace_ms"]) / 1000 for j in jobs],
                            files=job["diffuse_images"], cache=job["cache_sha256"])
    return result


def check_reel():
    with (ARCHIVE / "reel.csv").open(newline="", encoding="utf-8") as file:
        frames = list(csv.DictReader(file))
    require(len(frames) == 600, "full camera study")
    for i, row in enumerate(frames):
        require((int(row["frame"]), int(row["width"]), int(row["height"])) == (i, 1920, 1080), "reel order")
        require((row["path"], row["shutter"], row["spp"], row["filter"]) == ("packed", "5", "60", "cuda"),
                "reel recipe")
        require(all(math.isfinite(float(x)) and float(x) >= 0 for k, x in row.items() if k.endswith("_ms")),
                "reel clocks")
    print("Camera study, 600 frames, %.3f s sum of frame_ms" % (sum(float(r["frame_ms"]) for r in frames)/1000))


def collect(directory=None):
    """One device per page. Supplying a folder disables all bundled T4 callouts."""
    stock = directory is None
    directory = ARCHIVE / "sweeps" if stock else directory
    paths = sorted(directory.glob("*.json"))
    require(0 < len(paths) <= len(ORDER), "one or more timing reports")
    db = dict(stock=stock, device=None, reports={})
    native = {}
    require(set(ORDER) == set(tune.SWEEPS), "current sweep list")
    for path in paths:
        data, digest = file_data(path)
        with redirect_stdout(io.StringIO()):
            tune.verify(data)
        name = data["sweep"]
        require(name not in db["reports"], "one report per sweep")
        require(all(isinstance(x, str) and 0 < len(x) <= 256 for x in data["device"]), "device strings")
        if db["device"] is None:
            db["device"] = data["device"]
        require(db["device"] == data["device"], "same device and driver")
        files = data["files"]
        native_id = (files["exe"], files["rays"], files["shaders"]["base"])
        alternate = name in tune.LAYOUT_REPORTS
        require(native.setdefault(alternate, native_id) == native_id, "consistent binaries and shaders")
        if stock:
            require(path.stem == name and data["rounds"] == data["frames"] == 4, "published design")
            if name not in tune.CUTS and name not in tune.PROCEDURAL:
                require(files["fixture"] == FIXTURE, "scene bytes")
        report = compact(data)
        report["digest"] = digest
        db["reports"][name] = report
        print(name, report["rendered"], "images including warm-ups")
    db["order"] = [s for s in ORDER if s in db["reports"]]
    if stock:
        require(db["order"] == list(ORDER), "all published sweeps")
        data, digest = file_data(ARCHIVE / "probes.json")
        require(data["device"] == db["device"] and data["files"]["scene"] == FIXTURE, "probe inputs")
        require(data["files"]["binary"] == native[False][0] and data["files"]["shaders"] == native[False][2],
                "probe renderer")
        db["light"] = atlas_data(data)
        db["light"]["digest"] = digest
        reference, _ = file_data(ARCHIVE / "bake.json")
        require(reference["cache_sha256"] == db["light"]["atlas"]["cache"], "original viewer cache")
        check_reel()
    print(len(paths), "reports,", sum(r["processes"] for r in db["reports"].values()), "renderer launches,",
          sum(r["rendered"] for r in db["reports"].values()), "frames")
    return db


def write(db, dest):
    template = (HERE / "lab.html").read_text(encoding="utf-8")
    token = "__FORGE_LAB__"
    require(template.count(token) == 1, "template")
    payload = json.dumps(db, ensure_ascii=True, separators=(",", ":"), allow_nan=False).replace("<", "\\u003c")
    script = (HERE / "lab.js").read_text(encoding="utf-8")
    html = template.replace("__LAB_SCRIPT__", script).replace(token, payload)
    with dest.open("x", encoding="utf-8", newline="\n") as out:
        out.write(html)
    print(sha256(html.encode("utf-8")).hexdigest(), dest.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, help="directory with your unzipped tune.py reports")
    parser.add_argument("--output", type=Path, help="write a new standalone HTML file after validation")
    args = parser.parse_args()
    db = collect(args.input)
    if args.output:
        write(db, args.output)


if __name__ == "__main__":
    main()
