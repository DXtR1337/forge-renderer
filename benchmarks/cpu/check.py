#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recompute the CPU experiment from its raw timing records. No compiler or GPU required."""
import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1] / "results"
DEFAULT = ROOT / "cpu" / "ryzen.json"


def summary(record):
    names = record["names"]
    n = len(names)
    assert len(set(names)) == len(record["sha256"]) == n
    for case in record["scenes"]:
        print(case["scene"], names)
        assert len(case["checks"]) == n and len(set(map(tuple, case["checks"]))) == 1
        size, fingerprint = case["checks"][0]
        assert len(fingerprint) == 64
        layout = case["layout"]
        assert size == sum(12 + faces * 120 + nodes * 32 for _, _, faces, nodes, _ in layout)
        phases = len(layout) // 2
        assert [(p, mode) for p, mode, *_ in layout] == [
            (i, update) for i in range(phases + 1) for update in range(1 + int(i >= 2))]
        counts = [Counter() for _ in names]
        samples = []
        for run in case["runs"]:
            assert sorted(run["order"]) == list(range(n))
            for pos, index in enumerate(run["order"]):
                counts[index][pos] += 1
            figures = []
            for index in range(n):
                values = run["steps"][str(index)]
                raw = values["ns"]
                assert min(raw) > 0 and len(raw) == 3 * len(layout)
                second = []
                for rep in (1, 2):
                    times = raw[len(layout)*rep:len(layout)*(rep + 1)]
                    builds = [v for (p, mode, *_), v in zip(layout, times) if p and not mode]
                    refits = [v for (_, mode, *_), v in zip(layout, times) if mode]
                    second.append((times[0], sum(builds), builds[0] + sum(refits),
                                   median(refits), values["process_ns"]))
                figures.append([median(pair)/1e6 for pair in zip(*second)])
            samples.append(figures)
        assert all(len(c) == n and len(set(c.values())) == 1 for c in counts)
        for k, label in enumerate(("fixed", "moving", "first + refits", "one refit", "whole process")):
            t = [[run[j][k] for run in samples] for j in range(n)]
            middle = [median(v) for v in t]
            print(label, "medians (ms)", " ".join(f"{x:.4f}" for x in middle))
            if label == "moving":
                for i, key in enumerate(names):
                    ratios = [a/b for a, b in zip(t[0], t[i])]
                    print(f"  {key}: {min(t[i]):.3f}-{max(t[i]):.3f} ms, "
                          f"paired {median(ratios):.3f}x, {sum(x > 1 for x in ratios)}/{len(ratios)} faster")


def device(record):
    rows = record["measurements"]
    for case in ("small", "study"):
        group = [r for r in rows if r["case"] == case]
        assert len(group) == 14
        for i in range(-1, 6):
            pair = [r for r in group if r["pair"] == i]
            assert [r["builder"] for r in pair] == (["avx2", "scalar"] if i % 2 else ["scalar", "avx2"])
            assert all(pair[0][key] == pair[1][key] for key in ("hdr", "png", "width", "height", "spp"))
        print(case, "scalar avx2")
        for key in ("cpu_build_ms", "gpu_trace_ms", "frame_ms", "process_ms"):
            print(key, *(round(median(r[key] for r in group if r["pair"] >= 0 and r["builder"] == b), 3)
                         for b in ("scalar", "avx2")))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Run the verifier without -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path, nargs="?", default=DEFAULT)
    args = parser.parse_args()
    summary(json.loads(args.data.read_bytes()))
    if args.data == DEFAULT:
        device(json.loads((ROOT / "t4" / "builder.json").read_bytes()))
