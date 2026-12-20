#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack a verified measurement and common-curve frames as an offline comparison."""
import argparse
import base64
import json
from pathlib import Path
from verify import check, aggregate

ROOT = Path(__file__).resolve().parent


def pack(report_path):
    report = json.loads(report_path.read_text(encoding="utf-8"))
    results = check(report, report_path.parent)
    paired = None
    if "interrupted" in report and "repeat_settings" in report:
        # Keep every saved interval in results. For a fair ratio remove just the incomplete rotation.
        prefix = report["interrupted"]["job"].split("-", 1)[0] + "-"
        paired = aggregate({k: v for k, v in report["runs"].items() if not k.startswith(prefix)}, True)
    images, errors = {}, {}
    for key, view in report["views"].items():
        raw = (report_path.parent / "views" / (key + ".png")).read_bytes()
        images[key] = "data:image/png;base64," + base64.b64encode(raw).decode("ascii")
        errors[key] = view.get("mean_over_six_frames", {}).get("rmse_rgb_curve")
    payload = json.dumps(dict(results=results, paired=paired, errors=errors, images=images),
                         allow_nan=False, separators=(",", ":")).replace("<", "\\u003c")
    html = (ROOT / "compare.html").read_text(encoding="utf-8")
    if html.count("__FORGE_RESULTS__") != 1:
        raise ValueError("Invalid comparison template")
    return html.replace("__FORGE_RESULTS__", payload)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--report", type=Path, default=ROOT / "results" / "meridian.json")
    args = parser.parse_args()
    if args.output.suffix.lower() != ".html":
        parser.error("Select an .html file")
    html = pack(args.report)
    with args.output.open("x", encoding="utf-8", newline="\n") as out:
        out.write(html)
    print(args.output)
