#!/usr/bin/env python3
"""The Vita app's icon and LiveArea (the page with the start button), made from the player's own disc image.

  python tools/vita/livearea.py IMAGE.iso OUTDIR    writes OUTDIR/icon0.png and OUTDIR/livearea/contents/*

The pictures are the title screen's (file TSTS). Like the PC program's icon (tools/make_icon.py) they are made on the
player's PC while building: they are the game's, so neither they nor a .vpk with them may be committed or shared.
The Vita refuses pictures that are not 8-bit palette PNGs of exactly these sizes. Standard library only."""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from disc_files import read_fst  # noqa: E402
from make_icon import rgb5a3  # noqa: E402

SONIC, SKY, LOGO = 1, 4, 8  # which textures of TSTS
TEMPLATE = """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background><image>bg.png</image></livearea-background>
  <gate><startup-image>startup.png</startup-image></gate>
</livearea>
"""


def unpack(b):
    """the game's archives: 0 + 8-bit literal, or 1 + 8-bit distance + 8-bit length"""
    size = struct.unpack_from(">I", b, 4)[0]
    bits = bin(int.from_bytes(b"\1" + b[32:], "big"))[3:]
    out, p = bytearray(), 0
    while len(out) < size:
        if bits[p] == "0":
            out.append(int(bits[p + 1:p + 9], 2))
            p += 9
        else:
            back, n = int(bits[p + 1:p + 9], 2), int(bits[p + 9:p + 17], 2)
            for _ in range(n):
                out.append(out[-back])
            p += 17
    return bytes(out)


def textures(iso):
    with open(iso, "rb") as f:
        off, size = next(((o, s) for n, o, s in read_fst(f) if n == "TSTS"), (0, 0))
        f.seek(off)
        b = f.read(size)
    if b[:4] != b"\x80\0\0\1":
        sys.exit("livearea: the title screen's file is not in this image")
    b = unpack(b)
    out, i = [], b.find(b"GVRT")
    while i >= 0:
        out.append(b[i:])
        i = b.find(b"GVRT", i + 4)
    return out


def decode(t):
    """a GVRT texture with 256 RGB5A3 colours (8x4 tiles) as rows of (r, g, b, a)"""
    w, h = struct.unpack_from(">HH", t, 12)
    if t[10] != 0x28 or t[11] != 9:
        sys.exit("livearea: unexpected texture format")
    pal = [rgb5a3(v) for v in struct.unpack_from(">256H", t, 16)]
    px, p = [[None] * w for _ in range(h)], 16 + 512
    for ty in range(0, h, 4):
        for tx in range(0, w, 8):
            for y in range(4):
                px[ty + y][tx:tx + 8] = [pal[v] for v in t[p:p + 8]]
                p += 8
    return px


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


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.split("\n\n")[1])
    t, out = textures(sys.argv[1]), sys.argv[2]
    sonic, sky = crop(decode(t[SONIC]), 4, 0, 256, 264), crop(decode(t[SKY]), 2, 4, 254, 190)
    logo = crop(decode(t[LOGO]), 4, 4, 460, 260)
    icon = resize(crop(sky, 40, 0, 226, 186), 128, 128)
    over(icon, resize(sonic, 112, 117), 8, 6)
    start = resize(sky, 280, 158)
    over(start, resize(logo, 256, 144), 12, 7)
    bg = resize(sky, 840, 500)
    over(bg, resize(sonic, 300, 314), 530, 150)
    os.makedirs(out + "/livearea/contents", exist_ok=True)
    for name, px in (("icon0", icon), ("livearea/contents/startup", start), ("livearea/contents/bg", bg)):
        with open("%s/%s.png" % (out, name), "wb") as f:
            f.write(png8(px))
    with open(out + "/livearea/contents/template.xml", "w", newline="\n") as f:
        f.write(TEMPLATE)


if __name__ == "__main__":
    main()
