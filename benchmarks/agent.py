#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Measure a real, warm Forge stdio session. No GPU, network service or model calls."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import subprocess as sp
import sys
import tempfile
from time import perf_counter_ns

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from negative import Negative, digest

PROJECT = json.loads((ROOT / "examples/film.json").read_bytes())
CHANGES = [
    {"edit":{"id":"dial","ev":0.2}},
    {"edit":{"id":"halo","zoom":[1.72,1.08]}},
    {"add":{"id":"echo","from":"dial","trim":[108,120],"reverse":True}},
    {"edit":{"id":"halo","roll":[6,-3]}},
    {"edit":{"id":"dial","orbit":[-36,2]}},
    {"edit":{"id":"halo","light":1.12}},
    {"edit":{"id":"echo","light":1.1}},
    {"edit":{"id":"dial","ease":"out"}},
    {"edit":{"id":"halo","ev":-0.1}},
    {"order":["dial","echo","halo"]},
]
BOX = [400,200,64,64]


def check(condition, message):
    if not condition:
        raise ValueError(message)


def encode(obj):
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=True)


def sha(obj):
    return hashlib.sha256(encode(obj).encode()).hexdigest()


@contextmanager
def pipe(exe, root, protocol):
    with sp.Popen([exe, protocol, "--max-samples", "0", "--root", root],
                  stdin=sp.PIPE, stdout=sp.PIPE) as proc:
        def send(obj):
            line = encode(obj)
            proc.stdin.write(line.encode()+b"\n")
            proc.stdin.flush()
            wire = proc.stdout.readline().decode().rstrip("\r\n")
            reply = json.loads(wire)
            if protocol == "mcp":
                check(reply["id"] == obj["id"] and "result" in reply, "MCP reply")
                reply = reply["result"]
            return reply, (line, wire)

        schema = None
        if protocol == "mcp":
            send({"jsonrpc":"2.0","id":0,"method":"initialize","params":{
                "protocolVersion":"2025-11-25","capabilities":{},
                "clientInfo":{"name":"bench","version":"1"}}})
            proc.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
            listed, _ = send({"jsonrpc":"2.0","id":1,"method":"tools/list"})
            check(len(listed["tools"]) == 1, "one tool")
            schema = encode(listed["tools"][0])

        def call(obj, i=2):
            request = obj if protocol == "agent" else {
                "jsonrpc":"2.0","id":i,"method":"tools/call",
                "params":{"name":"forge_film","arguments":obj}}
            res, payload = send(request)
            if protocol == "mcp":
                check(len(res["content"]) == 1, "unexpected image")
                res = json.loads(res["content"][0]["text"])
            check(res["ok"], res)
            return res, payload

        try:
            yield call, schema
        finally:
            proc.stdin.close()
            check(proc.wait(timeout=10) == 0, "server exited abnormally")


def counts(lines, tokenizer):
    return {"bytes":sum(len(line.encode()) for line in lines),
            "tokens":sum(len(tokenizer.encode(line)) for line in lines)}


def sequence(exe, protocol, tokenizer, rounds):
    result = {}
    with tempfile.TemporaryDirectory(prefix="tmp-agent-") as root, pipe(exe,root,protocol) as (call,schema):
        if schema:
            result["tool"] = dict(**counts([schema],tokenizer), schema=schema)
        for i in range(-1, rounds):
            for batch in (i % 2 == 0, i % 2 != 0):
                check(call({"project":PROJECT})[0]["frames"] == 240, "starting timeline")
                ops = [{"batch":CHANGES}] if batch else CHANGES
                start = perf_counter_ns()
                replies = [call(op, 100+j) for j,op in enumerate(ops)]
                micros = (perf_counter_ns()-start)/1000
                state = call({"action":"show"})[0]["project"]
                check(replies[-1][0]["frames"] == 252, "edited length")
                check([s["id"] for s in state["shots"]] == ["dial","echo","halo"], "order")
                if batch:
                    call({"action":"undo"})
                    check(call({"action":"show"})[0]["project"] == PROJECT, "transactional undo")
                key = "batch" if batch else "individual"
                io = [list(pair) for _,pair in replies]
                if key not in result:
                    result[key] = dict(us=[], io=io, project_sha256=sha(state),
                                       input=counts([p[0] for p in io],tokenizer),
                                       output=counts([p[1] for p in io],tokenizer))
                row = result[key]
                check(io == row["io"] and row["project_sha256"] == sha(state), "inconsistent runs")
                if i >= 0:
                    row["us"].append(micros)
    return result


