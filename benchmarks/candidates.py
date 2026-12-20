# SPDX-License-Identifier: MIT
"""Generate single-variable shader trials under a new temporary directory.

These modules never overwrite the shader tree. An exact source match is
intentional. Investigate an edit before reusing a comparison on new code.
"""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "shaders"
TRIALS = ("branch", "early", "static", "split", "rotation", "old-mask")


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected one shader fragment {old!r}")
    return text.replace(old, new)


def specialize(source):
    """Expand traversal for each combination of two constant call arguments."""
    head, rest = source.split("bool walk(vec3 o, vec3 d, bool dynamic, bool shadow, inout Hit h) {")
    body, tail = rest.split("bool blocked(")
    variants = []
    for dynamic in (False, True):
        for shadow in (False, True):
            func = ("moving" if dynamic else "fixed") + ("Shadow" if shadow else "Closest")
            code = re.sub(r"\bdynamic\b", str(dynamic).lower(), body)
            code = re.sub(r"\bshadow\b", str(shadow).lower(), code)
            variants.append("bool " + func + "(vec3 o, vec3 d, inout Hit h) {" + code)
    dispatch = """bool walk(vec3 o, vec3 d, bool dynamic, bool shadow, inout Hit h) {
    if (dynamic) {
        if (shadow) return movingShadow(o,d,h);
        return movingClosest(o,d,h);
    }
    if (shadow) return fixedShadow(o,d,h);
    return fixedClosest(o,d,h);
}
"""
    return head + "".join(variants) + dispatch + "bool blocked(" + tail


def candidate(source, trial):
    marker = "// Generated Forge trial "
    if any(marker in module for module in source.values()):
        raise ValueError("Start each trial from the same unmodified shader tree")
    result = dict(source)
    common, hit, trace = "common.glsl", "intersect.glsl", "trace.glsl"
    padding = """    vec3 t0 = min(l, r) - padding;
    vec3 t1 = max(l, r) + padding;"""
    if trial == "branch":
        result[common] = replace(result[common], padding, """    vec3 t0 = min(l, r), t1 = max(l, r);
    if (any(notEqual(padding, vec3(0.)))) {
        t0 -= padding;
        t1 += padding;
    }""")
    elif trial == "old-mask":
        # Historical control from 2277221. The old conservative treatment
        # misses a culling opportunity tested by flatSlabs(). Keep the test.
        result[common] = replace(result[common], "vec3(1e29), flatAxis);", "vec3(0.), flatAxis);")
        result[common] = replace(result[common], padding, """    bvec3 flatAxis = equal(iv, vec3(0.));
    vec3 t0 = mix(min(l, r), vec3(-INF), flatAxis);
    vec3 t1 = mix(max(l, r), vec3(INF), flatAxis);""")
    elif trial == "early":
        # An experiment, not a proof of seam safety at arbitrary scales.
        for expr, condition in (("float u = dot(s, g) * invDet;", "u < -.00001 || u > 1.00001"),
                                ("float v = dot(d, q) * invDet;", "v < -.00001 || u + v > 1.00001")):
            anchor = "                " + expr
            result[hit] = replace(result[hit], anchor, anchor + "\n                if (" + condition + ") continue;")
    elif trial == "static":
        snippet = """    if (moving > 0 && walk(o, d, true, true, h))
        return true;
    return walk(o, d, false, true, h);"""
        result[hit] = replace(result[hit], snippet, "#ifdef TINTED_SHADOW\n" + snippet + """
#else
    if (walk(o, d, false, true, h)) return true;
    return moving > 0 && walk(o, d, true, true, h);
#endif""")
    elif trial == "split":
        result[hit] = specialize(result[hit])
    elif trial == "rotation":
        loop = "    for (int sampleIndex = firstSample; sampleIndex < endSample; sampleIndex++) {"
        result[trace] = replace(result[trace], loop + """
        seed = hash(id * 25567u + 123u);
        float si = float(sampleIndex);
        vec2 freq = square(), f2 = square(), f3 = square(), f4 = square();""", """    seed = hash(id * 25567u + 123u);
    vec2 freq = square(), f2 = square(), f3 = square(), f4 = square();
#ifdef LATIN_SAMPLING
    vec2 offsetMaterial = square();
#endif
    uint pixelSeed = seed;
""" + loop + """
        float si = float(sampleIndex);""")
        result[trace] = replace(result[trace], "seqMat = fract(square()", "seqMat = fract(offsetMaterial")
        result[trace] = replace(result[trace], "seed = hash(seed + uint", "seed = hash(pixelSeed + uint")
    else:
        raise ValueError(f"Unknown shader trial {trial!r}")
    if result == source:
        raise ValueError(f"No change in {trial}")
    for key in result:
        if result[key] != source[key]:
            result[key] = marker + trial + "\n" + result[key]
    return result


def generate(directory, trials):
    original = {p.name: p.read_text(encoding="utf-8") for p in sorted(SHADERS.glob("*.glsl"))}
    for trial in trials:
        modules = original if trial == "base" else candidate(original, trial)
        root = directory / trial
        (root / "shaders").mkdir(parents=True)
        for name, text in modules.items():
            (root / "shaders" / name).write_bytes(text.encode("utf-8"))
        (root / "tests").mkdir()
        (root / "tests/rays.glsl").write_bytes((ROOT / "tests/rays.glsl").read_bytes())
