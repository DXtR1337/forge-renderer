#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Open, paint, export and reopen a Live/Master pair. Test full precision with two readers."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile

from playwright.sync_api import sync_playwright
from check_darkroom import ready, require, until
from lightprint import Negative, digest, recover


def download(page, control, path):
    with page.expect_download(timeout=120_000) as event:
        page.locator("#"+control).click()
    event.value.save_as(path)
    require(path.is_file() and path.stat().st_size, f"missing {control}")
    until(page, "!working")


def pixels(page):
    return page.evaluate("async () => {const a=ctx.getImageData(0,0,W,H).data;"
                         "const b=await crypto.subtle.digest('SHA-256',a);"
                         "return Array.from(new Uint8Array(b),v=>v.toString(16).padStart(2,'0')).join('')}")


def open_image(page, file):
    page.locator("#picture").set_input_files(file)
    until(page, "!working")
    require(page.locator("#notice").is_hidden(), page.locator("#notice").text_content())
    ready(page)


def test(browser, url, image, plate, out, master, width=1360):
    label = ("master" if master else "live")+f"-{width}"
    mobile = width < 600
    page = browser.new_page(viewport=dict(width=width, height=820), locale="pl-PL" if mobile else "en-US",
                            has_touch=mobile)
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
    page.route("https://**/*", lambda route: route.abort())
    page.route("http://**/*", lambda route: route.abort())
    try:
        page.goto(url, wait_until="load")
        page.screenshot(path=out / f"open-{label}.png", full_page=True)
        require(page.locator("#welcome").is_visible(), "empty reader")
        require(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "start page width")
        open_image(page, image)
        require(page.evaluate("db.master") == master and page.evaluate("db.source") == plate.identity, "metadata")
        require(page.locator("#pfm").is_visible() == master, "precision mode")
        neutral = pixels(page)
        if master:
            download(page, "restore", out / "browser.fneg")
            require(digest(out / "browser.fneg") == plate.identity, "recovered negative")
            download(page, "pfm", out / "neutral.pfm")
        page.locator("#looks button").nth(2).click()
        ready(page)
        page.locator("[data-mode=paint]").click()
        page.locator(".thumb").nth(2).click()
        page.locator("#val1").press("ArrowLeft")
        ready(page)
        canvas = page.locator("#image")
        canvas.scroll_into_view_if_needed()
        box = canvas.bounding_box()
        x, y = box["x"]+.5*box["width"], box["y"]+.43*box["height"]
        if mobile:
            page.touchscreen.tap(x, y)
        else:
            page.mouse.move(x, y)
            page.mouse.down()
            page.mouse.move(x+.08*box["width"], y+.17*box["height"], steps=7)
            page.mouse.up()
        page.mouse.move(1, 1)
        require(page.evaluate("maskSize === 1"), "painted edit")
        final = pixels(page)
        require(neutral != final, "visible grade")
        page.screenshot(path=out / f"edited-{label}.png", full_page=True)
        download(page, "png", out / f"flat-{label}.png")
        edited = out / f"edited-{label}.png"
        download(page, "bundle", edited)
        with tempfile.TemporaryDirectory(prefix="tmp-roundtrip-", dir=out) as directory:
            tmp = Path(directory)
            exported = tmp/"edit.json"
            data = recover(edited, tmp/"copy.fneg" if master else None, exported)
            require(data["master_verified"] == master and data["source"] == plate.identity, "saved plate")
            recipe = json.loads(exported.read_bytes())
            require(recipe == page.evaluate("currentRecipe()"), "exact portable settings")
            if master:
                require(digest(tmp/"copy.fneg") == plate.identity, "exact portable negative")
                download(page, "pfm", out / "edited.pfm")
                for name, grade in (("neutral", None), ("edited", recipe)):
                    result = plate.develop(grade)
                    expected = f"PF\n{plate.width} {plate.height}\n-1.0\n".encode()+result[::-1].tobytes()
                    actual = (out / f"{name}.pfm").read_bytes()
                    require(expected == actual, f"{name} PFM differs from the Python implementation")
                    print(name, "PFM identical", hashlib.sha256(actual).hexdigest(), flush=True)
        page.reload(wait_until="load")
        open_image(page, edited)
        require(pixels(page) == final and page.evaluate("currentRecipe()") == recipe, "edit after reload")
        require(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "edit layout")
        # A normal image and an invalid file must leave the current exposure and edits intact.
        for bad in [out / f"flat-{label}.png", dict(name="cut.png", mimeType="image/png", buffer=b"\x89PNG")]:
            page.locator("#picture").set_input_files(bad)
            until(page, "!working && !q('notice').hidden")
            require(pixels(page) == final, "failed import keeps open picture")
        open_image(page, image)
        require(pixels(page) == neutral and page.evaluate("!maskSize && !historyStack.length"), "clear history")
        require(page.locator(".thumb").count() == len(plate.phases), "no duplicate handlers")
        require(not errors, errors[:2])
        print(label, "reopened, exact pixel and mask replay", final, "bytes", edited.stat().st_size, flush=True)
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reader", type=Path)
    parser.add_argument("negative", type=Path)
    parser.add_argument("live", type=Path)
    parser.add_argument("master", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--isolated-root", action="store_true", help="Only for a disposable VM running as root")
    args = parser.parse_args()
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root only applies inside an isolated root environment")
    args.output.mkdir()
    source = args.reader.resolve(strict=True).as_uri()
    plate = Negative(args.negative)
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=args.chrome, chromium_sandbox=not args.isolated_root,
                                     headless=True, args=["--disable-gpu", "--disable-background-networking"])
        try:
            print("Chromium", browser.version, flush=True)
            test(browser, source, args.live, plate, args.output, False, 320)
            test(browser, source, args.master, plate, args.output, True)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
