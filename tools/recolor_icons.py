"""Recolour the sidebar icons inside data.bin to the TEM PROJECT gold palette.

data.bin uses the project's own container format (see CBinaryPacker.cpp):

    int32 size          payload length
    int32 name_len      file name length
    char  name[name_len]  name, encoded
    char  payload[size]   PNG bytes, encoded

with encode(x) = reverse(x XOR "LwAex3wck1") and decode(x) = reverse(x) XOR key.

The icons shipped in the original archive are cyan/teal and clash with the gold
theme, so every pixel is remapped by luminance onto a dark-brown -> gold -> pale
gold ramp. Alpha is preserved, which keeps the artwork's existing outlines.

Run:  python tools/recolor_icons.py [--dry-run]
"""
from __future__ import annotations

import argparse
import io
import os
import shutil
import struct
import sys

from PIL import Image

KEY = b"LwAex3wck1"

# Originals worth keeping around; the script refuses to overwrite them.
DATA_BIN = r"F:\samp project\resource\data.bin"
BACKUP = r"F:\samp project\resource\data_original.bin"

# Luminance ramp endpoints (dark -> mid -> light).
DARK = (58, 42, 16)
MID = (224, 176, 48)
LIGHT = (247, 214, 110)


def _xor(buf: bytes) -> bytes:
    k = len(KEY)
    return bytes(b ^ KEY[i % k] for i, b in enumerate(buf))


def encode(buf: bytes) -> bytes:
    return _xor(buf)[::-1]


def decode(buf: bytes) -> bytes:
    return _xor(buf[::-1])


def parse(path: str) -> list[tuple[str, bytes]]:
    raw = open(path, "rb").read()
    out: list[tuple[str, bytes]] = []
    off = 0
    while off + 8 <= len(raw):
        size, name_len = struct.unpack_from("<ii", raw, off)
        off += 8
        if name_len <= 0 or name_len > 256 or size < 0:
            break
        if off + name_len + size > len(raw):
            break
        name = decode(raw[off:off + name_len]).decode("ascii", "replace")
        off += name_len
        payload = decode(raw[off:off + size])
        off += size
        out.append((name, payload))
    return out


def build(entries: list[tuple[str, bytes]]) -> bytes:
    parts: list[bytes] = []
    for name, payload in entries:
        n = encode(name.encode("ascii"))
        p = encode(payload)
        parts.append(struct.pack("<ii", len(p), len(n)))
        parts.append(n)
        parts.append(p)
    return b"".join(parts)


def ramp(lum: float) -> tuple[int, int, int]:
    """Map 0..1 luminance onto the gold gradient."""
    if lum < 0.5:
        t = lum / 0.5
        a, b = DARK, MID
    else:
        t = (lum - 0.5) / 0.5
        a, b = MID, LIGHT
    return (
        int(a[0] + (b[0] - a[0]) * t),
        int(a[1] + (b[1] - a[1]) * t),
        int(a[2] + (b[2] - a[2]) * t),
    )


def recolor(png: bytes) -> bytes:
    im = Image.open(io.BytesIO(png)).convert("RGBA")
    w, h = im.size
    src = im.load()
    out = Image.new("RGBA", (w, h))
    dst = out.load()

    for y in range(h):
        for x in range(w):
            r, g, b, a = src[x, y]
            if a == 0:
                dst[x, y] = (0, 0, 0, 0)
                continue
            lum = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0
            nr, ng, nb = ramp(lum)
            dst[x, y] = (nr, ng, nb, a)

    buf = io.BytesIO()
    out.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--input", default=DATA_BIN)
    args = ap.parse_args()

    entries = parse(args.input)
    if not entries:
        print("[FAIL] no entries parsed; format or key mismatch")
        return 1

    print(f"parsed {len(entries)} entries from {args.input}")
    total_before = total_after = 0
    new_entries: list[tuple[str, bytes]] = []

    for name, payload in entries:
        total_before += len(payload)
        recolored = recolor(payload)
        total_after += len(recolored)
        new_entries.append((name, recolored))
        print(f"  {name:16s} {len(payload):7d} -> {len(recolored):7d}")

    blob = build(new_entries)
    print(f"payload {total_before} -> {total_after}, archive {len(blob)} bytes")

    # Self-check: re-parse what we are about to write.
    if parse_bytes(blob) != [n for n, _ in new_entries]:
        print("[FAIL] round-trip check failed; not writing")
        return 1
    print("[ OK ] round-trip check passed")

    if args.dry_run:
        print("dry run: nothing written")
        return 0

    if not os.path.exists(BACKUP):
        shutil.copy2(args.input, BACKUP)
        print(f"backup -> {BACKUP}")

    with open(args.input, "wb") as f:
        f.write(blob)
    print(f"written {args.input}")
    return 0


def parse_bytes(raw: bytes) -> list[str]:
    names: list[str] = []
    off = 0
    while off + 8 <= len(raw):
        size, name_len = struct.unpack_from("<ii", raw, off)
        off += 8
        if name_len <= 0 or name_len > 256 or size < 0:
            break
        if off + name_len + size > len(raw):
            break
        names.append(decode(raw[off:off + name_len]).decode("ascii", "replace"))
        off += name_len + size
    return names


if __name__ == "__main__":
    sys.exit(main())
