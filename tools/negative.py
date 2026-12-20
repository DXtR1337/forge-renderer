#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inspect a Forge negative, make a portable editor, or apply a saved grade without tracing rays."""
import argparse
import base64
import binascii
import hashlib
import json
import math
from pathlib import Path
import struct
import zlib

HEADER = struct.Struct("<8s8I4f2I")
PHASE = struct.Struct("<If")
TRAILER = b"FGENEND\n"
RECIPE = "forge-grade/1"
PREVIEW_CAP = 80 << 20
LOG_RANGE = math.log1p(27 * 1024)


def check(test, why):
    if not test:
        raise ValueError(why)


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as src:
        for chunk in iter(lambda: src.read(1 << 20), b""):
            value.update(chunk)
    return value.hexdigest()


def parse_header(buf):
    check(len(buf) == HEADER.size, "Truncated negative header")
    magic, w, h, spp, n, frame, fps, a, b, exposure, sat, gain, bloom, channels, layers = HEADER.unpack(buf)
    check(magic == b"FGENEG1\n" and (channels, layers) == (3, 4), "Expected a Forge v1 negative")
    check(1 <= w <= 16384 and 1 <= h <= 16384 and w*h <= 33554432, "Invalid dimensions")
    check(n in (1, 3, 5, 7, 9) and n <= spp <= 4096 and 1 <= fps <= 1000, "Invalid exposure grid")
    check(a & b == 0 and math.isfinite(exposure) and 0 <= exposure <= 1, "Invalid masks or duration")
    check(all(math.isfinite(x) and abs(x) <= 1e6 for x in (sat, gain, bloom)), "Invalid camera response")
    return w, h, spp, n, frame, fps, a, b, exposure, sat, gain, bloom


def validate_recipe(recipe, identity, width, height, n):
    import numpy as np
    shape = (n, 4, 3)
    if recipe is None:
        return np.ones(shape), None, None
    check(isinstance(recipe, dict) and recipe.get("format") == RECIPE, "Unknown grade format")
    check(recipe.get("source") == identity, "This grade belongs to a different negative")
    tables = []
    for field in ("gain", "paint"):
        data = np.asarray(recipe.get(field), dtype=np.float64)
        check(data.shape == shape and np.isfinite(data).all() and (data >= 0).all() and (data <= 1024).all(),
              "Expected one finite non-negative RGB gain per layer and phase")
        tables.append(data)
    mask = None
    if recipe.get("mask") is not None:
        check(isinstance(recipe["mask"], str), "Expected a base64 mask")
        try:
            raw = base64.b64decode(recipe["mask"], validate=True)
        except (ValueError, binascii.Error) as err:
            raise ValueError("Invalid mask encoding") from err
        check(len(raw) == width*height, "Mask dimensions differ")
        mask = np.frombuffer(raw, dtype=np.uint8).reshape(height, width, 1)
    return tables[0], tables[1], mask


