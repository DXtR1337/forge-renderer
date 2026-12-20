#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Develop each saved light solution against the full negative and remeasure four regions."""
import argparse
import hashlib
import json
from pathlib import Path
import math
import shutil
import subprocess as sp
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT / "tools"))
from negative import Negative

# Pixel rectangles [left, top, width, height] in the original 960 x 540 capture.
DIAL = [400,200,64,64]
HOLD = [[423,429,113,33], [662,235,34,34], [466,239,28,28]]
ROOM = [80,271,65,60]
SOURCE = "74af4259c2fa10cef05948ac4d434be281805daa6637a9ff45ec07e70b464b28"


def check(ok, why):
    if not ok:
        raise ValueError(why)


def verify(result):
    check(result["source"] == SOURCE, "unexpected negative")
    free, held, limited = result["runs"]
    for row, areas in zip(result["runs"], [[], HOLD, HOLD+[ROOM]]):
        q = row["request"]["meter"]
        check(q["box"] == DIAL and q["ev"] == .4 and q.get("protect",[]) == areas, "fixture")
        answer = row["response"]
        check(answer["ok"], "request failed")
        if row is limited:
            check(not answer["reachable"] and answer["range_ev"][1] < .4
                  and "file" not in answer and "actual_ev" not in row,"unreachable grade")
            continue
        check(answer["reachable"] and answer["file"].endswith(".json"),"missing recipe")
        actual = row["actual_ev"]
        check(len(actual)==4 and abs(actual[0]-.4) < 1e-5,"target error")
        if row is held:
            check(len(answer["held_ev"]) == 3 and all(abs(x) <= .050001 for x in actual[1:]),"held fields")
            check(max(abs(x-y) for x,y in zip(actual[1:],answer["held_ev"])) < 1e-5,"prediction")
        print("EV on developed RGB", *(round(x,7) for x in actual))
    print("EV achievable with fourth constraint", limited["response"]["range_ev"])


def measure(exe, path, tmp, save):
    import numpy as np
    local = tmp / "Meridian.fneg"
    shutil.copyfile(path, local)
    plate = Negative(local)
    check(plate.identity == SOURCE, "Use Meridian.fneg from the release")
    jobs = []
    for areas in [[],HOLD,HOLD+[ROOM]]:
        q = dict(file=local.name, box=DIAL, ev=.4, save=True)
        if areas:
            q["protect"] = areas
        jobs.append({"meter":q})
    stdin = "".join(json.dumps(job)+"\n" for job in jobs)
    proc = sp.run([exe,"agent","--root",tmp,"--max-samples","0"],input=stdin,text=True,
                  check=True,capture_output=True,timeout=60)
    answers = [json.loads(line) for line in proc.stdout.splitlines()]
    check(len(answers) == 3 and len(list(tmp.glob("grade*.json"))) == 2,"expected two saved solutions")

    def read(rgb):
        return [float(rgb[y:y+h,x:x+w].mean(axis=(0,1), dtype=np.float64) @ [.2126,.7152,.0722])
                for x,y,w,h in [DIAL,*HOLD]]

    neutral = read(plate.develop(None))
    runs = []
    for i, (job,answer) in enumerate(zip(jobs,answers)):
        row = dict(request=job,response=answer)
        if "file" in answer:
            file = tmp / answer["file"]
            solution = json.loads(file.read_bytes())
            developed = read(plate.develop(solution))
            row["actual_ev"] = [math.log2(x/y) for x,y in zip(developed,neutral)]
            row["recipe"] = hashlib.sha256(file.read_bytes()).hexdigest()
        runs.append(row)
    result = dict(source=plate.identity,binary=hashlib.sha256(exe.read_bytes()).hexdigest(),runs=runs)
    verify(result)
    if save:
        with save.open("xb") as out:
            out.write((tmp / answers[1]["file"]).read_bytes())
    return result


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--verify", type=Path)
    cli.add_argument("--exe", type=Path)
    cli.add_argument("--negative", type=Path)
    cli.add_argument("--output", type=Path)
    cli.add_argument("--save", type=Path)
    args = cli.parse_args()
    if args.verify:
        verify(json.loads(args.verify.read_bytes()))
    elif args.exe and args.output and args.negative:
        with tempfile.TemporaryDirectory(prefix="tmp-forge-lighting-") as tmp:
            result = measure(args.exe.resolve(),args.negative,Path(tmp),args.save)
        with args.output.open("x", encoding="utf-8") as file:
            json.dump(result,file,indent=2)
            file.write("\n")
    else:
        cli.error("Use --verify DATA or --exe FORGE --negative Meridian.fneg --output DATA")
