#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Portable, editable PNG. A master recovers the original Forge negative byte for byte."""
import argparse
import base64
import hashlib
import shutil
import json
import math
from pathlib import Path
import struct
import tempfile
import zlib

import stage

from negative import (HEADER, LOG_RANGE, PHASE, PREVIEW_CAP, TRAILER, Negative, check, digest,
                      parse_header, print_curve, validate_recipe, write_png)

PNG = b"\x89PNG\r\n\x1a\n"
CONTROL = struct.Struct("<4sI32s32s")
DETAIL = struct.Struct("<4I")
TABLE_BYTES = 256*4
MAX_CHUNK = 32 << 20
STRIP = 64
MARKS = (b"fgHD", b"fgPV", b"fgPQ", b"fgSC", b"fgED", b"fgRX")


def put(out, label, data):
    check(len(data) <= MAX_CHUNK, "Oversized light chunk")
    out.write(struct.pack(">I", len(data)) + label)
    out.write(data)
    out.write(struct.pack(">I", zlib.crc32(data, zlib.crc32(label))))


def get(src, n):
    b = src.read(n)
    check(len(b) == n, "Truncated PNG")
    return b


def expand(buf, expected, exact=True):
    codec = zlib.decompressobj()
    raw = codec.decompress(buf, expected+1)
    check(codec.eof and len(raw) <= expected and not codec.unused_data and not codec.unconsumed_tail,
          "Truncated, oversized or trailing compressed data")
    check(not exact or len(raw) == expected, "Unexpected plane size")
    return raw


def chunks(src):
    """Check CRC and bound sizes before passing any private data to a decoder."""
    check(get(src, 8) == PNG, "Expected PNG signature")
    for number in range(12288):
        n, kind = struct.unpack(">I4s", get(src, 8))
        check(n <= MAX_CHUNK and (number or kind == b"IHDR"), "Invalid chunk size or order")
        payload = get(src, n)
        crc, = struct.unpack(">I", get(src, 4))
        check(zlib.crc32(payload, zlib.crc32(kind)) == crc, "PNG checksum mismatch")
        if kind == b"IEND":
            check(n == 0 and not src.read(1), "Invalid PNG end")
            return
        yield kind, payload
    raise ValueError("Too many chunks")


def descriptors(plate):
    with plate.path.open("rb") as src:
        head = src.read(HEADER.size)
        for p in sorted(plate.phases, key=lambda a: a["index"]):
            src.seek(p["offset"] - PHASE.size)
            head += src.read(PHASE.size)
    return head


def predict(group):
    # Unsigned wraparound is part of the format. Keep adjacent moments for a pixel together.
    t = group.copy(order="C")
    t[:, :, :, 0] -= t[:, :, :, 1]
    t[:, :, :, 2] -= t[:, :, :, 1]
    t[:, 1:] -= t[:, :-1].copy()
    return t


def prepare(group):
    return zlib.compress(predict(group).tobytes(), 5)


def unpack(blob, w, h, n):
    import numpy as np
    raw = expand(blob, h*w*n*3)
    array = np.frombuffer(raw, dtype="u1").reshape(h, w, n, 3)
    t = array.cumsum(axis=1, dtype="u1")
    t[..., 0] += t[..., 1]
    t[..., 2] += t[..., 1]
    return t


