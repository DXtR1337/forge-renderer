#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixed-affinity Linux benchmark. Usage: python run.py A B [C...] -- demo.forge ..."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def sha(path):
    with open(path, "rb") as src:
        return hashlib.file_digest(src, "sha256").hexdigest()


def cycle(command, scene, dump=None):
    args = [command, scene] + ([dump] if dump else [])
    begin = time.perf_counter_ns()
    run = subprocess.run(args, check=True, stdout=subprocess.PIPE, timeout=30)
    total = time.perf_counter_ns() - begin
    rows = []
    for line in run.stdout.decode("ascii").splitlines():
        p, i, r, f, n, d, t = map(int, line.split())
        if p not in range(3) or i < 0 or r not in (0, 1) or t <= 0:
            raise ValueError(f"invalid timer row from {command}")
        rows.append([p, i, r, f, n, d, t])
    return dict(process_ns=total, rows=rows)


def measure(commands, scene):
    trial = dict(scene=Path(scene).name, input_sha256=sha(scene), checks=[], runs=[])
    with tempfile.TemporaryDirectory(prefix="tmp-bvh-", dir=".") as scratch:
        for i, command in enumerate(commands):
            dump = Path(scratch) / f"{i}.bin"
            cycle(command, scene, dump)
            trial["checks"].append([dump.stat().st_size, sha(dump)])
            dump.unlink()
    if len(set(map(tuple, trial["checks"]))) != 1:
        raise ValueError("tree or attribute mismatch")
    k = len(commands)
    indices = list(range(k))
    for command in commands:
        cycle(command, scene)
    for _ in range(2 if k > 2 else 3):
        for start in range(k):
            order = indices[start:] + indices[:start]
            for seq in (order, order[::-1]):
                frame = {"order": seq, "steps": {}}
                for j in seq:
                    data = cycle(commands[j], scene)
                    rows = data.pop("rows")
                    count = len(rows) // 3
                    layout = [row[1:6] for row in rows[:count]]
                    if (not count or [n for n in range(3) for _ in range(count)] != [r[0] for r in rows]
                            or 3 * layout != [row[1:6] for row in rows]
                            or layout != trial.setdefault("layout", layout)):
                        raise ValueError("different layout, phase order or number of passes")
                    data["ns"] = [row[6] for row in rows]
                    frame["steps"][str(j)] = data
                trial["runs"].append(frame)
    return trial


def main():
    idx = sys.argv.index("--")
    commands, scenes = sys.argv[1:idx], sys.argv[idx + 1:]
    names = [Path(p).name for p in commands]
    if not 2 <= len(set(names)) == len(commands) <= 6 or not scenes:
        raise SystemExit(__doc__)
    cores = os.sched_getaffinity(0)
    if len(cores) != 1:
        raise SystemExit("Pin this command to one CPU with taskset.")
    results = dict(names=names, sha256=[sha(p) for p in commands], core=next(iter(cores)),
                   scenes=[measure(commands, scene) for scene in scenes])
    print(json.dumps(results, separators=(",", ":"), allow_nan=False))


if __name__ == "__main__":
    main()
