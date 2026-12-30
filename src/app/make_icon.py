# Copyright (C) 2026 the copyright holder named in README.md
# SPDX-License-Identifier: GPL-3.0-only

"""Draws program.ico: three level bars on a dark square with round corners.

Only for who wants to change the icon: python make_icon.py program.ico
"""

import struct
import sys
import zlib

SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
STEPS = 4  # points looked at in each direction inside one pixel, for smooth edges

SQUARE = (32, 41, 56)
BARS = (
    # left, top, right, bottom in parts of the whole, colour
    (0.20, 0.46, 0.35, 0.80, (63, 185, 80)),
    (0.425, 0.20, 0.575, 0.80, (63, 185, 80)),
    (0.65, 0.34, 0.80, 0.80, (227, 179, 65)),
)


def inside_round(x, y, left, top, right, bottom, radius):
    if not (left <= x <= right and top <= y <= bottom):
        return False
    dx = max(left + radius - x, x - (right - radius), 0)
    dy = max(top + radius - y, y - (bottom - radius), 0)
    return dx * dx + dy * dy <= radius * radius


def colour_at(x, y):
    for left, top, right, bottom, colour in BARS:
        if inside_round(x, y, left, top, right, bottom, 0.04):
            return colour
    return SQUARE if inside_round(x, y, 0.02, 0.02, 0.98, 0.98, 0.18) else None


def picture(size):
    rows = []
    for row in range(size):
        line = bytearray()
        for column in range(size):
            hits = []
            for i in range(STEPS):
                for j in range(STEPS):
                    x = (column + (i + 0.5) / STEPS) / size
                    y = (row + (j + 0.5) / STEPS) / size
                    colour = colour_at(x, y)
                    if colour:
                        hits.append(colour)
            if hits:
                line += bytes(sum(c[k] for c in hits) // len(hits) for k in range(3))
                line.append(255 * len(hits) // (STEPS * STEPS))
            else:
                line += b"\0\0\0\0"
        rows.append(bytes(line))
    return rows


def png(size, rows):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    data = b"".join(b"\0" + row for row in rows)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(data, 9))
        + chunk(b"IEND", b"")
    )


def bitmap(size, rows):
    """The older form inside an icon: from the bottom up, blue first, and a mask of its own."""
    head = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    colours = bytearray()
    for row in reversed(rows):
        for at in range(0, len(row), 4):
            red, green, blue, alpha = row[at : at + 4]
            colours += bytes((blue, green, red, alpha))
    mask = bytes((size + 31) // 32 * 4 * size)
    return head + bytes(colours) + mask


def main():
    images = []
    for size in SIZES:
        rows = picture(size)
        images.append(png(size, rows) if size == 256 else bitmap(size, rows))
    head = struct.pack("<HHH", 0, 1, len(images))
    at = len(head) + 16 * len(images)
    entries = b""
    for size, image in zip(SIZES, images):
        entries += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(image), at)
        at += len(image)
    with open(sys.argv[1], "wb") as file:
        file.write(head + entries + b"".join(images))


if __name__ == "__main__":
    main()
