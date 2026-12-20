#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Open a trusted Forge-Meridian.html offline and exercise the measurement controls."""
import argparse
import os
from pathlib import Path
from playwright.sync_api import sync_playwright


def require(result, context):
    if not result:
        raise RuntimeError(context)


def check(browser, source, width, height):
    page = browser.new_page(viewport=dict(width=width, height=height), locale="pl-PL")
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("console", lambda msg: errors.append(msg.text) if msg.type == "error" else None)
    page.route("https://**/*", lambda route: route.abort())
    page.route("http://**/*", lambda route: route.abort())
    try:
        page.goto(source, wait_until="load")
        page.get_by_role("button", name="EN", exact=True).click()
        require(page.evaluate("document.documentElement.lang === 'en'"), "language")
        require(not page.locator("#rotation").is_visible(), "rotation outside high sample case")
        page.locator("#spp button").last.click()
        require(page.locator("#rotation").is_visible(), "rotation selector")
        paired = page.evaluate("row('forge')")
        require(paired["intervals"] == 10 and abs(paired["next_ms"]-2970.183) < .02, "two runs")
        page.locator("#unpaired").check()
        extra = page.evaluate("row('forge')")
        require(extra["intervals"] == 15 and abs(extra["next_ms"]-2811.534) < .02, "all available runs")
        require(page.evaluate("row('cycles').intervals") == 10, "missing job")
        page.locator("#unpaired").uncheck()
        require(page.evaluate("row('forge').next_ms") == paired["next_ms"], "restored selection")
        page.locator("#metric button").last.click()
        page.locator("#zoom").click()
        page.locator("#right").select_option("webgl-pt")
        page.locator("#switch").click()
        page.locator("#wipe").press("Home")
        require(page.evaluate("q('viewer').style.getPropertyValue('--at') === '0%'"), "wipe")
        require(page.locator("#left").input_value() == "webgl-pt", "swap")
        require(page.locator(".row").count() == 6 and page.locator("#tbody tr").count() == 6, "rows")
        require(page.locator("#metric button").last.get_attribute("aria-pressed") == "true", "clock")
        require(page.evaluate("document.images.length === 2 && Array.from(document.images).every(i => "
                              "i.complete && i.naturalWidth === 512)"), "loaded images")
        if width == 1320:
            page.evaluate("""async () => {
                for (const [k,v] of Object.entries(db.images)) {
                    const image = new Image();
                    image.src = v;
                    await image.decode();
                    if (image.width !== 512 || image.height !== 288) throw Error(k);
                }
            }""")
            for key in ("webgl-1", "eevee", "webgl-aa", "webgl-pt", "cycles", "forge"):
                page.locator("#right").select_option(key)
                for i in range(5):
                    page.locator("#spp button").nth(i).click()
                    require("undefined" not in page.locator("#lead").inner_text(), "missing text")
                    require("NaN" not in page.locator("#bars").inner_text(), "number")
        require(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "page width")
        require(not errors, errors[:2])
        print(width, "px, language, rotations, image comparison and table OK")
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--isolated-root", action="store_true", help="For a disposable Linux VM running as root")
    args = parser.parse_args()
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root applies only inside an isolated root environment")
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=args.chrome, chromium_sandbox=not args.isolated_root,
                                     headless=True, args=["--disable-gpu", "--disable-background-networking"])
        try:
            for w, h in ((1320, 880), (390, 820), (320, 820), (920, 820)):
                check(browser, args.html.resolve(strict=True).as_uri(), w, h)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
