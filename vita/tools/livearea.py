#!/usr/bin/env python3
"""The Vita app's icon and LiveArea (the page with the start button), made from the project's icon (setup/icon.png, by
cedry2kio, credited in the README).

  python vita/tools/livearea.py OUTDIR    writes OUTDIR/icon0.png and OUTDIR/livearea/contents/*

The Vita refuses pictures that are not 8-bit palette PNGs of exactly these sizes. Standard library only."""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from embed_icons import read_png  # noqa: E402

TEMPLATE = """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background><image>bg.png</image></livearea-background>
  <gate><startup-image>startup.png</startup-image></gate>
</livearea>
"""


def resize(px, w, h):
    """bilinear, after halving while the picture is more than twice too large; colours weighted by alpha"""
    px = [[(r * a, g * a, b * a, a) for r, g, b, a in row] for row in px]
    mix = lambda p, q, t: tuple(i + (j - i) * t for i, j in zip(p, q))  # noqa: E731
    while len(px) >= 2 * h and len(px[0]) >= 2 * w:
        px = [[mix(mix(a[x], a[x + 1], .5), mix(b[x], b[x + 1], .5), .5) for x in range(0, len(a) - 1, 2)]
              for a, b in zip(px[::2], px[1::2])]

    def steps(n, m):
        for i in range(n):
            s = min(max((i + .5) * m / n - .5, 0), m - 1)
            yield int(s), min(int(s) + 1, m - 1), s - int(s)
    rows = [[mix(r[a], r[b], t) for a, b, t in steps(w, len(r))] for r in px]
    out = [[mix(p, q, t) for p, q in zip(rows[a], rows[b])] for a, b, t in steps(h, len(rows))]
    return [[(r / a, g / a, b / a, a) if a else (0, 0, 0, 0) for r, g, b, a in row] for row in out]


def over(dst, src, x0, y0):
    for y, row in enumerate(src):
        for x, (r, g, b, a) in enumerate(row):
            if a and 0 <= y0 + y < len(dst) and 0 <= x0 + x < len(dst[0]):
                d, t = dst[y0 + y][x0 + x], a / 255
                dst[y0 + y][x0 + x] = tuple(o + (n - o) * t for o, n in zip(d, (r, g, b))) + (255,)


def crop(px, x0, y0, x1, y1):
    return [row[x0:x1] for row in px[y0:y1]]


def png8(px):
    """opaque, 256 colours chosen by median cut, with the error passed on to the right (no bands in the sky)"""
    count = {}
    for row in px:
        for p in row:
            c = tuple(int(v) >> 2 for v in p[:3])
            count[c] = count.get(c, 0) + 1
    boxes = [list(count)]

    def spread(b):
        r = [max(c[i] for c in b) - min(c[i] for c in b) for i in range(3)]
        return max(r) * sum(count[c] for c in b) ** .5, r.index(max(r))
    todo = [(spread(boxes[0]), boxes[0])]
    while len(todo) < 256 and max(t[0][0] for t in todo):
        (_, axis), b = todo.pop(max(range(len(todo)), key=lambda i: todo[i][0][0]))
        b.sort(key=lambda c: c[axis])
        half, n, cut = sum(count[c] for c in b) / 2, 0, 0
        while cut < len(b) - 1 and (n < half or not cut):
            n += count[b[cut]]
            cut += 1
        todo += [(spread(p), p) for p in (b[:cut], b[cut:])]
    pal = []
    for _, b in todo:
        n = sum(count[c] for c in b)
        pal.append(tuple(min(255, round(sum(c[i] * count[c] for c in b) / n * 4 + 2)) for i in range(3)))
    near, raw = {}, b""
    for row in px:
        line, err = bytearray(1), (0, 0, 0)
        for p in row:
            want = [min(255, max(0, v + e)) for v, e in zip(p, err)]
            key = tuple(int(v) >> 2 for v in want)
            if key not in near:
                near[key] = min(range(len(pal)), key=lambda i: sum((a * 4 + 2 - b) ** 2 for a, b in zip(key, pal[i])))
            i = near[key]
            err = tuple((a - b) * .7 for a, b in zip(want, pal[i]))
            line.append(i)
        raw += bytes(line)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(px[0]), len(px), 8, 3, 0, 0, 0)) +
            chunk(b"PLTE", b"".join(map(bytes, pal))) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def cut_out(px, blue):
    """the logo alone: what the picture's edges reach without crossing the logo's white outline becomes blue"""
    h, w = len(px), len(px[0])
    todo = [(x, y) for x in range(w) for y in (0, h - 1)] + [(x, y) for y in range(h) for x in (0, w - 1)]
    seen = set(todo) | {(x, y) for x in range(170) for y in range(44)}  # and the shoe above the logo
    while todo:
        x, y = todo.pop()
        for p in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if 0 <= p[0] < w and 0 <= p[1] < h and p not in seen and min(px[p[1]][p[0]][:3]) < 215:
                seen.add(p)
                todo.append(p)
    return [[blue if (x, y) in seen else c for x, c in enumerate(row)] for y, row in enumerate(px)]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.split("\n\n")[1])
    out = sys.argv[1]
    w, h, px = read_png(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "setup", "icon.png"))
    if (w, h) != (512, 512):
        sys.exit("livearea: setup/icon.png is expected to be 512x512")
    art = [[tuple(px[(y * w + x) * 4:(y * w + x) * 4 + 4]) for x in range(w)] for y in range(h)]
    blue = tuple(v // 4 * 4 + 2 for v in art[4][4][:3]) + (255,)  # one palette colour: no pattern on the flat ground
    icon = resize(art, 128, 128)
    start = resize(cut_out(crop(art, 108, 338, 420, 512), blue), 280, 158)
    bg = [[blue] * 840 for _ in range(500)]
    over(bg, resize(art, 270, 270), 566, 115)
    os.makedirs(out + "/livearea/contents", exist_ok=True)
    for name, px in (("icon0", icon), ("livearea/contents/startup", start), ("livearea/contents/bg", bg)):
        with open("%s/%s.png" % (out, name), "wb") as f:
            f.write(png8(px))
    with open(out + "/livearea/contents/template.xml", "w", newline="\n") as f:
        f.write(TEMPLATE)


if __name__ == "__main__":
    main()