class Negative:
    """Parse metadata without NumPy. Keep only a row block in RAM while developing."""
    def __init__(self, path):
        self.path = path
        with path.open("rb") as src:
            buf = src.read(HEADER.size)
            w, h, spp, n, frame, fps, a, b, exposure, sat, gain, bloom = parse_header(buf)
            self.width, self.height, self.spp = w, h, spp
            self.plane = w*h*12
            size = HEADER.size + (PHASE.size + 4*self.plane)*n + len(TRAILER)
            check(path.stat().st_size == size, f"Expected exactly {size} bytes")
            phases = []
            for i in range(n):
                paths, time = PHASE.unpack(src.read(PHASE.size))
                check(paths > 0 and math.isfinite(time), f"Invalid phase {i}")
                k = ((i+1)//2)*(-1 if i % 2 else 1)
                phases.append(dict(index=i, step=k, samples=paths, time=time, offset=src.tell()))
                src.seek(4*self.plane, 1)
            check(src.read(len(TRAILER)) == TRAILER, "Missing completion marker")
            check(sum(p["samples"] for p in phases) == spp, "Sample count mismatch")
        self.final = phases[-1]["offset"]
        self.phases = sorted(phases, key=lambda x: x["step"])
        self.metadata = dict(width=w, height=h, samples=spp, frame=frame, fps=fps, duration=exposure,
                             lamps=[f"{a:08x}", f"{b:08x}"], saturation=sat, gain=gain, bloom=bloom,
                             phases=[{k: p[k] for k in ("step", "samples", "time")} for p in self.phases])
        self.identity = digest(path)

    def validate(self, recipe):
        return validate_recipe(recipe, self.identity, self.width, self.height, len(self.phases))

    def chunks(self, src, start, stop):
        import numpy as np
        w = self.width

        def read(offset):
            src.seek(offset + 12*w*start)
            count = 3*w*(stop-start)
            a = np.fromfile(src, dtype="<f4", count=count)
            check(a.size == count and np.isfinite(a).all(), "Invalid RGB plane")
            return a.reshape(-1, w, 3)

        for p in self.phases:
            offset = p["offset"]
            total = read(offset).astype(np.float64)
            if p["index"]:
                total -= read(offset - PHASE.size - 4*self.plane)
            a, b, e = (read(offset + self.plane*k) for k in (1, 2, 3))
            rest = total - a - b - e
            yield p, (a, b, e, rest)

    def develop(self, recipe):
        """Use the unaltered final sum plus signed deltas to preserve the neutral path exactly."""
        import numpy as np
        gain, brush, mask = self.validate(recipe)
        result = np.empty((self.height, self.width, 3), dtype="<f4")
        with self.path.open("rb") as src:
            for start in range(0, self.height, 48):
                stop = min(start+48, self.height)
                rows = result[start:stop]
                src.seek(self.final + start*self.width*12)
                neutral = np.fromfile(src, dtype="<f4", count=rows.size).reshape(rows.shape)
                value = neutral.astype(np.float64)
                mix = mask[start:stop] / 255. if mask is not None else None
                for j, (_, layers) in enumerate(self.chunks(src, start, stop)):
                    for k, layer in enumerate(layers):
                        amount = gain[j, k]
                        if mix is not None:
                            amount = amount + mix*(brush[j, k] - amount)
                        value += layer * (amount - 1.)
                if recipe is None or (np.all(gain == 1) and (mix is None or np.all(brush == 1))):
                    rows[:] = neutral / np.float32(self.spp)
                else:
                    rows[:] = np.maximum(0., value / self.spp)
        check(np.isfinite(result).all(), "Non-finite developed negative")
        return result

    def preview(self):
        """A separate log-encoded proxy. Keep the 32-bit file for final output."""
        import numpy as np
        w, h = self.width, self.height
        n = len(self.phases)
        check(w*h*n*12 <= PREVIEW_CAP, "This interactive proxy exceeds 80 MiB. Use a smaller capture or PFM.")
        dst = np.empty((h, w, n, 4, 3), dtype=np.uint8)
        with self.path.open("rb") as src:
            for y in range(0, h, 32):
                end = min(y+32, h)
                for i, (p, layers) in enumerate(self.chunks(src, y, end)):
                    for k, layer in enumerate(layers):
                        radiance = np.clip(layer / p["samples"], 0., 27.)
                        dst[y:end, :, i, k, :] = np.rint(np.log1p(1024*radiance)*(255/LOG_RANGE))
        return dst

    def viewer(self, path):
        template = Path(__file__).with_name("darkroom.html").read_text(encoding="utf-8")
        code = Path(__file__).with_name("darkroom.js").read_text(encoding="utf-8")
        table = self.preview()
        pack = zlib.compress(memoryview(table).cast("B"), level=5)
        payload = dict(self.metadata, source=self.identity, size=table.nbytes, log=LOG_RANGE,
                       pixels=base64.b64encode(pack).decode("ascii"))
        check(template.count("__FORGE_PLATE__") == template.count("__FORGE_SCRIPT__") == 1,
              "Incomplete viewer template")
        html = template.replace("__FORGE_PLATE__", json.dumps(payload, allow_nan=False, separators=(",", ":")))
        html = html.replace("__FORGE_SCRIPT__", code)
        with path.open("x", encoding="utf-8", newline="\n") as out:
            out.write(html)
        print(digest(path), path.name)


def print_curve(x, meta):
    """The editor's compact display transform. The renderer's final grade has other lens effects."""
    import numpy as np
    y, u = np.indices(x.shape[:2], dtype=np.float32)
    dx, dy = (u+.5)/x.shape[1]-.5, (y+.5)/x.shape[0]-.5
    x = x * (meta["gain"]*.76*(1.02-.57*(dx*dx+dy*dy)))[..., None]

    def luma(v):
        return v[:, :, 0:1]*.2126 + v[:, :, 1:2]*.7152 + v[:, :, 2:3]*.0722

    def curve(v):
        v = np.maximum(0., v)
        return np.clip(v*(2.51*v+.03)/(v*(2.43*v+.59)+.14), 0., 1.)

    a = .935*curve(x)+.065*curve(luma(x))
    b = luma(a)
    film = np.maximum(0., b+(a-b)*meta["saturation"])**(1/2.24)
    return np.rint(255*np.clip(film*[.994, .99, .985]+[.005, .011, .018], 0., 1.)).astype("u1")


def write_png(path, rgb):
    h, w, _ = rgb.shape

    def chunk(tag, body):
        return struct.pack(">I", len(body))+tag+body+struct.pack(">I", zlib.crc32(tag+body))

    buf = b"".join(b"\0" + row.tobytes() for row in rgb)
    with path.open("xb") as file:
        file.write(b"\x89PNG\r\n\x1a\n")
        file.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        file.write(chunk(b"IDAT", zlib.compress(buf, 5)))
        file.write(chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("negative", type=Path)
    parser.add_argument("--html", type=Path, help="make an offline interactive editor")
    parser.add_argument("--recipe", type=Path, help="grade JSON saved from this negative's editor")
    parser.add_argument("--out", type=Path, help="scene-linear .pfm or display .png")
    args = parser.parse_args()
    plate = Negative(args.negative)
    if args.recipe and not args.out:
        parser.error("--recipe needs --out")
    if args.html and args.html.suffix.lower() != ".html":
        parser.error("Use .html for the editor")
    if args.out and args.out.suffix.lower() not in (".pfm", ".png"):
        parser.error("Use .pfm or .png for the image")
    for path in (args.html, args.out):
        if path is not None and path.exists():
            parser.error(f"Choose a new file. Already exists: {path}")
    if not args.html and not args.out:
        print(json.dumps(dict(plate.metadata, source=plate.identity), indent=2))
        return
    if args.out:
        recipe = None
        if args.recipe:
            check(args.recipe.stat().st_size <= 1024**2 + 2*plate.width*plate.height, "Unexpected recipe size")
            recipe = json.loads(args.recipe.read_text(encoding="utf-8"))
            check(isinstance(recipe, dict), "Expected a grade object")
        rgb = plate.develop(recipe)
        if args.out.suffix.lower() == ".pfm":
            with args.out.open("xb") as out:
                out.write(f"PF\n{plate.width} {plate.height}\n-1.0\n".encode("ascii"))
                for row in rgb[::-1]:
                    out.write(row.tobytes())
        else:
            write_png(args.out, print_curve(rgb, plate.metadata))
        print(digest(args.out), args.out.name)
    if args.html:
        plate.viewer(args.html)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, ImportError) as error:
        raise SystemExit(f"Negative: {error}") from None
