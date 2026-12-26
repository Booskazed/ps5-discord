#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The themes' stock pictures: one large painting per theme, which the app cuts into 16 pieces.

    python3 tools/canvases.py make 37 painting.png    write app/assets/art/canvas-37.webp
    python3 tools/canvases.py check                   text and initials can be read on every piece

Needs Pillow and numpy, so it runs when a painting changes, not with the tests.
"""
import os
import sys

import numpy as np
from PIL import Image

import themes

ART = os.path.join(themes.ROOT, "app", "assets", "art")
SIZE = (2172, 724)
# As the app draws them: draw.cpp (text_veil where the text ends, face_tint) and pictures.hpp (four by four).
VEIL, SIDE = 0.64, 4


def path(theme):
    return os.path.join(ART, "canvas-%02d.webp" % theme["id"])


def lum(rgb):
    rgb = np.asarray(rgb)
    return np.where(rgb <= 0.03928, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4) @ [0.2126, 0.7152, 0.0722]


def ratio(a, b):
    a, b = np.asarray(a), np.asarray(b)
    return (np.maximum(a, b) + 0.05) / (np.minimum(a, b) + 0.05)


def blocks(px, n):
    """Averages over squares of n pixels: what lies behind one letter's stroke and its edge."""
    h, w = px.shape[0] // n * n, px.shape[1] // n * n
    return px[:h, :w].reshape(h // n, n, w // n, n, 3).mean((1, 3)).reshape(-1, 3)


def check(theme):
    """(what, piece, contrast, needed) for everything too weak."""
    px = np.asarray(Image.open(path(theme)).convert("RGB")) / 255.0
    assert px.shape[1::-1] == SIZE, "%s is not %dx%d" % (path(theme), *SIZE)
    face = np.array(themes.menu(theme)[0]) if theme["light"] else 0x80 / 255
    r, (h, w) = theme["role"], (SIZE[1] // SIDE, SIZE[0] // SIDE)
    for i in range(SIDE * SIDE):
        piece = px[i // SIDE * h:, i % SIDE * w:][:h, :w]
        text = blocks(piece[h // 8:h // 2, : w * 3 // 4], 12)
        veiled = lum(text * (1 - VEIL) + np.array(r["image_scrim"]) * VEIL)
        for role, need in (("on_image", 4.5), ("on_image_dim", 4.5)):
            got = np.percentile(ratio(lum(r[role]), veiled), 5)
            if got < need:
                yield role, i, got, need
        got = ratio(1.0, lum(piece[h // 5:h * 4 // 5, w // 2 - h // 4:w // 2 + h // 4].reshape(-1, 3) * face)).mean()
        if got < 4.0:
            yield "initial", i, got, 4.0


def main(args):
    every = [t for t in themes.load_all(canvases=False) if t["id"]]
    if args[:1] == ["make"] and len(args) == 3:
        theme = next(t for t in every if t["id"] == int(args[1]))
        Image.open(args[2]).convert("RGB").resize(SIZE, Image.LANCZOS).save(path(theme), quality=75, method=6)
        every = [theme]
    elif args != ["check"]:
        sys.exit(__doc__)
    bad, size = 0, 0
    for theme in every:
        if not os.path.exists(path(theme)):
            print("%s: no canvas" % theme["name"])
            bad += 1
            continue
        size += os.path.getsize(path(theme))
        px = np.asarray(Image.open(path(theme)).convert("RGB").resize((217, 72))) / 255.0
        bright = float(px.mean())
        if (bright > 0.5) != bool(theme["light"]):
            print("%s is a %s theme, its canvas has brightness %.2f" % (theme["name"], "light" if theme["light"] else "dark", bright))
        for what, piece, got, need in check(theme):
            print("%s: %s on piece %d is %.2f:1, needs %.1f" % (theme["name"], what, piece, got, need))
            bad += 1
    print("canvases: %.1f MB, %s" % (size / 1e6, "%d misses" % bad if bad else "ok"))
    return bad != 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
