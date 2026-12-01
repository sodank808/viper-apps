#!/usr/bin/env python3
"""Draws duke3d/icon.png: the radiation sign Duke's level screens show, in
yellow and black on a red glow, in a dark frame (as Doom's icon has one).
32x32, each pixel averaged from 8x8 samples. Standard library only."""

import math
import pathlib
import struct
import zlib

SIZE = 32
SS = 8  # samples per pixel, each way
OUT = pathlib.Path(__file__).resolve().parent.parent / "icon.png"

FRAME = (28, 28, 30)
GLOW_TOP = (58, 10, 8)
GLOW_BOTTOM = (200, 72, 24)
YELLOW = (246, 196, 26)
YELLOW_LIT = (255, 226, 92)
BLACK = (20, 18, 16)


def mix(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def sample(x, y):
    """The colour at (x, y), in pixels from the top left"""
    # The frame: a pixel wide, then the glow inside it
    if x < 1 or y < 1 or x >= SIZE - 1 or y >= SIZE - 1:
        return FRAME
    background = mix(GLOW_TOP, GLOW_BOTTOM, (y - 1) / (SIZE - 2))
    cx, cy = SIZE / 2, SIZE / 2 + 0.5
    dx, dy = x - cx, y - cy
    r = math.hypot(dx, dy)
    outer = 12.5
    if r > outer + 1.2:
        return background
    if r > outer:
        return BLACK  # the disc's rim
    # The sign: a centre spot and three blades, 60 degrees wide, one up
    if r < 2.6:
        return BLACK
    angle = (math.degrees(math.atan2(dx, -dy)) + 360) % 360
    in_blade = any(abs(((angle - c + 180) % 360) - 180) < 30 for c in (0, 120, 240))
    if in_blade and 4.0 < r < 11.0:
        return BLACK
    # The yellow, lit from the top left
    light = max(0.0, (-dx - dy) / (outer * 1.4))
    return mix(YELLOW, YELLOW_LIT, light)


def main():
    rows = []
    for py in range(SIZE):
        row = bytearray([0])  # no filter
        for px in range(SIZE):
            acc = [0.0, 0.0, 0.0]
            for sy in range(SS):
                for sx in range(SS):
                    c = sample(px + (sx + 0.5) / SS, py + (sy + 0.5) / SS)
                    for i in range(3):
                        acc[i] += c[i]
            row += bytes(min(255, round(v / (SS * SS))) for v in acc)
        rows.append(bytes(row))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9))
    png += chunk(b"IEND", b"")
    OUT.write_bytes(png)
    print(f"{OUT}: {SIZE}x{SIZE}")


if __name__ == "__main__":
    main()
