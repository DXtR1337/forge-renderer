#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Open a trusted, locally packed Meridian viewer and exercise both aspect ratios."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess as sp
import sys
import time

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]


def test_page(browser, args, w, h):
    page = browser.new_page(viewport=dict(width=w, height=h), locale="pl-PL" if w < h else "en-US",
                            reduced_motion="reduce", accept_downloads=True)
    errors = []

    def problem(msg):
        if len(errors) < 3:
            errors.append(str(msg)[:1800])

    page.on("pageerror", problem)
    page.on("console", lambda msg: problem(msg.text) if msg.type == "error" else None)
    page.route("https://**/*", lambda route: route.abort())
    page.route("http://**/*", lambda route: route.abort())
    started = time.perf_counter()
    try:
        page.goto(args.input.resolve().as_uri())
        page.wait_for_function("""() => {
          const s = document.getElementById('status');
          return s.hidden || s.textContent !== 'Loading the workshop…';
        }""", timeout=90000)
        if errors or page.locator("#status").is_visible():
            raise RuntimeError(page.locator("#status").inner_text())
        gpu = page.evaluate("""() => {
          const gl = document.querySelector("canvas").getContext("webgl2");
          const ext = gl.getExtension("WEBGL_debug_renderer_info");
          return ext ? gl.getParameter(ext.UNMASKED_RENDERER_WEBGL) : "unknown";
        }""")
        print(w, h, "Page ready s", round(time.perf_counter()-started, 3), gpu, flush=True)
        if args.require_gpu and args.require_gpu.lower() not in gpu.lower():
            raise ValueError(f"Unexpected WebGL device {gpu}")
        if page.locator("canvas").count() != 1 or not page.evaluate("document.documentElement.scrollWidth <= innerWidth"):
            raise ValueError("Check canvas or overflow")
        hashes = set()

        def shot(name):
            page.evaluate("() => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(() => done(true))))")
            data = page.screenshot(path=str(args.output / f"{w}-{name}.png"))
            hashes.add(hashlib.sha256(data).digest())

        shot("on")
        for key, name in (("g", "no-bounce"), ("r", "off"), ("g", "no-mirror")):
            page.keyboard.press(key)
            shot(name)
        page.keyboard.press("r")
        page.locator("#seek").evaluate("""e => {
          e.value=250;
          e.dispatchEvent(new Event('input',{bubbles:true}));
        }""")
        shot("motion")
        page.mouse.move(w * .4, h * .5)
        page.mouse.down()
        page.mouse.move(w * .64, h * .44, steps=9)
        page.mouse.up()
        page.wait_for_timeout(900)
        shot("orbit")
        if len(hashes) != 6:
            raise ValueError("Two states produced the same screenshot")
        with page.expect_download(timeout=20000) as ev:
            page.locator("#save").click()
        dest = args.output / f"{w}-orbit.forge"
        ev.value.save_as(dest)
        print("Export", ev.value.suggested_filename, dest.stat().st_size, flush=True)
        sp.run([sys.executable, "-B", ROOT / "tools/inspect_scene.py", dest, "--shutter", "1",
                "--frames", "1", "--json"], check=True, stdout=sp.DEVNULL)
        page.locator("#home").click()
        page.wait_for_timeout(400)
        page.locator("#motion").click()
        page.wait_for_function("() => document.getElementById('seek').value !== '250'")
        page.wait_for_timeout(1700)
        page.locator("#motion").click()
        page.locator("#about").click()
        page.locator("dialog").wait_for(state="visible")
        page.locator("#close").click()
        page.locator("dialog").wait_for(state="hidden")
        if errors:
            raise RuntimeError("Browser errors")
    finally:
        if errors:
            print("Browser diagnostics", *errors, sep="\n", file=sys.stderr)
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--require-gpu")
    parser.add_argument("--angle", choices=["d3d11", "gl", "metal", "vulkan"])
    parser.add_argument("--isolated-root", action="store_true",
                        help="Allow a trusted local page in a disposable Linux VM running as root")
    args = parser.parse_args()
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root applies only inside an isolated root environment")
    args.output.mkdir(parents=True, exist_ok=False)
    flags = ["--enable-gpu", "--disable-background-networking", "--disable-sync"]
    if args.angle:
        flags.append("--use-angle=" + args.angle)
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=args.chrome, chromium_sandbox=not args.isolated_root,
                                     headless=True, args=flags)
        try:
            for w, h in [(960, 540), (390, 820)]:
                test_page(browser, args, w, h)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
