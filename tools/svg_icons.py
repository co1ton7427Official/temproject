"""Render the game-icons.net sidebar artwork into data.bin, in the TEM PROJECT gold style.

cairosvg cannot be used here (the bundled Python has no native cairo DLL), and the
icons are simple enough to rasterise directly: each one is a single filled <path>
on a 512x512 canvas. This module parses that path, fills it with the even-odd rule
into a 4x supersampled mask, then bakes a vertical gold gradient plus a dark
outline over it.

Container format is the project's own (see CBinaryPacker.cpp):
    int32 size, int32 name_len, name[size], payload[size]
    encode(x) = reverse(x XOR "LwAex3wck1"), decode(x) = reverse(x) XOR key

Usage:
    python tools/svg_icons.py --svg-dir tools/_gi_svg --out resource/data.bin
"""
from __future__ import annotations

import argparse
import io
import math
import os
import re
import shutil
import struct
import sys

from PIL import Image, ImageDraw, ImageFilter
import numpy as np

KEY = b"LwAex3wck1"
SIZE = 128          # final icon size, matches the original archive
SUPERSAMPLE = 4     # rasterise at 512 then downscale -> antialiasing
GRAD_TOP = (247, 214, 110)     # #F7D66E pale gold
GRAD_BOT = (176, 132, 32)      # #B08420 deep gold
OUTLINE = (28, 20, 10)         # near-black brown

SVG_MAP = {
    "player.png": "player.svg",
    "vehicle.png": "vehicle.svg",
    "weapon.png": "weapon.svg",
    "target.png": "target.svg",
    "visual.png": "visual.svg",
    "hack.png": "hack.svg",
    "bot.png": "bot.svg",
    "settings.png": "settings.svg",
}


# --------------------------------------------------------------------------- #
# container
# --------------------------------------------------------------------------- #
def _xor(buf: bytes) -> bytes:
    k = len(KEY)
    return bytes(b ^ KEY[i % k] for i, b in enumerate(buf))


def encode(buf: bytes) -> bytes:
    return _xor(buf)[::-1]


def decode(buf: bytes) -> bytes:
    return _xor(buf[::-1])


def build(entries: list[tuple[str, bytes]]) -> bytes:
    parts: list[bytes] = []
    for name, payload in entries:
        n = encode(name.encode("ascii"))
        p = encode(payload)
        parts.append(struct.pack("<ii", len(p), len(n)))
        parts.append(n)
        parts.append(p)
    return b"".join(parts)


def parse_container(raw: bytes) -> list[str]:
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


# --------------------------------------------------------------------------- #
# svg path parsing
# --------------------------------------------------------------------------- #
_CMD_RE = re.compile(r"[MmLlHhVvCcSsQqTtAaZz]|-?\d*\.?\d+(?:[eE][-+]?\d+)?")


def _bezier2(p0, p1, p2, n=12):
    out = []
    for i in range(1, n + 1):
        t = i / n
        u = 1 - t
        x = u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0]
        y = u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1]
        out.append((x, y))
    return out


def _bezier3(p0, p1, p2, p3, n=16):
    out = []
    for i in range(1, n + 1):
        t = i / n
        u = 1 - t
        a = u * u * u
        b = 3 * u * u * t
        c = 3 * u * t * t
        d = t * t * t
        x = a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0]
        y = a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]
        out.append((x, y))
    return out


