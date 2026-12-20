# SPDX-License-Identifier: MIT
"""Lossless single-exposure Forge scene codec. Word arithmetic is modulo 2**32."""
import hashlib
import io
import struct
import zlib

from inspect_scene import inspect_scene
from negative import check

HEADER = struct.Struct("<4sIII32s")
SPAN = struct.Struct("<4I")
MAX_RAW = 64 << 20
MAX_BODY = 32 << 20
MAX_SPANS = 3 * (1 + 9)  # header, vertices and faces for the set and each pose


def mesh_spans(data, times):
    """Describe byte ranges in a fully validated, contiguous one-frame scene."""
    inspect_scene(io.BytesIO(data), len(times), 1)
    cursor = 4
    for i in range(6):
        layers, = struct.unpack_from("<I", data, cursor)
        cursor += 4 + layers * 4 * (128 << i)**2
    materials, = struct.unpack_from("<I", data, cursor)
    cursor += 4 + 64 * materials
    last = 0
    history = {}
    for pose in range(-1, len(times)):
        if pose >= 0:
            t, = struct.unpack_from("<f", data, cursor + 128)
            check(t == times[pose], f"Scene and negative differ at phase {pose}")
            cursor += 2304
        vertices, faces = struct.unpack_from("<2I", data, cursor)
        cursor += 8
        yield last, cursor, 0, 0
        # Central, then alternating earlier and later poses. Follow each side separately.
        prior = max(0, pose - 2)
        for stride, rows in ((8, vertices), (4, faces)):
            if not rows:
                continue
            end = cursor + 4 * stride * rows
            start = history.get((prior, stride, rows), cursor)
            yield cursor, end, stride, (cursor - start) // 4
            if pose >= 0:
                history[pose, stride, rows] = cursor
            cursor = end
        last = cursor
    check(last == len(data), "Inconsistent scene length")


def encode_span(data, start, end, stride, back):
    import numpy as np
    words = (end - start) // 4

    def literal():
        return SPAN.pack(words, 0, 0, 0) + data[start:end]

    if not stride:
        return literal()
    rows = np.frombuffer(data, "<u4", words, start).reshape(-1, stride)
    if back:
        prev = np.frombuffer(data, "<u4", words, start - back * 4).reshape(rows.shape)
        if np.array_equal(rows, prev):
            return SPAN.pack(words, stride, back, 0)
        rows = rows - prev
    delta = rows.copy()
    delta[1:] = rows[1:] - rows[:-1]
    folded = (delta << 1) ^ (-(delta >> 31))
    # Component-major lanes, then 4 significance planes, then 32-byte tokens.
    pixels = np.ascontiguousarray(folded.T, dtype="<u4").view("u1").reshape(-1, 4)
    planes = pixels.T.copy().reshape(-1)
    if planes.size % 32:
        planes = np.pad(planes, (0, 32 - planes.size % 32))
    dictionary, order = np.unique(planes.view("V32"), return_inverse=True)
    if dictionary.size > 65536 or dictionary.nbytes + 2 * order.size >= words * 4:
        return literal()
    return (SPAN.pack(words, stride, back, dictionary.size)
            + dictionary.tobytes() + order.astype("<u2").tobytes())


def encode(raw, times):
    check(0 < len(raw) <= MAX_RAW and not len(raw) % 4, "Scene must fit in 64 MiB")
    spans = list(mesh_spans(raw, times))
    out = bytearray(HEADER.pack(b"FGS1", len(raw), zlib.crc32(raw), len(spans), hashlib.sha256(raw).digest()))
    for span in spans:
        out.extend(encode_span(raw, *span))
        check(len(out) <= MAX_BODY, "Compressed scene exceeds 32 MiB")
    return bytes(out)


def decode(blob, times):
    import numpy as np
    check(HEADER.size <= len(blob) <= MAX_BODY, "Invalid stage size")
    magic, size, crc, count, sha = HEADER.unpack_from(blob)
    check(magic == b"FGS1" and 0 < size <= MAX_RAW and size % 4 == 0, "Invalid stage header")
    check(1 <= count <= MAX_SPANS, "Invalid span count")
    result = np.empty(size // 4, dtype="<u4")
    offset, cursor = HEADER.size, 0

    def take(n):
        nonlocal offset
        offset += n
        check(offset <= len(blob), "Truncated stage")
        return memoryview(blob)[offset-n:offset]

    for _ in range(count):
        words, stride, back, entries = SPAN.unpack(take(SPAN.size))
        check(0 < words <= len(result)-cursor, "Invalid span length")
        check(not back or words <= back <= cursor, "Invalid stage reference")
        dst = result[cursor:cursor + words]
        if stride == 0:
            check(not entries and not back, "Invalid literal span")
            dst[:] = np.frombuffer(take(words*4), "<u4")
        else:
            check(stride in (4, 8) and not words % stride and entries <= 65536, "Invalid lane span")
            if entries:
                table = np.frombuffer(take(entries*32), "V32")
                indices = np.frombuffer(take(((words+7)//8)*2), "<u2")
                check(indices.max() < entries, "Unknown stage token")
                plane = table[indices].view("u1")
                check(not plane[words*4:].any(), "Nonzero padding")
                packed = plane[:words*4].reshape(4, -1).T.copy()
                folded = packed.view("<u4").reshape(stride, -1).T
                delta = (folded >> 1) ^ (-(folded & 1))
                np.cumsum(delta, dtype=np.uint32, axis=0, out=dst.reshape(-1, stride))
            else:
                check(back, "Missing stage reference")
                dst.fill(0)
            if back:
                dst += result[cursor-back:cursor-back+words]
        cursor += words
    check(cursor == len(result) and offset == len(blob), "Inconsistent span lengths")
    check(zlib.crc32(result) == crc and hashlib.sha256(result).digest() == sha, "Stage integrity failure")
    raw = result.tobytes()
    list(mesh_spans(raw, times))
    return raw
