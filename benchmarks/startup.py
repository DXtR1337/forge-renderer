#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Warm shot planning and fresh scene extraction with the released Meridian Stage."""
import argparse
from contextlib import ExitStack
import hashlib
import json
import math
from pathlib import Path
import shutil
from statistics import median
import subprocess as sp
import tempfile
from time import perf_counter_ns

STAGE = "f910f58225a9f3f1ca3e603281a9464ba121164fe6b82dab0a438b5d818f354f"
SCENE = "e6d9a9d0f47802bcef857152b9a5f4879a3bc5fb291c8309083ba316032ad0c7"
EXAMPLE = Path(__file__).resolve().parents[1] / "examples" / "film.json"


def check(ok, why):
    if not ok:
        raise ValueError(why)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(exes, stage, tmp):
    png = tmp / "Meridian-Stage.png"
    shutil.copyfile(stage, png)
    check(sha(png) == STAGE, "Use the released Stage PNG")
    runs = {}
    report = dict(binaries=list(map(sha, exes)), stage=STAGE, scene=SCENE, results=runs)
    for name in ("plan", "stage", "unpack"):
        times = [[], []]
        project = json.loads(EXAMPLE.read_bytes()) if name == "plan" else dict(scene=png.name, seconds=2)
        payload = json.dumps(dict(project=project)).encode() + b"\n"
        response = None
        with ExitStack() as stack:
            sessions = []
            if name != "unpack":
                for exe in exes:
                    cmd = [exe, "agent", "--root", tmp, "--max-samples", "0"]
                    session = stack.enter_context(sp.Popen(cmd, stdin=sp.PIPE, stdout=sp.PIPE))
                    sessions.append(session)
                    stack.callback(session.terminate)
            for i in range(-1, 12):
                for j in (i % 2, (i+1) % 2):
                    if sessions:
                        session = sessions[j]
                        begin = perf_counter_ns()
                        session.stdin.write(payload)
                        session.stdin.flush()
                        row = json.loads(session.stdout.readline())
                        elapsed = perf_counter_ns()-begin
                        if response is None:
                            response = row
                        check(response == row and row.get("ok"), "Planning receipts differ")
                    else:
                        begin = perf_counter_ns()
                        cmd = sp.run([exes[j], "export", "--input", png, "--out", "-"],
                                     capture_output=True, timeout=30, check=True)
                        elapsed = perf_counter_ns()-begin
                        check(hashlib.sha256(cmd.stdout).hexdigest() == SCENE, "Changed scene")
                    if i >= 0:
                        times[j].append(round(elapsed / 1e6, 5))
            for session in sessions:
                session.stdin.close()
                check(session.wait(timeout=10) == 0, "Session failed")
        runs[name] = dict(ms=times, response=response)
    return report


def verify(report):
    check(report["stage"] == STAGE and report["scene"] == SCENE, "Different input")
    check(len(report["binaries"]) == 2 and
          all(len(bytes.fromhex(value)) == 32 for value in report["binaries"]), "Missing build identifiers")
    for title, frames, spp in [("plan",240,40), ("stage",120,24), ("unpack",0,0)]:
        row = report["results"][title]
        result = row["response"]
        if frames:
            check(result["ok"] and result["new"] == result["frames"] == frames and not result["reuse"]
                  and result["samples"] == 1920*1080*frames*spp and result["remaining"] == 0,
                  "Unexpected planning result")
        else:
            check(result is None, "Unexpected extraction metadata")
        a,b = row["ms"]
        check(len(a) == len(b) == 12 and all(math.isfinite(x) and x > 0 for x in a+b), "Timing series")
        print(title, "median ms", median(a), median(b), "ratio", round(median(a)/median(b), 3),
              "faster pairs", sum(x > y for x,y in zip(a,b)), "of", len(a))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--verify", type=Path)
    cli.add_argument("--measure", type=Path, nargs=2, metavar=("BEFORE", "AFTER"))
    cli.add_argument("--stage", type=Path)
    cli.add_argument("--output", type=Path)
    args = cli.parse_args()
    if args.verify:
        verify(json.loads(args.verify.read_bytes()))
    elif args.measure and args.stage and args.output:
        with tempfile.TemporaryDirectory(prefix="tmp-forge-startup-") as folder:
            data = measure([p.resolve() for p in args.measure], args.stage, Path(folder))
        verify(data)
        with args.output.open("x", encoding="utf-8") as file:
            json.dump(data, file, indent=2)
            file.write("\n")
    else:
        cli.error("Use --verify DATA or --measure BEFORE AFTER --stage Meridian-Stage.png --output DATA")
