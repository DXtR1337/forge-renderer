#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Open the lab in an offline browser, audit the medians and exercise the controls."""
import argparse
import os
from pathlib import Path
import tempfile

from playwright.sync_api import sync_playwright

import lab
from tune import require


def inspect(browser, url, output, width, stock):
    page = browser.new_page(viewport=dict(width=width, height=920), locale="pl-PL")
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
    page.route("https://**/*", lambda route: route.abort())
    page.route("http://**/*", lambda route: route.abort())
    try:
        page.goto(url, wait_until="load")
        tag = ("lab" if stock else "own")+f"-{width}"
        require(page.locator("#case option").count() == (13 if stock else 1), "number of trials")
        require(page.locator("#tabs").is_visible() == stock, "tabs match dataset")
        require(page.locator("#raw").is_visible() == stock, "links match dataset")
        require(page.evaluate("document.documentElement.lang === 'pl'"), "locale")
        require(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "page too wide")
        page.screenshot(path=output / f"{tag}.png", full_page=True)
        page.locator("#tableTitle").click()
        require(page.locator("#rows").is_visible(), "table opens")
        page.locator("#metric").select_option("process_ms")
        require(page.locator("#rows tr").count() == 4, "four paired launches")
        page.locator("#metric").select_option("frame_ms")
        require(page.locator("#rows tr").count() == 12, "twelve paired frames")
        page.locator("#tableTitle").click()
        page.locator("#theme").click()
        page.locator("#lang").click()
        require(page.evaluate("document.documentElement.lang === 'en' && document.documentElement.dataset.theme === 'paper'"),
                "English, light theme")
        if stock:
            page.locator("#case").select_option("orbit")
            page.locator("[data-key='refit-full']").click()
            require(page.locator("#count").text_content() == "No ranking", "reject mismatched images")
            require(page.locator("#check").inner_text() == "Pixels differ", "pixel warning")
            page.screenshot(path=output / f"{tag}-diff.png", full_page=True)
            page.locator("#case").select_option("high")
            page.locator("[data-key='old-mask']").click()
            require(page.locator("#check").inner_text() == "Failed ray test", "ray failure")
        audit = page.evaluate("""() => {
            const results=[];
            const set=(id,v)=>{by(id).value=v;by(id).dispatchEvent(new Event('change'))};
            const widthOK=()=>document.documentElement.scrollWidth<=innerWidth;
            for(const trial of db.order) {
                set('case',trial);
                const p=db.reports[trial];
                if(!widthOK() || by('list').children.length!==p.labels.length)throw Error('layout '+trial);
                for(const k of Object.keys(labels)) {
                    set('metric',k);
                    const rows=by('rows').children;
                    if(rows.length!==p.rounds*(k==='process_ms'?1:p.frames-1))throw Error('table');
                    if(by('plot').querySelectorAll('circle').length!==rows.length)throw Error('plot');
                    if(!widthOK())throw Error('overflow '+trial+'/'+k);
                    const sorted=Array.from(rows,r=>Number(r.cells[k==='process_ms'?2:3].textContent)).sort((a,b)=>a-b);
                    const half=sorted.length/2,expected=(sorted[half]+sorted[half-1])/2;
                    const shown=Number(by('valueA').textContent);
                    if(!Number.isFinite(shown) || Math.abs(shown-expected)>.0501)throw Error('median '+trial+' '+k+' '+shown+' vs '+expected);
                    results.push(shown);
                }
            }
            return results.length;
        }""")
        if stock:
            page.locator("#light").click()
            require(page.locator("#ratio").inner_text() == "8.81×", "bake ratio")
            require(page.evaluate("document.documentElement.scrollWidth<=innerWidth"), "light page width")
            page.screenshot(path=output / f"{tag}-atlas.png", full_page=True)
            page.locator("#sweep").click()
        require(not errors, errors[:2])
        print(tag, audit, "trial/metric combinations, language, layout and tables checked", flush=True)
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--isolated-root", action="store_true", help="Only for a disposable VM running as root")
    args = parser.parse_args()
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root only applies inside an isolated root environment")
    args.output.mkdir()
    path = args.output.resolve() / "Forge-Lab.html"
    lab.write(lab.collect(), path)
    with tempfile.TemporaryDirectory(prefix="tmp-lab-") as temp, sync_playwright() as pw:
        own = Path(temp)/"report.html"
        fixture = lab.ARCHIVE / "sweeps/paired.json"
        (Path(temp)/fixture.name).write_bytes(fixture.read_bytes())
        lab.write(lab.collect(Path(temp)), own)
        browser = pw.chromium.launch(executable_path=args.chrome, chromium_sandbox=not args.isolated_root,
                                     headless=True, args=["--disable-gpu", "--disable-background-networking"])
        try:
            for w in (1360, 390, 320, 944):
                inspect(browser, path.as_uri(), args.output, w, True)
            inspect(browser, own.as_uri(), args.output, 390, False)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