def compact_indices(n):
    check(n in (5, 7, 9), "Compact prints need 5, 7 or 9 shutter phases")
    keep = [0, n//2, n-1]
    return keep, [i for i in range(n) if i not in keep]


def compact(group):
    """FGP2. Preserve three review instants. Quantize only pairs between them."""
    import numpy as np
    keys, sides = compact_indices(group.shape[2])
    anchors = predict(group[:, :, keys]).tobytes()
    # Full spatial resolution. Work on one pair at a time, in log codes.
    shape = (3, len(sides)//2, *group.shape[:2])
    means = np.empty(shape, dtype="u1")
    details = np.empty(shape, dtype="u1")

    def nearest(x, step):
        return np.sign(x)*((np.abs(x)+step//2)//step)

    for j,(left,right) in enumerate(zip(sides[::2],sides[1::2])):
        a = group[:, :, left].astype(np.int16)
        b = group[:, :, right].astype(np.int16)
        # 0..170. The pair sum has at most one unit of roundoff per channel.
        mid = ((a+b+1)//3).astype("u1")
        mid[..., 0] -= mid[..., 1]
        mid[..., 2] -= mid[..., 1]
        mid[:, 1:] -= mid[:, :-1].copy()
        means[:, j] = mid.transpose(2,0,1)
        # YCoCg on the temporal difference, with a six-code step.
        r,g,b = (b-a).transpose(2,0,1)
        for k,d in enumerate((nearest(r-b,12), nearest(r+2*g+b,24), nearest(2*g-r-b,24))):
            details[k, j] = ((d << 1) ^ (d >> 15)).astype("u1")
    return zlib.compress(anchors + means.tobytes() + details.tobytes(), 4)


def unpack_compact(blob, w, h, n):
    import numpy as np
    keys, sides = compact_indices(n)
    data = np.frombuffer(expand(blob, h*w*n*3), "u1")
    out = np.empty((h,w,n,3), "u1")
    head = 9*h*w
    anchors = data[:head].reshape(h,w,3,3).cumsum(axis=1, dtype="u1")
    anchors[..., 0] += anchors[..., 1]
    anchors[..., 2] += anchors[..., 1]
    out[:, :, keys] = anchors
    means, details = data[head:].reshape(2,3,len(sides)//2,h,w)
    check(int(details.max()) <= 86, "Invalid compact difference")
    for j,(left,right) in enumerate(zip(sides[::2],sides[1::2])):
        mid = means[:,j].transpose(1,2,0).cumsum(axis=1, dtype="u1")
        mid[..., 0] += mid[..., 1]
        mid[..., 2] += mid[..., 1]
        check(int(mid.max()) <= 170, "Invalid compact sum")
        total = mid.astype(np.int16)*3
        z = details[:,j].astype(np.int16)
        co,y,cg = ((z >> 1) ^ -(z & 1))*6
        delta = np.stack((y-cg+co, y+cg, y-cg-co), axis=-1)
        first = (total-delta+1)//2
        out[:, :, left] = first.clip(0,255)
        out[:, :, right] = (total-first).clip(0,255)
    return out


def pack_error(exact, estimate):
    """Fold a signed difference of float bit patterns, then separate byte significance."""
    import numpy as np
    delta = exact.view("<u4") - estimate.view("<u4")
    folded = (delta << 1) ^ ((delta.view("<i4") >> 31).view("<u4"))
    return zlib.compress(folded.astype("<u4", copy=False).view("u1").reshape(-1, 4).T.tobytes(), 4)


def apply_error(blob, estimate):
    import numpy as np
    raw = expand(blob, estimate.size*4)
    words = np.frombuffer(raw, dtype="u1").reshape(4, -1).T.copy().view("<u4").reshape(estimate.shape)
    difference = (words >> 1) ^ (np.zeros_like(words) - (words & 1))
    value = (estimate.view("<u4")+difference).astype("<u4", copy=False).view("<f4")
    check(np.isfinite(value).all(), "Non-finite master data")
    return value


def detail_stream(w, h, poses, table, proxy, transfer):
    """Predict lamps first. The beauty predictor can then use their *restored* bits."""
    import numpy as np
    chronological = sorted(range(len(poses)), key=lambda i: (i+1)//2 * (-1 if i % 2 else 1))
    previous = np.zeros((h, w, 3), dtype="<f4")
    for i, count in enumerate(poses):
        lookup = (table * np.float32(count)).astype("<f4")
        for y in range(0, h, STRIP):
            end = min(y+STRIP, h)
            total = previous[y:end]
            band = proxy[y:end, :, chronological.index(i)]
            for layer in (1, 2, 3):
                prediction = lookup[band[:, :, layer-1]]
                total += transfer(i, layer, y, prediction)
            total += lookup[band[:, :, 3]]
            total[:] = transfer(i, 0, y, total)


def offset(w, h, i, layer, y):
    return HEADER.size + i*(PHASE.size+48*w*h)+PHASE.size+12*w*(layer*h+y)


def make(plate, output, master, grade=None, scene=None, small=False):
    import numpy as np
    if small:
        check(not master, "Choose either Compact or Master")
        compact_indices(len(plate.phases))
    check(output.suffix.lower() == ".png", "Use a .png filename")
    check(not output.exists(), "Use a new PNG path")
    w, h = plate.width, plate.height
    grade_bytes = None
    if grade is not None:
        grade_bytes = json.dumps(grade, allow_nan=False, separators=(",", ":")).encode()
        check(len(grade_bytes) <= 1048576+2*w*h, "Grade too large")
    stage_data = None
    if scene:
        check(0 < scene.stat().st_size <= stage.MAX_RAW, "Scene must fit in 64 MiB")
        times = [p["time"] for p in sorted(plate.phases, key=lambda a: a["index"])]
        with scene.open("rb") as src:
            stage_data = stage.encode(src.read(stage.MAX_RAW + 1), times)
    proxy = plate.preview()
    neutral = plate.develop(grade)
    flags = int(master) | (2 if scene else 0)
    encoded = []
    if small:
        # Integrity covers exactly the log codes the editing client will see.
        for group in range(4):
            encoded.append(compact(proxy[:, :, :, group]))
            proxy[:, :, :, group] = unpack_compact(encoded[-1], w, h, len(plate.phases))
    head = CONTROL.pack(b"FGP2" if small else b"FGP1", flags, bytes.fromhex(plate.identity),
                        hashlib.sha256(proxy).digest())
    head += descriptors(plate)
    table = np.expm1(np.arange(256, dtype=np.float64) * (LOG_RANGE/255)).astype("<f4")/np.float32(1024)
    if master:
        head += table.astype("<f4").tobytes()
    with tempfile.TemporaryDirectory(prefix="tmp-print-", dir=output.parent) as temp:
        path = Path(temp)/"cover.png"
        write_png(path, print_curve(neutral, plate.metadata))
        staged = Path(temp)/"bundle.png"
        with path.open("rb") as src, staged.open("xb") as out:
            out.write(PNG)
            for name, b in chunks(src):
                put(out, name, b)
            put(out, b"fgHD", head)
            for group in range(4):
                blob = encoded[group] if small else prepare(proxy[:, :, :, group])
                put(out, b"fgPQ" if small else b"fgPV", bytes([group])+blob)
            if stage_data is not None:
                put(out, b"fgSC", stage_data)
            if grade_bytes is not None:
                put(out, b"fgED", zlib.compress(grade_bytes))
            if master:
                with plate.path.open("rb") as original:
                    def record(i, layer, y, prediction):
                        original.seek(offset(w, h, i, layer, y))
                        exact = np.fromfile(original, dtype="<f4", count=prediction.size).reshape(prediction.shape)
                        data = DETAIL.pack(i, layer, y, len(exact)) + pack_error(exact, prediction)
                        put(out, b"fgRX", data)
                        return exact

                    poses = [p["samples"] for p in sorted(plate.phases, key=lambda p: p["index"])]
                    detail_stream(w, h, poses, table, proxy, record)
            put(out, b"IEND", b"")
        check(plate.identity == digest(plate.path), "Negative changed during packing")
        copy_new(staged, output)
    print(output.name, output.stat().st_size, digest(output))


def copy_new(source, output):
    with source.open("rb") as src, output.open("xb") as dst:
        shutil.copyfileobj(src, dst, 1 << 20)


def cover(stream):
    kind, header = next(stream, (None, b""))
    check(kind == b"IHDR" and len(header) == 13, "Missing PNG header")
    w, h, depth, color, comp, filt, interlace = struct.unpack(">IIBBBBB", header)
    check(0 < w <= 16384 and 0 < h <= 16384 and w*h*12 <= PREVIEW_CAP, "Invalid PNG dimensions")
    check(depth == 8 and color in (2, 6) and comp == filt == interlace == 0, "Unsupported PNG cover")
    pieces = bytearray()
    started = closed = False
    for kind, blob in stream:
        if kind == b"fgHD":
            stride = (4 if color == 6 else 3)*w + 1
            pixels = expand(pieces, stride*h)
            check(max(pixels[::stride]) <= 4, "Invalid PNG filter")
            return w, h, blob
        if kind == b"IDAT":
            check(not closed, "Nonconsecutive PNG data")
            started = True
            check(len(pieces)+len(blob) <= MAX_CHUNK, "Oversized cover")
            pieces.extend(blob)
        else:
            check(kind not in MARKS and kind[0] & 32 and kind.isalpha() and not kind[2] & 32,
                  "Unexpected PNG chunk order")
            closed = started
    raise ValueError("This PNG contains no editable Forge data")


def restore(stream, path, w, h, head, phases, table, proxy):
    import numpy as np
    with path.open("xb") as output:
        output.write(head)
        for i, pose in enumerate(phases):
            output.seek(offset(w, h, i, 0, 0) - PHASE.size)
            output.write(pose)

        def transfer(i, layer, y, prediction):
            kind, data = next(stream, (None, b""))
            check(kind == b"fgRX" and len(data) > DETAIL.size, "Missing detail strip")
            check(DETAIL.unpack_from(data) == (i, layer, y, len(prediction)), "Out of order detail")
            exact = apply_error(data[DETAIL.size:], prediction)
            output.seek(offset(w, h, i, layer, y))
            output.write(exact.tobytes())
            return exact

        counts = [PHASE.unpack(pose)[0] for pose in phases]
        # Never fuse additions. Each sequential sum is rounded to binary32.
        with np.errstate(over="ignore", invalid="ignore"):
            detail_stream(w, h, counts, table, proxy, transfer)
        output.seek(offset(w, h, len(phases), 0, 0) - PHASE.size)
        output.write(TRAILER)


def recover(path, negative=None, recipe=None, scene=None):
    """Read each detail strip once. Check all payloads before creating any result."""
    import itertools
    import numpy as np
    check(path.stat().st_size <= 512 << 20, "Oversized light print")
    if negative:
        check(negative.suffix.lower() == ".fneg" and not negative.exists(), "Use a new .fneg filename")
    if recipe:
        check(recipe.suffix.lower() == ".json" and not recipe.exists(), "Use a new .json filename")
    if scene:
        check(scene.suffix.lower() == ".forge" and not scene.exists(), "Use a new .forge filename")
    with path.open("rb") as src:
        stream = chunks(src)
        w, h, head = cover(stream)
        check(len(head) >= CONTROL.size+HEADER.size, "Missing Forge header")
        magic, flags, identity, proxy_sha = CONTROL.unpack_from(head)
        small = magic == b"FGP2"
        check((small and flags in (0,2)) or (magic == b"FGP1" and flags <= 3), "Unsupported light print")
        master = bool(flags & 1)
        check(not scene or flags & 2, "This PNG contains no scene")
        check(not negative or master, "Live prints only carry the editing proxy. Use a Master for full precision.")
        pos = CONTROL.size
        raw_header = head[pos:pos+HEADER.size]
        pw, ph, spp, n, *_ = parse_header(raw_header)
        check((w, h) == (pw, ph) and w*h*n*12 <= PREVIEW_CAP, "Inconsistent proxy dimensions")
        pos += HEADER.size
        check(len(head) == pos+PHASE.size*n+int(master)*TABLE_BYTES, "Invalid descriptor length")
        poses = []
        samples = 0
        for i in range(n):
            pose = head[pos:pos+PHASE.size]
            count, time = PHASE.unpack(pose)
            check(count > 0 and math.isfinite(time), "Bad exposure phase")
            poses.append(pose)
            samples += count
            pos += PHASE.size
        check(samples == spp, "Sample count mismatch")
        proxy = np.empty((h, w, n, 4, 3), "u1")
        for group in range(4):
            kind, block = next(stream, (None, b""))
            check(kind == (b"fgPQ" if small else b"fgPV") and block and block[0] == group,
                  "Missing or misordered proxy group")
            decoder = unpack_compact if small else unpack
            proxy[:, :, :, group] = decoder(block[1:], w, h, n)
        check(hashlib.sha256(proxy).digest() == proxy_sha, "Preview hash mismatch")
        grade = None
        first = next(stream, None)
        stage_raw = None
        if flags & 2:
            check(first and first[0] == b"fgSC", "Missing scene")
            stage_raw = stage.decode(first[1], [PHASE.unpack(p)[1] for p in poses])
            first = next(stream, None)
        if first and first[0] == b"fgED":
            grade = expand(first[1], 1048576+2*w*h, exact=False)
            edits = json.loads(grade.decode("utf-8"))
            check(isinstance(edits, dict), "Invalid grade record")
            validate_recipe(edits, identity.hex(), w, h, n)
        elif first:
            stream = itertools.chain([first], stream)
        check(grade is not None or not recipe, "No grade is stored in this exposure")
        if master:
            table = np.frombuffer(head, dtype="<f4", count=256, offset=pos)
            check(np.isfinite(table).all() and (table >= 0).all() and (table <= 27.01).all(), "Invalid predictor")
            with tempfile.TemporaryDirectory(prefix="tmp-restore-", dir=negative.parent if negative else None) as temp:
                staged = Path(temp)/"restored.fneg"
                restore(stream, staged, w, h, raw_header, poses, table, proxy)
                check(next(stream, None) is None, "Trailing Forge data")
                check(Negative(staged).identity == identity.hex(), "Master verification failed")
                if negative:
                    copy_new(staged, negative)
        else:
            check(next(stream, None) is None, "Unexpected data in a Live print")
        if recipe:
            with recipe.open("xb") as out:
                out.write(grade)
        if scene:
            with scene.open("xb") as out:
                out.write(stage_raw)
    return dict(width=w, height=h, samples=spp, phases=n, source=identity.hex(),
                preview=proxy_sha.hex(), grade=grade is not None, master_verified=master, compact=small,
                scene=hashlib.sha256(stage_raw).hexdigest() if stage_raw else None)


def compact_print(source, target):
    """Shrink the existing proxy in place in the stream. Never re-log an exposure."""
    import numpy as np
    check(target.suffix.lower() == ".png" and not target.exists(), "Use a new PNG path")
    checksum = digest(source)
    info = recover(source)
    check(not info["compact"], "Already compact")
    n, w, h = info["phases"], info["width"], info["height"]
    compact_indices(n)
    with tempfile.TemporaryDirectory(prefix="tmp-compact-", dir=target.parent) as temp:
        dest = Path(temp)/"small.png"
        with source.open("rb") as src, dest.open("xb") as out:
            out.write(PNG)
            stream = chunks(src)
            for tag, body in stream:
                if tag == b"fgHD":
                    break
                put(out,tag,body)
            else:
                raise ValueError("Missing header")
            magic, flags, original, old_hash = CONTROL.unpack_from(body)
            check(magic == b"FGP1" and old_hash.hex() == info["preview"], "Unexpected source")
            proxy = np.empty((h,w,n,4,3), "u1")
            packets = []
            for group in range(4):
                tag, packet = next(stream, (None,b""))
                check(tag == b"fgPV" and packet and packet[0] == group, "Expected Live group")
                data = compact(unpack(packet[1:],w,h,n))
                packets.append(bytes([group])+data)
                proxy[:, :, :, group] = unpack_compact(data,w,h,n)
            size = HEADER.size + PHASE.size*n
            head = CONTROL.pack(b"FGP2", flags & 2, original, hashlib.sha256(proxy).digest())
            put(out, b"fgHD", head+body[CONTROL.size:CONTROL.size+size])
            for packet in packets:
                put(out, b"fgPQ", packet)
            for tag, payload in stream:
                if tag in (b"fgSC",b"fgED"):
                    put(out,tag,payload)
            put(out, b"IEND", b"")
        check(checksum == digest(source), "Source changed during conversion")
        copy_new(dest, target)
    print(target.name, target.stat().st_size, digest(target))


def viewer(path, image=None):
    """Emit the same offline reader with or without a built-in Live print."""
    check(path.suffix.lower() == ".html" and not path.exists(), "Use a new .html filename")
    base = Path(__file__).parent
    template = (base/"darkroom.html").read_text(encoding="utf-8")
    code = "\n".join((base/name).read_text(encoding="utf-8") for name in ("lightprint.js", "darkroom.js"))
    check(template.count("__FORGE_PLATE__") == template.count("__FORGE_SCRIPT__") == 1,
          "Incomplete viewer template")
    payload = None
    if image:
        check(image.stat().st_size <= 100 << 20, "Load large images directly into the reader")
        payload = base64.b64encode(image.read_bytes()).decode("ascii")
    html = template.replace("__FORGE_PLATE__", json.dumps(payload)).replace("__FORGE_SCRIPT__", code)
    with path.open("x", encoding="utf-8", newline="\n") as out:
        out.write(html)
    print(digest(path), path.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="action", required=True)
    pack = modes.add_parser("pack", help="develop an ordinary PNG with editable exposure data")
    pack.add_argument("negative", type=Path)
    pack.add_argument("png", type=Path)
    pack.add_argument("--scene", type=Path, help="include the full source .forge scene for this exposure")
    quality = pack.add_mutually_exclusive_group()
    quality.add_argument("--compact", action="store_true", help="keep first, middle and last preview taps. Approximate the others")
    quality.add_argument("--master", action="store_true", help="preserve every original float bit")
    pack.add_argument("--recipe", type=Path, help="include an existing grade and apply it to the cover")
    shrink = modes.add_parser("compact", help="make a smaller copy of a Live or Master PNG without full precision")
    shrink.add_argument("source", type=Path)
    shrink.add_argument("target", type=Path)
    read = modes.add_parser("recover", help="check the print and optionally recover its contents")
    read.add_argument("png", type=Path)
    read.add_argument("--scene", type=Path, help="restore the .forge scene if present")
    read.add_argument("--negative", type=Path, help="restore the .fneg from a Master")
    read.add_argument("--recipe", type=Path, help="write the saved settings and mask")
    html = modes.add_parser("reader", help="build a standalone offline browser editor")
    html.add_argument("html", type=Path)
    html.add_argument("--embed", type=Path, help="optionally include a small editable PNG")
    args = parser.parse_args()
    if args.action == "reader":
        if args.embed:
            recover(args.embed)
        viewer(args.html, args.embed)
    elif args.action == "compact":
        compact_print(args.source, args.target)
    elif args.action == "pack":
        plate = Negative(args.negative)
        grade = None
        if args.recipe:
            check(args.recipe.stat().st_size <= 1048576+2*plate.width*plate.height, "Unexpected recipe size")
            grade = json.loads(args.recipe.read_text(encoding="utf-8"))
            check(isinstance(grade, dict), "Expected a grade object")
        make(plate, args.png, args.master, grade, args.scene, args.compact)
    else:
        print(json.dumps(recover(args.png, args.negative, args.recipe, args.scene), indent=2))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, RecursionError, TypeError, ImportError, OSError, zlib.error, OverflowError) as error:
        raise SystemExit(f"Light print: {error}") from None
