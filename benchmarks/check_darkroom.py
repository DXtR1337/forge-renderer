#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the trusted Meridian negative in a network-isolated Chromium tab."""
import argparse
import json
import os
from pathlib import Path
import sys
import time
from playwright.sync_api import sync_playwright
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from negative import Negative


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def until(page, expression):
    # The viewer deliberately disallows dynamic code evaluation in its own world.
    start = time.monotonic()
    while not page.evaluate(expression):
        if time.monotonic() - start > 35:
            raise RuntimeError(f"Did not reach {expression} ({page.locator('#busy').inner_text()})")
        page.wait_for_timeout(40)


def ready(page):
    until(page, "document.documentElement.dataset.ready === 'true' && !recompose")


def check(browser, source, out, width, height, plate):
    mobile = width < 600
    page = browser.new_page(viewport=dict(width=width, height=height), locale="pl-PL", has_touch=mobile)
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
    page.route("https://**/*", lambda route: route.abort())
    page.route("http://**/*", lambda route: route.abort())
    try:
        start = time.perf_counter()
        page.goto(source, wait_until="load")
        ready(page)
        print(width, "px, opened", round(time.perf_counter()-start, 3), "s", flush=True)
        require(page.evaluate("document.documentElement.lang === 'pl'"), "default locale")
        require(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "page width")
        require(page.locator(".thumb").count() == len(plate.phases), "exposure samples")
        page.screenshot(path=out / f"day-{width}.png", full_page=True)
        page.evaluate("""() => {
            window.sample = () => {
                let v=ctx.getImageData(0,0,W,H).data,k=0;
                for(let i=0;i<v.length;i+=7) k=Math.imul(k,31)+v[i]|0;
                return k;
            };
        }""")
        original = page.evaluate("sample()")
        if not mobile:
            page.locator("#lang").click()
            require(page.evaluate("document.documentElement.lang === 'en'"), "English switch")
        checks = []
        for i in ([0, 1, 2, 3, 4, 5] if width == 1360 else [2]):
            page.locator("#looks button").nth(i).click()
            ready(page)
            checks.append(page.evaluate("sample()"))
        require(len(set(checks)) == len(checks), "distinct looks")
        page.locator("#looks button").nth(2).click()
        ready(page)
        look = page.evaluate("sample()")
        require(original != look, "visible temporal split")
        page.locator("[data-mode=paint]").click()
        page.locator(".thumb").nth(len(plate.phases)//2).click()
        ready(page)
        canvas = page.locator("#image")
        canvas.scroll_into_view_if_needed()
        box = canvas.bounding_box()
        x, y = box["x"]+.5*box["width"], box["y"]+.39*box["height"]
        if mobile:
            page.touchscreen.tap(x, y)
        else:
            page.mouse.move(x, y)
            page.mouse.down()
            page.mouse.move(x+.08*box["width"], y+.17*box["height"], steps=7)
            page.mouse.up()
        require(page.evaluate("maskSize === 1 && sample() !== " + str(look)), "brush modifies the image")
        edited = page.evaluate("sample()")
        page.mouse.move(1, 1)
        page.screenshot(path=out / f"flash-{width}.png", full_page=True)
        page.locator("#hold").focus()
        page.keyboard.down("Space")
        require(page.evaluate("sample()") == original, "momentary reference")
        page.keyboard.up("Space")
        require(page.evaluate("sample()") == edited, "restore after compare")
        with page.expect_download() as grab:
            page.locator("#save").click()
        recipe = out / f"edit-{width}.json"
        grab.value.save_as(recipe)
        data = json.loads(recipe.read_bytes())
        _, _, mask = plate.validate(data)
        require(mask is not None and mask.max() == 255 and mask.min() == 0, "recipe mask range")
        page.locator("#undo").click()
        require(page.evaluate("sample()") == look, "mask undo")
        page.locator("#reset").click()
        ready(page)
        require(page.evaluate("sample()") == original, "neutral after reset")
        page.locator("#file").set_input_files(recipe)
        until(page, "maskSize && !recompose")
        require(page.evaluate("sample()") == edited, "restore recipe")
        page.locator("#val0").press("End")
        ready(page)
        require(page.evaluate("sample()") != edited, "light slider")
        page.locator("#shape").select_option("prism")
        ready(page)
        page.locator("#clear").click()
        page.locator("#file").set_input_files(dict(name="bad.json", mimeType="application/json", buffer=b"{}"))
        until(page, "document.querySelector('#message').textContent.length > 10")
        require(page.evaluate("!maskSize && document.documentElement.scrollWidth<=innerWidth"), "responsive layout")
        if width == 1360:
            with page.expect_download() as picture:
                page.locator("#png").click()
            picture.value.save_as(out / "export.png")
            require((out / "export.png").read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "PNG export")
        require(not errors, errors[:2])
        print(width, "px, grade, brush, compare, save, undo and replay pass", flush=True)
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", type=Path)
    parser.add_argument("negative", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--isolated-root", action="store_true", help="For a disposable Linux VM running as root")
    args = parser.parse_args()
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root applies only inside an isolated root environment")
    plate = Negative(args.negative)
    args.output.mkdir()
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=args.chrome, chromium_sandbox=not args.isolated_root,
                                     headless=True, args=["--disable-gpu", "--disable-background-networking"])
        try:
            for w, h in ((1360, 920), (390, 844), (320, 775), (944, 780)):
                check(browser, args.html.resolve(strict=True).as_uri(), args.output, w, h, plate)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
