#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plan consistency and report rejection tests. No GL or subprocesses."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
import candidates
import tune


class Tuning(unittest.TestCase):
    def test_shader_edits(self):
        src = {p.name: p.read_text(encoding="utf-8") for p in candidates.SHADERS.glob("*.glsl")}
        for key in candidates.TRIALS:
            result = candidates.candidate(src, key)
            self.assertEqual(len([s for s in src if src[s] != result[s]]), 1)
            with self.assertRaises((ValueError, KeyError)):
                candidates.candidate(result, key)

    def test_balanced_pairs(self):
        for sweep in tune.SWEEPS:
            modes = tune.SWEEPS[sweep][-1]
            jobs = list(tune.schedule(sweep, 4, 4))
            self.assertEqual(len(jobs), 5*len(modes))
            for i in [1, 3]:
                a, b = [[n for r, n, _ in jobs if r == trial] for trial in (i, i+1)]
                self.assertEqual(a, b[::-1])
                self.assertEqual(set(a), set(modes))
            for name in modes:
                settings, counts = tune.settings(sweep, name, 4)
                self.assertGreaterEqual(counts["dispatches"], settings["shutter"])
                self.assertGreaterEqual(counts["batch"], 1)
                requested = tune.dispatch_rows(counts["rows"])
                self.assertEqual(requested % 8, 0)
                self.assertEqual(min(settings["height"], requested), counts["rows"])
        self.assertEqual(tune.dispatch_rows(180), 184)

    def test_reports(self):
        sha = "1" * 64
        shaders = dict(base={"trace.glsl": sha}, rotation={"trace.glsl": "2" * 64})
        files = dict(exe=sha, rays=sha, fixture=sha, source={"shaders/trace.glsl": sha}, shaders=shaders)
        data = dict(format=1, device=["test", "driver"], rounds=2, frames=2, sweep="seed", files=files,
                    rays={"base": True, "rotation": True}, jobs=[])
        for r, name, n in tune.schedule("seed", 2, 2):
            rows = []
            _, counts = tune.settings("seed", name, n)
            for i in range(n):
                row = dict.fromkeys(tune.TIMES, 1)
                row.update(counts, frame=95+i, pose_triangles=1, pose_nodes=1, pose_bytes=2416, waits=0,
                           buffer_bytes=2416, rgba=sha, f32=sha, rgba_diff=0, f32_diff=0)
                rows.append(row)
            data["jobs"].append(dict(round=r, name=name, process_ms=10, flags=tune.flags("seed", name), frames=rows))
        with redirect_stdout(io.StringIO()):
            tune.verify(data)
            for key, bad in (("rgba_diff", 5), ("frame", 99), ("refits", 1), ("f32", "a" * 64),
                             ("gpu_trace_ms", float("nan")), ("flushes", 99), ("pose_bytes", 0)):
                saved, row[key] = row[key], bad
                with self.assertRaises(ValueError):
                    tune.verify(data)
                row[key] = saved
            data["jobs"].pop()
            with self.assertRaises(ValueError):
                tune.verify(data)


if __name__ == "__main__":
    unittest.main()
