#!/usr/bin/env python3
"""The PS Vita button pictures of button_icons.c, at the sizes the game's sheets have them.

  python vita/tools/button_icons.py PACKDIR    PACKDIR: "Others/PS Vita" of Xelu's pack; writes vita/src/runtime/button_icons.h

Standard library only."""
import os
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path[:0] = [os.path.join(ROOT, "tools"), os.path.join(ROOT, "vita", "tools")]
from embed_icons import decode_png  # noqa: E402
from livearea import resize  # noqa: E402

WANT = [("menu_cross", "Vita_Cross", 22, 20), ("menu_circle", "Vita_Circle", 22, 20), ("entry_cross", "Vita_Cross", 18, 17),
        ("entry_triangle", "Vita_Triangle", 18, 17), ("hud_circle", "Vita_Circle", 25, 25),
        ("spin_stick", "Vita_Left_Stick", 45, 46), ("stick", "Vita_Left_Stick", 57, 56), ("r", "Vita_Bumper_Right", 50, 34),
        ("l", "Vita_Bumpter_Left", 50, 34)]


def main():
    out = ["/* The PS Vita's buttons for the game's own sheets (button_icons.c): RGBA, rows top to bottom.",
           " * Artwork: Xelu's controller prompts (Nicolae \"Xelu\" Berbece / Those Awesome Guys, https://thoseawesomeguys.com/prompts/),",
           " * CC0 1.0. Made smaller by vita/tools/button_icons.py. Not from the game's files. */"]
    for name, png, w, h in WANT:
        px = rows(os.path.join(sys.argv[1], png + ".png"))
        ys = [y for y, r in enumerate(px) if any(p[3] > 8 for p in r)]
        xs = [x for x in range(len(px[0])) if any(r[x][3] > 8 for r in px)]
        px = [r[xs[0]:xs[-1] + 1] for r in px[ys[0]:ys[-1] + 1]]
        ih = h if h > .8 * w else min(h, round(w * len(px) / len(px[0])))  # the triggers keep their shape, in the middle
        clear = [[(0, 0, 0, 0)] * w]
        px = clear * ((h - ih) // 2) + resize(px, w, ih) + clear * (h - ih - (h - ih) // 2)
        v = [min(255, max(0, round(c))) for r in px for p in r for c in p]
        out.append("static const unsigned char k_%s[%d * %d * 4] = {" % (name, w, h))
        out += [",".join(map(str, v[i:i + 32])) + "," for i in range(0, len(v), 32)]
        out.append("};")
    with open(os.path.join(ROOT, "vita/src/runtime/button_icons.h"), "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")


def rows(path):
    with open(path, "rb") as f:
        w, h, b = decode_png(f.read(), path, premultiply=False)
    return [[tuple(b[4 * (y * w + x):4 * (y * w + x) + 4]) for x in range(w)] for y in range(h)]


if __name__ == "__main__":
    main()