def _arc_to(p0, rx, ry, rot_deg, large_arc, sweep, p1, n=24):
    """Approximate an SVG elliptical arc with a polyline (endpoint form)."""
    if rx == 0 or ry == 0:
        return [p1]

    phi = math.radians(rot_deg)
    cos_phi, sin_phi = math.cos(phi), math.sin(phi)

    x1 = (p0[0] - p1[0]) / 2.0
    y1 = (p0[1] - p1[1]) / 2.0
    x1p = cos_phi * x1 + sin_phi * y1
    y1p = -sin_phi * x1 + cos_phi * y1

    rx, ry = abs(rx), abs(ry)
    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if lam > 1:
        s = math.sqrt(lam)
        rx *= s
        ry *= s

    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    coef = math.sqrt(max(0.0, num / den)) if den else 0.0
    if large_arc == sweep:
        coef = -coef

    cxp = coef * rx * y1p / ry
    cyp = -coef * ry * x1p / rx
    cx = cos_phi * cxp - sin_phi * cyp + (p0[0] + p1[0]) / 2.0
    cy = sin_phi * cxp + cos_phi * cyp + (p0[1] + p1[1]) / 2.0

    def ang(ux, uy, vx, vy):
        d = (ux * vx + uy * vy) / (math.hypot(ux, uy) * math.hypot(vx, vy))
        d = max(-1.0, min(1.0, d))
        a = math.acos(d)
        if ux * vy - uy * vx < 0:
            a = -a
        return a

    theta1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dtheta = ang((x1p - cxp) / rx, (y1p - cyp) / ry,
                 (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not sweep and dtheta > 0:
        dtheta -= 2 * math.pi
    elif sweep and dtheta < 0:
        dtheta += 2 * math.pi

    out = []
    for i in range(1, n + 1):
        t = theta1 + dtheta * (i / n)
        x = cx + rx * math.cos(t) * cos_phi - ry * math.sin(t) * sin_phi
        y = cy + rx * math.cos(t) * sin_phi + ry * math.sin(t) * cos_phi
        out.append((x, y))
    return out


def parse_path(d: str) -> list[list[tuple[float, float]]]:
    """Return a list of closed subpaths as polylines."""
    toks = _CMD_RE.findall(d)
    i = 0
    subpaths: list[list[tuple[float, float]]] = []
    cur: list[tuple[float, float]] = []
    cx = cy = 0.0
    start = (0.0, 0.0)
    prev_ctrl = None
    cmd = None

    def num():
        nonlocal i
        v = float(toks[i]); i += 1
        return v

    while i < len(toks):
        t = toks[i]
        if re.match(r"[A-Za-z]", t):
            cmd = t
            i += 1
            if cmd in "Zz":
                if cur:
                    subpaths.append(cur)
                cur = []
                cx, cy = start
                prev_ctrl = None
                continue
        elif cmd is None:
            break

        rel = cmd.islower()
        c = cmd.upper()

        if c == "M":
            x, y = num(), num()
            if rel:
                x, y = cx + x, cy + y
            if cur:
                subpaths.append(cur)
            cur = [(x, y)]
            cx, cy = x, y
            start = (x, y)
            cmd = "l" if rel else "L"
            prev_ctrl = None
        elif c == "L":
            x, y = num(), num()
            if rel:
                x, y = cx + x, cy + y
            cur.append((x, y)); cx, cy = x, y
            prev_ctrl = None
        elif c == "H":
            x = num()
            if rel:
                x = cx + x
            cur.append((x, cy)); cx = x
            prev_ctrl = None
        elif c == "V":
            y = num()
            if rel:
                y = cy + y
            cur.append((cx, y)); cy = y
            prev_ctrl = None
        elif c == "C":
            x1, y1, x2, y2, x, y = (num() for _ in range(6))
            if rel:
                x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy
            cur.extend(_bezier3((cx, cy), (x1, y1), (x2, y2), (x, y)))
            prev_ctrl = (x2, y2); cx, cy = x, y
        elif c == "S":
            x2, y2, x, y = (num() for _ in range(4))
            if rel:
                x2 += cx; y2 += cy; x += cx; y += cy
            x1, y1 = (2 * cx - prev_ctrl[0], 2 * cy - prev_ctrl[1]) if prev_ctrl else (cx, cy)
            cur.extend(_bezier3((cx, cy), (x1, y1), (x2, y2), (x, y)))
            prev_ctrl = (x2, y2); cx, cy = x, y
        elif c == "Q":
            x1, y1, x, y = (num() for _ in range(4))
            if rel:
                x1 += cx; y1 += cy; x += cx; y += cy
            cur.extend(_bezier2((cx, cy), (x1, y1), (x, y)))
            prev_ctrl = (x1, y1); cx, cy = x, y
        elif c == "T":
            x, y = num(), num()
            if rel:
                x += cx; y += cy
            x1, y1 = (2 * cx - prev_ctrl[0], 2 * cy - prev_ctrl[1]) if prev_ctrl else (cx, cy)
            cur.extend(_bezier2((cx, cy), (x1, y1), (x, y)))
            prev_ctrl = (x1, y1); cx, cy = x, y
        elif c == "A":
            rx, ry, rot, la, sw, x, y = (num() for _ in range(7))
            if rel:
                x += cx; y += cy
            cur.extend(_arc_to((cx, cy), rx, ry, rot, int(la), int(sw), (x, y)))
            cx, cy = x, y
            prev_ctrl = None
        else:
            # Unknown command: skip its numbers to stay in sync.
            i += 1

    if cur:
        subpaths.append(cur)
    return subpaths


def extract_icon_paths(svg: str) -> list[list[tuple[float, float]]]:
    """Collect subpaths of every white-filled <path> (skip the black backplate)."""
    out: list[list[tuple[float, float]]] = []
    for m in re.finditer(r"<path\b([^>]*)/?>", svg):
        attrs = m.group(1)
        dm = re.search(r'd="([^"]+)"', attrs)
        if not dm:
            continue
        # The backplate is the path without a fill attribute drawing the full box.
        d = dm.group(1).strip()
        if d.replace(" ", "").lower().startswith("m0 0h512v512h0z".replace(" ", "")):
            continue
        if re.search(r'fill="(?!none)(?!transparent)', attrs) or "fill=" not in attrs:
            out.extend(parse_path(d))
    return out


# --------------------------------------------------------------------------- #
# rasterise
# --------------------------------------------------------------------------- #
def render(svg_path: str) -> Image.Image:
    svg = open(svg_path, "r", encoding="utf-8").read()
    subpaths = extract_icon_paths(svg)
    if not subpaths:
        raise RuntimeError(f"no drawable path in {svg_path}")

    big = SIZE * SUPERSAMPLE           # 512, matches the 512x512 viewBox
    scale = big / 512.0

    # Even-odd accumulation: fill each subpath separately and count coverage, so
    # holes inside the glyph end up even and stay transparent.
    acc = np.zeros((big, big), dtype=np.int16)
    for poly in subpaths:
        pts = [(x * scale, y * scale) for x, y in poly]
        if len(pts) < 3:
            continue
        layer = Image.new("L", (big, big), 0)
        ImageDraw.Draw(layer).polygon(pts, fill=1)
        acc += np.asarray(layer, dtype=np.int16)

    arr = acc % 2
    mask = Image.fromarray((arr * 255).astype("uint8"), mode="L")

    # Downscale for antialiasing.
    mask = mask.resize((SIZE, SIZE), Image.LANCZOS)

    # Gold vertical gradient as the fill colour.
    grad = Image.new("RGBA", (SIZE, SIZE))
    gd = ImageDraw.Draw(grad)
    for y in range(SIZE):
        t = y / max(1, SIZE - 1)
        r = int(GRAD_TOP[0] + (GRAD_BOT[0] - GRAD_TOP[0]) * t)
        g = int(GRAD_TOP[1] + (GRAD_BOT[1] - GRAD_TOP[1]) * t)
        b = int(GRAD_TOP[2] + (GRAD_BOT[2] - GRAD_TOP[2]) * t)
        gd.line([(0, y), (SIZE, y)], fill=(r, g, b, 255))

    # Dark outline: dilate the mask slightly and keep the ring.
    outline_mask = mask.filter(ImageFilter.MaxFilter(5))
    ring = Image.fromarray(
        (np.clip(np.asarray(outline_mask, dtype=np.int16) - np.asarray(mask, dtype=np.int16), 0, 255)).astype("uint8"),
        mode="L",
    )

    out = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    outline_layer = Image.new("RGBA", (SIZE, SIZE), OUTLINE + (255,))
    out.paste(outline_layer, (0, 0), ring)
    out.paste(grad, (0, 0), mask)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--svg-dir", default=r"F:\samp project\tools\_gi_svg")
    ap.add_argument("--out", default=r"F:\samp project\resource\data.bin")
    ap.add_argument("--backup", default=r"F:\samp project\resource\data_original.bin")
    args = ap.parse_args()

    entries: list[tuple[str, bytes]] = []
    for name in sorted(SVG_MAP):
        src = os.path.join(args.svg_dir, SVG_MAP[name])
        if not os.path.exists(src):
            print(f"[FAIL] missing {src}")
            return 1
        img = render(src)
        buf = io.BytesIO()
        img.save(buf, format="PNG", optimize=True)
        payload = buf.getvalue()
        entries.append((name, payload))
        print(f"  {name:14s} {img.size}  {len(payload):6d} bytes")

    blob = build(entries)
    if parse_container(blob) != [n for n, _ in entries]:
        print("[FAIL] round-trip check failed")
        return 1
    print(f"archive {len(blob)} bytes, round-trip OK")

    if not os.path.exists(args.backup):
        shutil.copy2(args.out, args.backup)
        print(f"backup -> {args.backup}")

    with open(args.out, "wb") as f:
        f.write(blob)
    print(f"written {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
