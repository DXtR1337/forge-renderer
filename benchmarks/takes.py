#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Same-scene camera audition. Two builds, alternating order and empty caches."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics
import subprocess as sp
import tempfile
import time

SHOT = {"id":"dial","frames":120,"start":1.73,"orbit":[-38,1],"zoom":[1.1,1.66],
        "roll":[-13,5],"track":"core","scene":"meridian"}
PATCHES = [{}, {"at":[.34,.42],"zoom":1.9,"roll":-14}, {"at":[.70,.47],"roll":19,"orbit":-66},
           {"orbit":60,"zoom":.85,"ev":.45}, {"orbit":137,"zoom":1.18,"roll":-6}, {"zoom":2.38,"at":[.52,.62]}]
COST = 6*320*180*3


def check(ok,why):
    if not ok:
        raise ValueError(why)


def run(exe,root,frame):
    req = {"try":PATCHES,"frame":frame}
    ops = [{"project":SHOT}, req, {"action":"show"}, req, {"pick":2}, {"action":"show"},
           {"action":"undo"},{"action":"show"}]
    lines = "".join(json.dumps(q)+"\n" for q in ops)
    start = time.perf_counter_ns()
    proc = sp.run([exe,"agent","--root",root,"--max-samples",str(COST)],input=lines,
                  capture_output=True,text=True,timeout=240)
    ms = round((time.perf_counter_ns()-start)/1e6,3)
    check(not proc.returncode,proc.stderr[-500:])
    output = [json.loads(q) for q in proc.stdout.splitlines()]
    check(len(output) == len(ops) and all(t["ok"] for t in output),output[:2])
    check(output[2]["project"] == output[7]["project"] == SHOT, "mutation or undo")
    check(output[5]["project"] == dict(SHOT,**PATCHES[1]), "wrong selection")
    first,cached = output[1],output[3]
    img = (root/first["file"]).read_bytes()
    check(img == (root/cached["file"]).read_bytes(),"cache changed the image")
    return dict(process_ms=ms,first=first,cached=cached,sha256=hashlib.sha256(img).hexdigest())


def verify(rows):
    hashes = set()
    for i,rec in enumerate(rows):
        order = ["before","shared"][::1 if i%2 else -1]
        check(rec["order"] == order,"pair order")
        for name in order:
            sample = rec[name]
            first,repeat = sample["first"], sample["cached"]
            check(first["samples"] == COST and first["new"] == repeat["reuse"] == first["choices"] == 6,
                  "missing views")
            check(first["remaining"] == repeat["samples"] == repeat["new"] == 0,"budget")
            check(first["frame"] == repeat["frame"] == rec["frame"],"frame")
            check(first["bytes"] == repeat["bytes"] == 1147672,"PNG")
        check(rec["before"]["sha256"] == rec["shared"]["sha256"], "changed preview")
        hashes.add(rec["shared"]["sha256"])
    check(len(hashes) == len(rows) and len(rows) >= 5,"coverage")
    for name in ("before","shared"):
        print(name, "median ms (sheet, cached, session)",
              statistics.median(r[name]["first"]["ms"] for r in rows[1:]),
              statistics.median(r[name]["cached"]["ms"] for r in rows[1:]),
              statistics.median(r[name]["process_ms"] for r in rows[1:]))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--verify",type=Path)
    cli.add_argument("--measure",nargs=2,type=Path,metavar=("BEFORE","AFTER"))
    cli.add_argument("--output",type=Path)
    args = cli.parse_args()
    if args.verify:
        verify(json.loads(args.verify.read_bytes())["pairs"])
    elif args.measure and args.output:
        apps = dict(zip(("before","shared"),map(Path.resolve,args.measure)))
        rows = []
        binaries = {name:hashlib.sha256(p.read_bytes()).hexdigest() for name,p in apps.items()}
        for i,frame in enumerate([60, 33,41,52,59,61,72,81,87]):
            order = ["before","shared"][::1 if i%2 else -1]
            record = dict(frame=frame, order=order)
            for name in order:
                with tempfile.TemporaryDirectory(prefix="tmp-take-") as temp:
                    record[name] = run(apps[name],Path(temp),frame)
            print(frame, record["before"]["first"]["ms"], record["shared"]["first"]["ms"], flush=True)
            rows.append(record)
        verify(rows)
        with args.output.open("x",encoding="utf-8") as file:
            json.dump(dict(executables=binaries,pairs=rows),file,indent=2)
            file.write("\n")
    else:
        cli.error("Use --verify DATA or --measure BEFORE AFTER --output DATA")
