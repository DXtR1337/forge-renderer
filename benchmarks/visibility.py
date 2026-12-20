#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare bounded candidate lists and conservative subtree pruning in disposable shader directories."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
# A nonnegative token holds one 24-bit base and a seven-bit mask for the next seven triangles.
# Any unrepresentable or uncertain case takes the original path.
COMPACT = """        if (sz == 0) {
            int low = 0x7fffffff, high = -1;
            for (int a = 0; a < num; ++a)
                if (nearHits[a] <= limit) {
                    low = min(low, list[a]);
                    high = max(high, list[a]);
                }
            int key = -1;
            if (high >= 0) {
                key = -2;
                if (low <= 0xffffff && high - low <= 7) {
                    uint bits = 0u;
                    for (int a = 0; a < num; ++a)
                        if (nearHits[a] <= limit)
                            bits |= 1u << uint(list[a] - low);
                    key = low | int((bits >> 1u) << 24u);
                }
            }
            imageStore(hints, start, ivec4(key));
            return;
        }
"""
CANDIDATES = """
bool knownStatic(vec3 o, vec3 d, inout Hit h) {
    ivec2 tile = (ivec2(gl_GlobalInvocationID.xy) + ivec2(0, originRow)) / TILING;
    int key = imageLoad(hints, tile).x;
    if (key < 0)
        return key == -1;
    Hit best = h;
    uint mask = (uint(key) >> 24u) * 2u + 1u;
    int base = key & 0xffffff;
    while (mask != 0u) {
        if (!tryCandidate(o, d, base + findLSB(mask), best))
            return false;
        mask &= mask - 1u;
    }
    h = best;
    return true;
}
"""
# Maintain an entry bound for deferred siblings. Keep near ties and never bypass an uncertain subtree.
PRUNE_PUSH = """                if (max(a, b) < INF) {
                    float farEntry = max(a, b);
                    stack[top++] = uvec2(uint(flip ? u : v), floatBitsToUint(farEntry));
                }"""
PRUNE_POP = """        do {
            if (top <= 0)
                return false;
            --top;
        } while (uintBitsToFloat(stack[top].y) > h.t * 1.00001 + .00001);
        ix = int(stack[top].x);"""


def variant(folder, key):
    shutil.copytree(ROOT / "shaders", folder)
    if key in ("packed", "tiles"):
        return
    path = folder / "intersect.glsl"
    text = path.read_text()
    if key == "mask":
        beam = folder / "beam.glsl"
        src = beam.read_text()
        start = src.index("        if (sz == 0)")
        end = src.index("        at = st[--sz]", start)
        beam.write_text(src[:start] + COMPACT + src[end:])
        start = text.index("bool knownStatic")
        first = text.index("        return a == -1;\n", start) + len("        return a == -1;\n")
        last = text.rindex("#endif")
        text = (text[:start] + "bool tryCandidate(vec3 o, vec3 d, int a, inout Hit h) {\n"
                + text[first:last] + CANDIDATES + text[last:])
    elif key == "bound":
        text = text.replace("int stack[44];", "uvec2 stack[44];")
        push = """                if (max(a, b) < INF)
                    stack[top++] = flip ? u : v;"""
        pop = """        if (top <= 0)
            break;
        ix = stack[--top];"""
        if text.count(push) != 1 or text.count(pop) != 1:
            raise ValueError("This shader has a different stack layout")
        text = text.replace(push, PRUNE_PUSH).replace(pop, PRUNE_POP)
    else:
        raise ValueError(key)
    path.write_text(text)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(output, exe, keys, case, dims, rounds):
    w, h, samples, shutter = dims
    scene = ["--scene", case, "--start", "95"]
    if case == "exposure":
        scene = ["--input", output / "capture.forge", "--start", "25", "--fps", "6", "--exposure", "1"]
    jobs = []
    for trial in range(-1, rounds):
        pivot = max(trial, 0) % len(keys)
        order = keys[pivot:] + keys[:pivot]
        for key in order[::-1] if trial // len(keys) % 2 else order:
            traversal = "tiles" if key in ("tiles", "mask") else "packed"
            folder = output / key
            stat, hdr, png = (folder / ("shot." + ext) for ext in ("json", "f32", "png"))
            cmd = [exe, "render", "--shaders", folder, "--path", traversal, "--filter", "off", "--batch", 2,
                   "--width", w, "--height", h, "--spp", samples, "--shutter", shutter, "--stats-json", stat,
                   "--audit", "--sums", hdr, "--out", png, "--force", *scene]
            start = time.perf_counter()
            with (output / "details.log").open("ab") as log:
                subprocess.run(list(map(str, cmd)), stdout=log, stderr=log, check=True, timeout=180)
            process = 1000 * (time.perf_counter() - start)
            payload = json.loads(stat.read_bytes())
            frame = payload["frames"][0]
            if not (payload["complete"] and payload["written"] == 1):
                raise ValueError("Partial frame")
            row = dict(key=key, round=trial, process_ms=process, hdr=sha(hdr), png=sha(png), **frame)
            jobs.append(row)
            if trial == -1:
                print(case, key, row["renderer"], row["hdr"][:10], round(process), flush=True)
    for name in keys:
        samples0 = [j for j in jobs if j["key"] == name and j["round"] >= 0]
        print(case, name, *(round(statistics.median(j[k] for j in samples0), 3)
                            for k in ("gpu_trace_ms", "frame_ms", "process_ms")), flush=True)
    same = all(len({j[k] for j in jobs}) == 1 for k in ("hdr", "png"))
    print(case, "all results identical", same, flush=True)
    return dict(case=case, dimensions=dims, samples=jobs, equal=same)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("forge", type=Path)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--rounds", type=int, default=8, choices=(4, 8, 16))
    args = parser.parse_args()
    output = args.output
    output.mkdir(parents=True)
    shutil.copyfile(args.capture, output / "capture.forge")
    keys = ["packed", "bound", "tiles", "mask"]
    archive = dict(exe=sha(args.forge), scene=sha(args.capture), script=sha(Path(__file__)), runs=[], modules={})
    for key in keys:
        variant(output / key, key)
        archive["modules"][key] = {p.name: sha(p) for p in (output / key).glob("*.glsl")}
    for case, dims in [("meridian", (512, 288, 48, 1)), ("eclipse", (512, 288, 48, 1)),
                       ("exposure", (512, 288, 54, 9))]:
        archive["runs"].append(run(output, args.forge, keys, case, dims, args.rounds))
        (output / "visibility.json").write_text(json.dumps(archive, indent=2, allow_nan=False) + "\n")


if __name__ == "__main__":
    main()
