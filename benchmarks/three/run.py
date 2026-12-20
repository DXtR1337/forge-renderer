# SPDX-License-Identifier: MIT
"""Measure Chrome launch through RGB32F file writes on the six-frame Meridian fixture."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import threading
import time
from urllib.parse import urlsplit

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parent
WIDTH, HEIGHT = 512, 288
NBYTES = WIDTH * HEIGHT * 12
PFM = f"PF\n{WIDTH} {HEIGHT}\n-1.0\n".encode("ascii")
HOME = b'<!doctype html><meta charset="utf-8"><link rel="icon" href="data:,"><script type=module src="/render.js"></script>'
FLAGS = ["--enable-gpu", "--disable-background-networking", "--disable-sync", "--disk-cache-size=4194304"]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(chromium, args, engine):
    mode = {"webgl-pt": "path", "webgl-hybrid": "hybrid"}.get(engine, "raster")
    spp = 1 if engine in ("webgl-1", "webgl-hybrid") else args.spp
    dest = args.output / f"{args.tag}-{engine}"
    dest.mkdir(parents=True, exist_ok=False)
    if shutil.disk_usage(dest).free < NBYTES * args.frames + 300_000_000:
        raise RuntimeError("Not enough disk for frames and the isolated Chrome profile")
    js = {"/" + p.name: p for p in args.build.glob("*.js")}
    if "/render.js" not in js:
        raise RuntimeError("Run npm run build first")
    finish = []
    errors = []

    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        disable_nagle_algorithm = True

        def log_message(self, *args):
            pass

        def respond(self, content_type, body):
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            name = urlsplit(self.path).path
            if self.headers.get("Host") != host:
                self.send_error(403)
            elif name == "/":
                self.respond("text/html", HOME)
            elif name == "/cache" and mode == "hybrid":
                self.respond("application/octet-stream", args.cache.read_bytes())
            elif name == "/scene":
                self.respond("application/octet-stream", args.scene.read_bytes())
            elif name in js:
                self.respond("text/javascript", js[name].read_bytes())
            else:
                self.send_error(404)

        def do_POST(self):
            i = len(finish)
            if (self.headers.get("Host") != host or self.headers.get("Origin") != origin or
                    self.path != f"/frame/{i}" or i >= args.frames or
                    self.headers.get("Content-Length") != str(NBYTES)):
                self.send_error(403)
                return
            body = self.rfile.read(NBYTES)
            if len(body) != NBYTES:
                self.send_error(400)
                return
            with (dest / f"rgb-{95+i:06d}.pfm").open("xb") as f:
                f.write(PFM)
                f.write(body)
            finish.append(round((time.perf_counter() - start) * 1000, 4))
            self.send_response(204)
            self.end_headers()

    flags = FLAGS + (["--use-angle=" + args.angle] if args.angle else [])
    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        host = f"127.0.0.1:{server.server_port}"
        origin = "http://" + host
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        print("START", dest.name, flush=True)
        try:
            start = time.perf_counter()
            context = chromium.launch_persistent_context(
                user_data_dir=args.output / "tmp-profile", executable_path=args.chrome,
                args=flags, headless=True, chromium_sandbox=not args.isolated_root)
            try:
                version = context.browser.version
                page = context.pages[0] if context.pages else context.new_page()
                page.on("pageerror", lambda e: errors.append(str(e)))
                page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
                page.goto(f"{origin}/?mode={mode}&spp={spp}&frames={args.frames}")
                page.wait_for_function("() => window.result || window.failure", timeout=900000)
                result = page.evaluate("window.result || window.failure")
                if isinstance(result, str):
                    raise RuntimeError(result)
            finally:
                context.close()
                if errors:
                    print("\n".join(errors)[:3000], flush=True)
            total = round((time.perf_counter() - start) * 1000, 4)
        finally:
            server.shutdown()
            thread.join()
    if errors or len(finish) != args.frames or result["spp"] != spp or result["count"] != args.frames:
        raise RuntimeError("WebGL errors or unexpected frame or sample count")
    if args.require_gpu.lower() not in result["gpu"].lower():
        raise RuntimeError(f"Unexpected renderer {result['gpu']}")
    deltas = [round(b-a, 4) for a, b in zip(finish, finish[1:])]
    outputs = {p.name: sha(p) for p in sorted(dest.glob("rgb-*.pfm"))}
    if len(set(outputs.values())) != args.frames:
        raise RuntimeError("Duplicate or missing frames")
    metrics = dict(tag=args.tag, engine=engine, width=WIDTH, height=HEIGHT, spp=spp,
                   scene_sha256=sha(args.scene), input_frames=args.frames, first_ms=finish[0],
                   total_ms=total, finish_ms=finish, next_ms=deltas, chrome=version,
                   options=flags, webgl=result, outputs=outputs)
    if mode == "hybrid":
        metrics["cache_sha256"] = sha(args.cache)
    (dest / "times.json").write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
    print("END", dest.name, result["gpu"], "first", finish[0],
          "median", round(statistics.median(deltas), 3) if deltas else None,
          "total", total, "draw+read", [round(x, 2) for x in result["frameMs"]], flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("engines", nargs="+", choices=["webgl-1", "webgl-aa", "webgl-pt", "webgl-hybrid"])
    parser.add_argument("--chrome", type=Path, required=True, help="Local Chrome executable")
    parser.add_argument("--require-gpu", default="", help="Required substring of the WebGL renderer")
    parser.add_argument("--isolated-root", action="store_true",
                        help="Allow a trusted local benchmark in a disposable Linux VM running as root")
    parser.add_argument("--angle", choices=["d3d11", "gl", "metal", "vulkan"])
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--cache", type=Path, help="Baked light.bin for webgl-hybrid")
    parser.add_argument("--output", type=Path, default=ROOT / "runs")
    parser.add_argument("--build", type=Path, default=ROOT / "build")
    parser.add_argument("--frames", type=int, default=6, choices=range(1, 7))
    parser.add_argument("--spp", type=int, default=12)
    args = parser.parse_args()
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", args.tag) or not 1 <= args.spp <= 4096:
        parser.error("Use a simple tag and 1 to 4096 samples")
    if args.isolated_root and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        parser.error("--isolated-root applies only inside an isolated root environment")
    if "webgl-hybrid" in args.engines:
        if not args.cache or not args.cache.is_file():
            parser.error("Pass --cache with the baked light.bin")
        info = json.loads(args.cache.with_name("bake.json").read_text(encoding="utf-8"))
        if sha(args.scene) != info["scene_sha256"] or sha(args.cache) != info["cache_sha256"]:
            parser.error("Lighting cache and scene disagree")
    args.chrome = args.chrome.resolve(strict=True)
    args.output = args.output.resolve()
    with sync_playwright() as pw:
        for engine in args.engines:
            measure(pw.chromium, args, engine)


if __name__ == "__main__":
    main()
