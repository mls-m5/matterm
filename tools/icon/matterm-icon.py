#!/usr/bin/env python3
"""Draws matterm's icon from shapes, with no libraries: a dark tile, a light `m` and a green block
cursor. The shapes are distances, so every size is drawn sharp and smooth on its own rather than
scaled. Other designs: --variant prompt (`>_`) or panes (`>_` beside a split); `preview` shows all.
  matterm-icon.py png SIZE OUT.png          one PNG
  matterm-icon.py foreground SIZE OUT.png   the letters alone, inside Android's adaptive-icon safe
                                            zone (the tile colour is the background layer)
  matterm-icon.py header SIZE OUT.h         RGBA pixels as a C++ array (the window icon)
  matterm-icon.py preview OUT.png           the variants side by side
"""
import math, struct, sys, zlib

TILE = (0x1d, 0x20, 0x26)      # the terminal's background
EDGE = (0x3a, 0x40, 0x4a)      # a lighter rim, so the tile shows on a dark panel
LIGHT = (0xec, 0xee, 0xf0)     # the prompt
GREEN = (0x5f, 0xd0, 0x68)     # the cursor: light as well as green, so it shows without colour


def rounded_box(x, y, cx, cy, hw, hh, r):
    qx, qy = abs(x - cx) - hw + r, abs(y - cy) - hh + r
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def segment(x, y, ax, ay, bx, by, w):
    px, py, dx, dy = x - ax, y - ay, bx - ax, by - ay
    t = max(0, min(1, (px * dx + py * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - dx * t, py - dy * t) - w / 2


def shapes(variant, tile=True):
    """(distance function, colour) from the back to the front, in a 0..1 square."""
    out = [(lambda x, y: rounded_box(x, y, .5, .5, .45, .45, .2), EDGE),
           (lambda x, y: rounded_box(x, y, .5, .5, .43, .43, .185), TILE)] if tile else []
    if variant == "prompt":
        out += [(lambda x, y: min(segment(x, y, .25, .31, .45, .5, .085),
                                  segment(x, y, .45, .5, .25, .69, .085)), LIGHT),
                (lambda x, y: rounded_box(x, y, .63, .64, .12, .05, .015), GREEN)]
    elif variant == "panes":
        out += [(lambda x, y: rounded_box(x, y, .6, .5, .012, .3, .006), EDGE),
                (lambda x, y: min(segment(x, y, .2, .36, .34, .5, .07),
                                  segment(x, y, .34, .5, .2, .64, .07)), LIGHT),
                (lambda x, y: rounded_box(x, y, .45, .6, .07, .04, .012), GREEN),
                (lambda x, y: min(rounded_box(x, y, .74, .32, .08, .022, .01),
                                  rounded_box(x, y, .71, .42, .05, .022, .01),
                                  rounded_box(x, y, .75, .52, .09, .022, .01)), EDGE)]
    elif variant == "m":
        w = .085
        out += [(lambda x, y: min(segment(x, y, .24, .68, .24, .36, w),
                                  segment(x, y, .24, .42, .36, .34, w), segment(x, y, .36, .34, .44, .42, w),
                                  segment(x, y, .44, .42, .44, .68, w),
                                  segment(x, y, .44, .42, .56, .34, w), segment(x, y, .56, .34, .64, .42, w),
                                  segment(x, y, .64, .42, .64, .68, w)), LIGHT),
                (lambda x, y: rounded_box(x, y, .76, .64, .045, .05, .012), GREEN)]
    return out


def draw(size, variant, foreground=False):
    """RGBA rows; each shape covers a pixel by how far inside its edge the pixel's centre is.
    foreground: no tile, and the tile's square is the middle 72 of Android's 108 units, which puts
    the letters well inside the 66-unit circle every launcher mask keeps."""
    layers = shapes(variant, tile=not foreground)
    scale, offset = (108 / 72, -18 / 72) if foreground else (1, 0)
    rows = []
    for j in range(size):
        row = bytearray()
        for i in range(size):
            x, y = (i + .5) / size * scale + offset, (j + .5) / size * scale + offset
            r = g = b = a = 0.0
            for distance, colour in layers:
                cover = max(0.0, min(1.0, .5 - distance(x, y) * size / scale))
                if cover > 0:
                    # "over": the new layer on top of what is there (premultiplied).
                    r = colour[0] * cover + r * (1 - cover)
                    g = colour[1] * cover + g * (1 - cover)
                    b = colour[2] * cover + b * (1 - cover)
                    a = cover + a * (1 - cover)
            if a > 0:
                row += bytes((round(r / a), round(g / a), round(b / a), round(a * 255)))
            else:
                row += b"\0\0\0\0"
        rows.append(bytes(row))
    return rows


def png(width, rows):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    raw = b"".join(b"\0" + r for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, len(rows), 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main(argv):
    variant = "m"
    if "--variant" in argv:
        k = argv.index("--variant")
        variant = argv[k + 1]
        del argv[k:k + 2]
    if len(argv) == 4 and argv[1] == "png":
        size = int(argv[2])
        open(argv[3], "wb").write(png(size, draw(size, variant)))
    elif len(argv) == 4 and argv[1] == "foreground":
        size = int(argv[2])
        open(argv[3], "wb").write(png(size, draw(size, variant, foreground=True)))
    elif len(argv) == 4 and argv[1] == "header":
        size = int(argv[2])
        data = b"".join(draw(size, variant))
        lines = [", ".join(str(v) for v in data[k:k + 24]) for k in range(0, len(data), 24)]
        open(argv[3], "w").write(
            "// Generated by tools/icon/matterm-icon.py; do not edit.\n#pragma once\n\n"
            "namespace matterm_icon {\nconstexpr int size = %d;\n"
            "// RGBA, row by row from the top.\nconstexpr unsigned char rgba[] = {\n    %s};\n}\n"
            % (size, ",\n    ".join(lines)))
    elif len(argv) == 3 and argv[1] == "preview":
        variants, size, gap = ["m", "prompt", "panes"], 192, 24
        drawn = [draw(size, v) for v in variants] + [draw(48, v) for v in variants]
        width = len(variants) * (size + gap) + gap
        rows = []
        background = bytes((0x80, 0x80, 0x80, 255))
        def blank(): return bytearray(background * width)
        for _ in range(gap): rows.append(blank())
        for j in range(size):
            row = blank()
            for k in range(len(variants)):
                at = (gap + k * (size + gap)) * 4
                for i in range(size):
                    p = drawn[k][j][i * 4:i * 4 + 4]
                    al = p[3] / 255
                    row[at + i * 4:at + i * 4 + 3] = bytes(round(p[c] * al + 0x80 * (1 - al)) for c in range(3))
            rows.append(row)
        for _ in range(gap): rows.append(blank())
        for j in range(48):
            row = blank()
            for k in range(len(variants)):
                at = (gap + k * (size + gap) + 72) * 4
                for i in range(48):
                    p = drawn[3 + k][j][i * 4:i * 4 + 4]
                    al = p[3] / 255
                    row[at + i * 4:at + i * 4 + 3] = bytes(round(p[c] * al + 0x80 * (1 - al)) for c in range(3))
            rows.append(row)
        for _ in range(gap): rows.append(blank())
        open(argv[2], "wb").write(png(width, [bytes(r) for r in rows]))
    else:
        print(__doc__, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