def meter(exe, path, rounds, tokenizer):
    import numpy as np
    neg = Negative(path)
    check((neg.width,neg.height,len(neg.phases)) == (960,540,9), "use the Meridian release exposure")
    check(path.name == "Meridian.fneg", "use the release file name")
    x,y,w,h = BOX
    # Compare with the layers of the full negative, read through the independent Python reader.
    light = {}
    with path.open("rb") as src:
        for ph, planes in neg.chunks(src, 0, neg.height):
            layers = [v[y:y+h,x:x+w].mean(axis=(0,1), dtype=np.float64) @ [.2126,.7152,.0722]
                      for v in planes]
            light[ph["step"]] = np.array([sum(layers),*layers[:2]])/ph["samples"]
    light[None] = sum(light[ph["step"]]*(ph["samples"]/neg.spp) for ph in neg.phases)
    checks = []
    with pipe(exe, path.resolve().parent, "agent") as (call,_):
        def read(params):
            return call({"meter":{"file":path.name,"box":BOX,**params}})
        for step, (base,a,b) in light.items():
            for edit in ({"ev":0.4},{"a":8},{"b":8},{"ev":8}):
                fields = dict(edit)
                if step is not None:
                    fields["step"] = step
                response, _ = read(fields)
                checks.append({"params":fields,"values":response,"truth":[float(base),float(a),float(b)]})
        tests = {"all":{"ev":0.4},"center":{"ev":0.4,"step":0}}
        probes = {}
        for i in range(-1, rounds):
            for key in list(tests)[::1 if i % 2 else -1]:
                start = perf_counter_ns()
                response, io = read(tests[key])
                micros = (perf_counter_ns()-start)/1000
                row = probes.setdefault(key,dict(us=[],io=io,input=counts(io[:1],tokenizer),
                                                 output=counts(io[1:],tokenizer)))
                check(io == row["io"], "unstable readings")
                if i >= 0:
                    row["us"].append(micros)
    return dict(sha256=neg.identity, size=path.stat().st_size, box=BOX, probes=probes, checks=checks)


def verify(info, tokenizer):
    for mode in ("agent", "mcp"):
        rows = info[mode]
        check(rows["individual"]["project_sha256"] == rows["batch"]["project_sha256"], "project mismatch")
        if "tool" in rows:
            tool = rows["tool"]
            check(json.loads(tool["schema"])["name"] == "forge_film", "schema")
            if tokenizer:
                check(tool == dict(**counts([tool["schema"]],tokenizer),schema=tool["schema"]), "schema tokens")
            print("tool", tool["tokens"], "tokens")
        for key in ("individual","batch"):
            row = rows[key]
            ops = [{"batch":CHANGES}] if key == "batch" else CHANGES
            check(len(row["us"]) == info["rounds"] and min(row["us"]) > 0, "time samples")
            io = row["io"]
            check(len(io) == len(ops), "reply count")
            for op, (query, reply) in zip(ops,io):
                q, r = json.loads(query), json.loads(reply)
                if mode == "mcp":
                    q = q["params"]["arguments"]
                    r = json.loads(r["result"]["content"][0]["text"])
                check(q == op and r["ok"] and r["remaining"] == 0, "message payload")
            for i,k in enumerate(("input","output")):
                lines = [p[i] for p in io]
                check(sum(len(line.encode()) for line in lines) == row[k]["bytes"], "wire size")
                if tokenizer:
                    check(row[k] == counts(lines,tokenizer), "token count")
            print(mode, key, median(row["us"]), "us", row["input"]["tokens"], "+",
                  row["output"]["tokens"], "tokens")
    if "meter" in info:
        m = info["meter"]
        check(m["box"] == BOX and len(m["checks"]) == 40, "meter fixture")
        max_ev = 0
        for row in m["checks"]:
            p, v = row["params"], row["values"]
            base,a,b = row["truth"]
            step = p.get("step")
            total = 144+BOX[2]*BOX[3]*12*(19 if step is None else 3 if step == 0 else 4)
            check(v["bytes"] == total and math.isclose(base,v["base"],rel_tol=6e-6), "plate or extent")
            y = base + (v["a"]-1)*a + (v["b"]-1)*b
            check(math.isclose(y,v["y"],rel_tol=1.1e-5), "light projection")
            if "ev" in p:
                check(v["reachable"] == (p["ev"] == 0.4), "gain limits")
                if v["reachable"]:
                    max_ev = max(max_ev,abs(math.log2(y/base)-p["ev"]))
            else:
                check((v["a"],v["b"]) == (p.get("a",1),p.get("b",1)), "explicit gains")
        check(max_ev < 1e-5, "EV target error")
        for name,row in m["probes"].items():
            check(len(row["us"]) == info["rounds"] and min(row["us"]) > 0, "probe repeats")
            print(name, median(row["us"]), "us", row["output"]["tokens"], "reply tokens")
        print("max EV error using returned gains",max_ev)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--negative", type=Path)
    parser.add_argument("--rounds", default=20, type=int)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--verify",type=Path)
    parser.add_argument("--tokens", action="store_true",help="also recompute archived token counts with tiktoken")
    args = parser.parse_args()
    tokenizer = None
    if not args.verify or args.tokens:
        import tiktoken
        tokenizer = tiktoken.get_encoding("o200k_base")
    if args.verify:
        verify(json.loads(args.verify.read_bytes()),tokenizer)
        return
    if not args.exe or not args.output or args.rounds < 2:
        parser.error("Choose --verify FILE or --exe FORGE --output FILE [--negative Meridian.fneg]")
    info = dict(binary=digest(args.exe), platform=sys.platform, rounds=args.rounds, encoding=tokenizer.name,
                tiktoken=tiktoken.__version__)
    for mode in ("agent","mcp"):
        info[mode] = sequence(args.exe.resolve(),mode,tokenizer,args.rounds)
    if args.negative:
        info["meter"] = meter(args.exe.resolve(),args.negative,args.rounds,tokenizer)
    verify(info,tokenizer)
    with args.output.open("x", encoding="utf-8") as dst:
        json.dump(info,dst,indent=2)
        dst.write("\n")


if __name__ == "__main__":
    main()
