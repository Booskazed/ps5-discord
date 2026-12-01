#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The in-game overlay's art (docs/overlay-plan.md mockups A and C), drawn at the exact
size each piece shows at on a 1920x1080 screen, anti-aliased (4x, then scaled down).
Shapes are drawn in their final colours; icons are white, and the overlay tints them.

    python3 overlay/tools/overlay_art.py app/assets/overlay

The sizes here and in overlay/src/app/discord_app.inc go together.
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

OUT = sys.argv[1] if len(sys.argv) > 1 else "app/assets/overlay"
FONT = os.path.join(os.path.dirname(__file__), "../../app/third_party/fonts/NunitoSans-Bold.ttf")
S = 4  # supersampling

# The redesign (the app's Home and call screen): dark glass with a hairline rim lit from the
# top, an iridescent focus outline with soft light around it, green while someone talks,
# red to leave, coral only for live and unread.
DOCK = (24, 25, 32, 232)
# No grey: the panel is night violet, lighter on the left (the app's aurora light comes over it).
NIGHT_L = (34, 24, 70, 238)
NIGHT_R = (16, 17, 46, 238)
CARD = (255, 255, 255, 20)
TILE = (255, 255, 255, 30)
CORAL = (255, 122, 89, 255)
LEAVE = (239, 74, 80, 255)
GLANCE = (34, 24, 70, 230)
LINE = (255, 255, 255, 30)
WHITE = (255, 255, 255, 255)
TALK = (61, 220, 132, 255)
ACCENT = (180, 156, 255, 255)
ACCENT_2 = (125, 155, 255, 255)
RING = ((180, 156, 255), (255, 143, 207), (125, 155, 255))  # the focus outline's three colours


def canvas(w, h):
    img = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    return img, ImageDraw.Draw(img)


def save(img, name, w, h):
    img.resize((w, h), Image.LANCZOS).save(os.path.join(OUT, name + ".png"), optimize=True)


def rounded(name, w, h, r, fill, outline=None, width=0):
    img, d = canvas(w, h)
    inset = width * S // 2 if outline else 0
    d.rounded_rectangle((inset, inset, w * S - 1 - inset, h * S - 1 - inset), r * S, fill=fill,
                        outline=outline, width=width * S)
    save(img, name, w, h)


def mask(w, h, r, inset=0):
    """A rounded rectangle's coverage at the supersampled size."""
    m = Image.new("L", (w * S, h * S), 0)
    ImageDraw.Draw(m).rounded_rectangle((inset, inset, w * S - 1 - inset, h * S - 1 - inset), max(0, r * S - inset),
                                        fill=255)
    return m


def vertical(w, h, top, bottom):
    """A top-to-bottom gradient, RGBA, at the supersampled size."""
    strip = Image.new("RGBA", (1, 256))
    for y in range(256):
        t = y / 255
        strip.putpixel((0, y), tuple(int(round(a + (b - a) * t)) for a, b in zip(top, bottom)))
    return strip.resize((w * S, h * S), Image.BILINEAR)


def rim(w, h, r, width, top_alpha, bottom_alpha, colour=(255, 255, 255)):
    """A hairline along the inside of the edge, brightest at the top."""
    outer = mask(w, h, r)
    inner = mask(w, h, r, int(width * S))
    ring_m = ImageChops.subtract(outer, inner)
    fade = vertical(w, h, colour + (top_alpha,), colour + (bottom_alpha,))
    layer = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    layer.paste(fade, (0, 0), ring_m)
    return layer


def glass(name, w, h, r, top, bottom, rim_top=60, rim_bottom=14, sheen=0):
    """A glass panel: a gradient body, an optional white sheen fading down, and the rim."""
    img = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    img.paste(vertical(w, h, top, bottom), (0, 0), mask(w, h, r))
    if sheen:
        layer = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
        layer.paste(vertical(w, h, (255, 255, 255, sheen), (255, 255, 255, 0)), (0, 0), mask(w, h, r))
        img.alpha_composite(layer)
    img.alpha_composite(rim(w, h, r, 1.5, rim_top, rim_bottom))
    save(img, name, w, h)
    return img


def conic(w, h, start=-0.6):
    """The focus outline's colours going round the centre of a w x h box (final size)."""
    img = Image.new("RGB", (w, h))
    cx, cy = w / 2, h / 2
    px = img.load()
    for y in range(h):
        for x in range(w):
            p = (math.atan2(x - cx, -(y - cy)) - start) / (2 * math.pi)
            p -= math.floor(p)
            s = p * 3
            i = min(2, int(s))
            a, b, t = RING[i], RING[(i + 1) % 3], s - i
            px[x, y] = tuple(int(round(a[k] + (b[k] - a[k]) * t)) for k in range(3))
    return img.resize((w * S, h * S), Image.BILINEAR)


def focus_outline(name, w, h, r, width, glow=0, strength=0.85):
    """The iridescent focus outline (w x h, inside edge `width` thick), with `glow` px of soft
    coloured light around it in the image's margin; nothing inside the outline lights up."""
    W, H = w + 2 * glow, h + 2 * glow
    colours = conic(W, H)
    outline = Image.new("L", (W * S, H * S), 0)
    d = ImageDraw.Draw(outline)
    g = glow * S
    d.rounded_rectangle((g, g, g + w * S - 1, g + h * S - 1), r * S, outline=255, width=int(width * S))
    img = Image.new("RGBA", (W * S, H * S), (0, 0, 0, 0))
    if glow:
        light = outline.filter(ImageFilter.GaussianBlur(glow * S * 0.45)).point(lambda v: min(255, int(v * 1.6)))
        hole = Image.new("L", (W * S, H * S), 0)
        ImageDraw.Draw(hole).rounded_rectangle((g, g, g + w * S - 1, g + h * S - 1), r * S, fill=255)
        light = ImageChops.subtract(light, hole)
        img.paste(colours.convert("RGBA"), (0, 0), light.point(lambda v: int(min(255, v * strength))))
    if glow >= 6:  # a faint band of the first colour just outside the outline
        band = Image.new("L", (W * S, H * S), 0)
        ImageDraw.Draw(band).rounded_rectangle((g - 6 * S, g - 6 * S, g + w * S - 1 + 6 * S, g + h * S - 1 + 6 * S),
                                               (r + 6) * S, outline=40, width=6 * S)
        layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
        layer.paste(Image.new("RGBA", img.size, RING[0] + (255,)), (0, 0), band)
        img.alpha_composite(layer)
    img.paste(colours.convert("RGBA"), (0, 0), outline)
    save(img, name, W, H)


def hgrad(w, h, left, right):
    """A left-to-right gradient, RGBA, at the supersampled size (it stretches vertically unchanged)."""
    strip = Image.new("RGBA", (256, 1))
    for x in range(256):
        t = x / 255
        strip.putpixel((x, 0), tuple(int(round(a + (b - a) * t)) for a, b in zip(left, right)))
    return strip.resize((w * S, h * S), Image.BILINEAR)


def angled_rim(w, h, r, width, stops, angle=160):
    """A hairline whose brightness runs along a CSS-style linear-gradient angle (the app's glass bar:
    bright at the top left, faint in the middle, a little light again at the bottom right).
    stops: (position 0..1, alpha 0..255) pairs."""
    a = math.radians(angle)
    dx, dy = math.sin(a), -math.cos(a)
    span = abs(w * dx) + abs(h * dy)
    alpha = Image.new("L", (w, h))
    px = alpha.load()
    for y in range(h):
        for x in range(w):
            t = min(1.0, max(0.0, ((x - w / 2) * dx + (y - h / 2) * dy) / span + 0.5))
            k = 0
            while k < len(stops) - 2 and t > stops[k + 1][0]:
                k += 1
            (p0, a0), (p1, a1) = stops[k], stops[k + 1]
            px[x, y] = int(a0 + (a1 - a0) * (t - p0) / max(1e-6, p1 - p0))
    ring_m = ImageChops.subtract(mask(w, h, r), mask(w, h, r, int(width * S)))
    ring_m = ImageChops.multiply(ring_m, alpha.resize((w * S, h * S), Image.BILINEAR))
    layer = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    layer.paste(Image.new("RGBA", (w * S, h * S), WHITE), (0, 0), ring_m)
    return layer


def gradient_h(name, w, h, r, left, right):
    """A pill or bar filled left to right."""
    strip = Image.new("RGBA", (256, 1))
    for x in range(256):
        t = x / 255
        strip.putpixel((x, 0), tuple(int(round(a + (b - a) * t)) for a, b in zip(left, right)))
    img = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    img.paste(strip.resize((w * S, h * S), Image.BILINEAR), (0, 0), mask(w, h, r))
    save(img, name, w, h)


def ring(name, size, width, colour):
    img, d = canvas(size, size)
    d.ellipse((width * S // 2, width * S // 2, size * S - width * S // 2, size * S - width * S // 2),
              outline=colour, width=width * S)
    save(img, name, size, size)


def icon(name, draw, size=64):
    img, d = canvas(size, size)
    draw(d, size * S / 64.0)
    save(img, name, size, size)


def mic(d, k, slash=False, colour=WHITE):
    d.rounded_rectangle((24 * k, 8 * k, 40 * k, 38 * k), 8 * k, fill=colour)
    d.arc((16 * k, 18 * k, 48 * k, 46 * k), 0, 180, fill=colour, width=int(4 * k))
    d.line((32 * k, 46 * k, 32 * k, 54 * k), fill=colour, width=int(4 * k))
    d.line((24 * k, 55 * k, 40 * k, 55 * k), fill=colour, width=int(4 * k))
    if slash:
        d.line((14 * k, 10 * k, 52 * k, 56 * k), fill=colour, width=int(5 * k))


def headphones(d, k, slash=False):
    d.arc((12 * k, 10 * k, 52 * k, 50 * k), 180, 360, fill=WHITE, width=int(5 * k))
    d.line((14 * k, 30 * k, 14 * k, 36 * k), fill=WHITE, width=int(5 * k))
    d.line((50 * k, 30 * k, 50 * k, 36 * k), fill=WHITE, width=int(5 * k))
    d.rounded_rectangle((9 * k, 34 * k, 21 * k, 54 * k), 5 * k, fill=WHITE)
    d.rounded_rectangle((43 * k, 34 * k, 55 * k, 54 * k), 5 * k, fill=WHITE)
    if slash:
        d.line((10 * k, 10 * k, 54 * k, 56 * k), fill=WHITE, width=int(5 * k))


def golive(d, k):
    d.ellipse((26 * k, 26 * k, 38 * k, 38 * k), fill=WHITE)
    for r in (13, 22):
        box = (32 * k - r * k, 32 * k - r * k, 32 * k + r * k, 32 * k + r * k)
        d.arc(box, 135, 225, fill=WHITE, width=int(4 * k))
        d.arc(box, -45, 45, fill=WHITE, width=int(4 * k))


def eye(d, k):
    # The demo's four quadratic curves: M6 32 Q17 15 32 15 ...
    points = []
    for a, b, c in (((6, 32), (17, 15), (32, 15)), ((32, 15), (47, 15), (58, 32)),
                    ((58, 32), (47, 49), (32, 49)), ((32, 49), (17, 49), (6, 32))):
        for i in range(25):
            t = i / 24
            points.append(tuple(((1-t)**2*a[j] + 2*(1-t)*t*b[j] + t*t*c[j]) * k for j in (0, 1)))
    d.line(points, fill=WHITE, width=int(4 * k), joint="curve")
    d.ellipse((24*k, 24*k, 40*k, 40*k), fill=WHITE)


def leave(d, k):
    # A handset lying down: a wide arc with the two ends.
    d.arc((6 * k, 22 * k, 58 * k, 58 * k), 200, 340, fill=WHITE, width=int(7 * k))
    d.rounded_rectangle((5 * k, 30 * k, 19 * k, 40 * k), 4 * k, fill=WHITE)
    d.rounded_rectangle((45 * k, 30 * k, 59 * k, 40 * k), 4 * k, fill=WHITE)


def clock(d, k):
    d.ellipse((8 * k, 8 * k, 56 * k, 56 * k), fill=WHITE)
    d.line((32 * k, 18 * k, 32 * k, 33 * k), fill=(0, 0, 0, 0), width=int(5 * k))
    d.line((31 * k, 33 * k, 42 * k, 40 * k), fill=(0, 0, 0, 0), width=int(5 * k))


def bars(d, k):
    for i, h in enumerate((10, 22, 34, 22, 10)):
        x = 12 + i * 9
        d.rounded_rectangle((x * k, (32 - h / 2) * k, (x + 5) * k, (32 + h / 2) * k), 2.5 * k, fill=WHITE)


def glyph(name, size, colour, shape):
    img, d = canvas(size, size)
    k = size * S / 64.0
    d.ellipse((3 * k, 3 * k, 61 * k, 61 * k), outline=colour, width=int(4 * k))
    if shape == "cross":
        d.line((21 * k, 21 * k, 43 * k, 43 * k), fill=colour, width=int(5 * k))
        d.line((43 * k, 21 * k, 21 * k, 43 * k), fill=colour, width=int(5 * k))
    elif shape == "triangle":
        d.polygon([(32 * k, 17 * k), (46 * k, 42 * k), (18 * k, 42 * k)], outline=colour, width=int(4 * k))
        d.line([(32 * k, 17 * k), (46 * k, 42 * k), (18 * k, 42 * k), (32 * k, 17 * k)], fill=colour, width=int(5 * k), joint="curve")
    elif shape == "square":
        d.rectangle((21 * k, 21 * k, 43 * k, 43 * k), outline=colour, width=int(5 * k))
    elif shape == "dpad":  # the app's d-pad glyph: a plus in the ring
        for a, b_, c, e in ((26, 15, 38, 49), (15, 26, 49, 38)):
            d.rounded_rectangle((a * k, b_ * k, c * k, e * k), radius=2 * k, fill=colour)
    else:
        d.ellipse((19 * k, 19 * k, 45 * k, 45 * k), outline=colour, width=int(5 * k))
    save(img, name, size, size)


def toggle(name, on):
    img, d = canvas(60, 34)
    if on:  # the focus outline's first and last colours
        strip = Image.new("RGBA", (256, 1))
        for x in range(256):
            t = x / 255
            strip.putpixel((x, 0), tuple(int(round(a + (b - a) * t)) for a, b in zip(ACCENT, ACCENT_2)))
        img.paste(strip.resize((60 * S, 34 * S), Image.BILINEAR), (0, 0), mask(60, 34, 17))
    else:
        d.rounded_rectangle((0, 0, 60 * S - 1, 34 * S - 1), 17 * S, fill=(255, 255, 255, 46))
    x = 43 if on else 17
    d.ellipse(((x - 13) * S, 4 * S, (x + 13) * S, 30 * S), fill=WHITE)
    save(img, name, 60, 34)


def chevron(name, up):
    img, d = canvas(24, 24)
    k = S
    pts = [(5, 15), (12, 8), (19, 15)] if up else [(5, 9), (12, 16), (19, 9)]
    d.line([(x * k, y * k) for x, y in pts], fill=WHITE, width=3 * k, joint="curve")
    save(img, name, 24, 24)


def ring_dot(name, size, colour=WHITE):
    img, d = canvas(size, size)
    d.ellipse((0, 0, size * S - 1, size * S - 1), fill=colour)
    save(img, name, size, size)


def check(d, k):
    d.line([(14 * k, 33 * k), (27 * k, 46 * k), (50 * k, 20 * k)], fill=WHITE, width=int(7 * k), joint="curve")


def text_pill(name, w, h, fill, text, size, outline=False, dot=False):
    img, d = canvas(w, h)
    if outline:
        d.rounded_rectangle((S, S, w * S - 1 - S, h * S - 1 - S), 7 * S, outline=(200, 205, 215, 255), width=2 * S)
    else:
        d.rounded_rectangle((0, 0, w * S - 1, h * S - 1), h * S // 2, fill=fill)
    font = ImageFont.truetype(FONT, size * S)
    x0 = 0
    if dot:
        x0 = 9 * S
    tw = d.textlength(text, font=font)
    x = (w * S - tw + x0) / 2
    if dot:
        r = 4 * S
        d.ellipse((x - 10 * S - r, h * S / 2 - r, x - 10 * S + r, h * S / 2 + r), fill=WHITE)
    colour = (200, 205, 215, 255) if outline else WHITE
    d.text((x, h * S / 2), text, font=font, fill=colour, anchor="lm")
    save(img, name, w, h)


# The on-screen keyboard (discord_app.inc kKb*): 11 columns of 108 px, rows of 70, caps 62 high.
KB_W, KB_H, KB_PAD, KB_COL, KB_ROW, KB_KEY = 1232, 394, 26, 108, 70, 62
KEY = (58, 61, 70, 255)
FKEY = (72, 76, 87, 255)
HINT = (178, 183, 194, 255)
LOWER = ["1234567890@", "qwertyuiop#", "asdfghjkl'/", "zxcvbnm,.?!"]
SYMBOLS = ["1234567890@", "!\"#$%&'()*+", "-/:;<=>[]\\^", "_`{|}~,.?\u20ac\u00a3"]
# Function row: (first column, columns, kind)
KB_FUNCS = [(0, 1.5, "shift"), (1.5, 1.5, "page"), (3, 3, "space"), (6, 1.5, "back"), (7.5, 1, "left"),
            (8.5, 1, "right"), (9.5, 1.5, "send")]


def keyboard(name, rows, shift, page):
    """shift: 0 off, 1 one-shot, 2 caps lock. page: the page key's word."""
    img, d = canvas(KB_W, KB_H)
    img.paste(hgrad(KB_W, KB_H, (34, 24, 70, 246), (16, 17, 46, 246)), (0, 0), mask(KB_W, KB_H, 24))
    img.alpha_composite(rim(KB_W, KB_H, 24, 1.5, 100, 20))
    big = ImageFont.truetype(FONT, 33 * S)
    mid = ImageFont.truetype(FONT, 27 * S)
    tiny = ImageFont.truetype(FONT, 14 * S)

    def box(c0, cols, r):
        x = KB_PAD + KB_COL * c0
        return x, KB_PAD + KB_ROW * r, KB_COL * cols - 8, KB_KEY

    def cap(b, fill):
        x, y, w, h = b
        d.rounded_rectangle((x * S, y * S, (x + w) * S - 1, (y + h) * S - 1), 13 * S, fill=fill)

    for r, row in enumerate(rows):
        for c, ch in enumerate(row):
            b = box(c, 1, r)
            cap(b, KEY)
            if shift and r > 0 and ch.isalpha():
                ch = ch.upper()
            d.text(((b[0] + b[2] / 2) * S, (b[1] + b[3] / 2 + 1) * S), ch, font=big, fill=WHITE, anchor="mm")
    for c0, cols, kind in KB_FUNCS:
        b = box(c0, cols, 4)
        x, y, w, h = b
        cap(b, FKEY)
        cx, cy = x + w / 2, y + h / 2 + 3
        tag = {"shift": "L2", "left": "L1", "right": "R1", "send": "R2"}.get(kind)
        if tag:
            d.text(((x + w - 8) * S, (y + 6) * S), tag, font=tiny, fill=HINT, anchor="ra")
        if kind in ("space", "back"):  # the button hints are the glyphs of the pad
            g, k = (x + w - 22, y + 8), S
            if kind == "space":
                pts = [(g[0] + 7, g[1]), (g[0] + 14, g[1] + 12), (g[0], g[1] + 12), (g[0] + 7, g[1])]
                d.line([(a * k, b_ * k) for a, b_ in pts], fill=(110, 210, 160, 255), width=2 * k, joint="curve")
            else:
                d.rectangle((g[0] * k, g[1] * k, (g[0] + 13) * k, (g[1] + 13) * k), outline=(235, 140, 205, 255), width=2 * k)
        if kind == "shift":
            col = CORAL if shift == 2 else WHITE
            pts = [(cx, cy - 15), (cx + 15, cy + 1), (cx + 7, cy + 1), (cx + 7, cy + 14), (cx - 7, cy + 14),
                   (cx - 7, cy + 1), (cx - 15, cy + 1)]
            pts = [(a * S, b_ * S) for a, b_ in pts]
            if shift:
                d.polygon(pts, fill=col)
            else:
                d.line(pts + [pts[0]], fill=col, width=3 * S, joint="curve")
            if shift == 2:
                d.rounded_rectangle(((cx - 7) * S, (cy + 18) * S, (cx + 7) * S, (cy + 21) * S), 1 * S, fill=col)
        elif kind == "page":
            d.text((cx * S, (cy - 3) * S), page, font=mid, fill=WHITE, anchor="mm")
        elif kind == "space":
            d.line([((cx - 22) * S, (cy - 2) * S), ((cx - 22) * S, (cy + 8) * S), ((cx + 22) * S, (cy + 8) * S),
                    ((cx + 22) * S, (cy - 2) * S)], fill=WHITE, width=4 * S, joint="curve")
        elif kind == "back":
            pts = [(cx - 20, cy), (cx - 8, cy - 12), (cx + 18, cy - 12), (cx + 18, cy + 12), (cx - 8, cy + 12)]
            d.line([(a * S, b_ * S) for a, b_ in pts + [pts[0]]], fill=WHITE, width=3 * S, joint="curve")
            d.line([((cx - 1) * S, (cy - 5) * S), ((cx + 11) * S, (cy + 5) * S)], fill=WHITE, width=3 * S)
            d.line([((cx + 11) * S, (cy - 5) * S), ((cx - 1) * S, (cy + 5) * S)], fill=WHITE, width=3 * S)
        elif kind in ("left", "right"):
            s = 1 if kind == "right" else -1
            d.polygon([((cx + s * 9) * S, cy * S), ((cx - s * 7) * S, (cy - 11) * S), ((cx - s * 7) * S, (cy + 11) * S)],
                      fill=WHITE)
        elif kind == "send":
            d.text((cx * S, (cy - 3) * S), "Send", font=mid, fill=WHITE, anchor="mm")
    save(img, name, KB_W, KB_H)


def keyboard_art():
    keyboard("kb_lower", LOWER, 0, "@#:")
    keyboard("kb_upper", LOWER, 1, "@#:")
    keyboard("kb_caps", LOWER, 2, "@#:")
    keyboard("kb_symbols", SYMBOLS, 0, "ABC")
    for name, cols in (("kb_hl_1", 1), ("kb_hl_15", 1.5), ("kb_hl_3", 3)):  # the highlighted key: the label shows through
        w = int(KB_COL * cols - 8)
        img, d = canvas(w, KB_KEY)
        d.rounded_rectangle((0, 0, w * S - 1, KB_KEY * S - 1), 13 * S, fill=(180, 156, 255, 105), outline=ACCENT,
                            width=4 * S)
        save(img, name, w, KB_KEY)
    glass("kb_field", KB_W, 72, 18, (40, 30, 82, 246), (26, 22, 60, 246), 90, 22)


def kb_glyph(d, k):
    """A small keyboard: a rounded body and three rows of keys, for the chat's input row."""
    d.rounded_rectangle((4 * k, 14 * k, 60 * k, 50 * k), 6 * k, outline=WHITE, width=int(4 * k))
    for row, (n, y) in enumerate(((6, 23), (6, 31), (0, 0))):
        for i in range(n):
            x = 11 + i * 8.4
            d.rounded_rectangle((x * k, y * k, (x + 4.6) * k, (y + 4.6) * k), 1 * k, fill=WHITE)
    d.rounded_rectangle((20 * k, 40 * k, 44 * k, 44 * k), 2 * k, fill=WHITE)


def x_glyph(d, k, cx, cy, r, colour):
    d.line((cx - r, cy - r, cx + r, cy + r), fill=colour, width=int(2.4 * k))
    d.line((cx + r, cy - r, cx - r, cy + r), fill=colour, width=int(2.4 * k))


def chat_art():
    """The Chat and Mentions tabs (discord_app.inc kStripY and friends)."""
    # The tab strip in liquid glass (the app's tab bar): a dark glass slab with a hairline rim lit from
    # the top left; a frosted lens over the open tab; and the clear bubble the lens lifts into while
    # it travels (discord_app.inc crossfades them).
    img = Image.new("RGBA", (519 * S, 64 * S), (0, 0, 0, 0))
    img.paste(vertical(519, 64, (8, 6, 22, 150), (8, 6, 22, 120)), (0, 0), mask(519, 64, 32))
    sheen = Image.new("RGBA", img.size, (0, 0, 0, 0))
    sheen.paste(vertical(519, 64, (255, 255, 255, 22), (255, 255, 255, 6)), (0, 0), mask(519, 64, 32))
    img.alpha_composite(sheen)
    img.alpha_composite(angled_rim(519, 64, 32, 1.5, ((0, 140), (0.35, 22), (0.62, 10), (1, 70))))
    save(img, "tabs_bg", 519, 64)
    img = Image.new("RGBA", (124 * S, 56 * S), (0, 0, 0, 0))
    img.paste(vertical(124, 56, (255, 255, 255, 48), (255, 255, 255, 18)), (0, 0), mask(124, 56, 28))
    img.alpha_composite(rim(124, 56, 28, 1.5, 110, 40))
    save(img, "tab_on", 124, 56)  # four tabs: kTabOnW
    BW, BH, BR = 150, 82, 41
    img = Image.new("RGBA", (BW * S, BH * S), (0, 0, 0, 0))
    body = Image.new("RGBA", img.size, (0, 0, 0, 0))
    body.paste(vertical(BW, BH, (255, 255, 255, 18), (0, 0, 0, 30)), (0, 0), mask(BW, BH, BR))
    img.alpha_composite(body)
    for inset, alpha in ((int(BH * 0.16 * S), 12), (int(BH * 0.07 * S), 16)):  # the edges catch the light
        band = ImageChops.subtract(mask(BW, BH, BR), mask(BW, BH, BR, inset))
        layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
        layer.paste(Image.new("RGBA", img.size, (255, 255, 255, alpha)), (0, 0), band)
        img.alpha_composite(layer)
    img.alpha_composite(rim(BW, BH, BR, 1.5, 130, 40))
    img.alpha_composite(angled_rim(BW, BH, BR, 1.5, ((0, 220), (0.2, 30), (0.5, 140), (0.72, 20), (1, 220)), angle=120))
    save(img, "tab_bubble", BW, BH)
    # The Rooms tab's row picture: a voice room, green bars on a green-tinted glass square.
    img = Image.new("RGBA", (56 * S, 56 * S), (0, 0, 0, 0))
    img.paste(vertical(56, 56, (61, 220, 132, 64), (61, 220, 132, 34)), (0, 0), mask(56, 56, 16))
    img.alpha_composite(rim(56, 56, 16, 1.5, 120, 30, (61, 220, 132)))
    d = ImageDraw.Draw(img)
    k = 56 * S / 64.0
    for i, h in enumerate((14, 26, 36, 26, 14)):
        x = 15 + i * 7.6
        d.rounded_rectangle((x * k, (32 - h / 2) * k, (x + 4.4) * k, (32 + h / 2) * k), 2.2 * k, fill=TALK)
    save(img, "room_icon", 56, 56)
    ring_dot("badge_dot", 30, CORAL)
    img, d = canvas(64, 64)
    d.rounded_rectangle((0, 0, 64 * S - 1, 64 * S - 1), 16 * S, fill=(255, 255, 255, 26))
    d.text((32 * S, 33 * S), "#", font=ImageFont.truetype(FONT, 38 * S), fill=(207, 211, 219, 255), anchor="mm")
    save(img, "hash_icon", 64, 64)
    glass("msg_row", 519, 126, 16, CARD, (255, 255, 255, 10), 34, 10)
    glass("msg_row_me", 519, 126, 16, (255, 122, 89, 44), (255, 122, 89, 24), 90, 24)  # a message that mentions you
    glass("men_row", 519, 172, 16, CARD, (255, 255, 255, 10), 34, 10)
    focus_outline("men_focus", 519, 172, 16, 3)
    img, d = canvas(150, 48)
    d.rounded_rectangle((0, 0, 150 * S - 1, 48 * S - 1), 24 * S, fill=(255, 255, 255, 52))
    d.ellipse((12 * S, 12 * S, 36 * S, 36 * S), outline=WHITE, width=2 * S)
    x_glyph(d, S, 24 * S, 24 * S, 4.5 * S, WHITE)
    d.text((46 * S, 25 * S), "Open chat", font=ImageFont.truetype(FONT, 20 * S), fill=WHITE, anchor="lm")
    save(img, "btn_open", 150, 48)
    text_pill("chip_you", 62, 30, CORAL, "@you", 17)
    glass("chat_field", 519, 72, 18, (255, 255, 255, 18), (255, 255, 255, 10), 56, 16)
    icon("kb_glyph", kb_glyph, 40)


def main():
    os.makedirs(OUT, exist_ok=True)
    # A: the call panel.
    # The panel in three slices: discord_app.inc stretches the middle to fit what it holds. Dark
    # glass whose rim is bright along the top and fades within the top slice, so the stretched
    # middle and the bottom continue it evenly.
    W, H = 568, 200
    body = Image.new("RGBA", (W * S, H * S), (0, 0, 0, 0))
    body.paste(hgrad(W, H, NIGHT_L, NIGHT_R), (0, 0), mask(W, H, 28))
    # A faint sheen that is gone by the end of the top slice (the stretched middle has none).
    shade = Image.new("L", (1, H * S))
    for y in range(H * S):
        shade.putpixel((0, y), int(18 * max(0.0, 1.0 - y / (40.0 * S))))
    sheen_m = ImageChops.multiply(mask(W, H, 28), shade.resize((W * S, H * S)))
    body.alpha_composite(Image.composite(Image.new("RGBA", body.size, WHITE), Image.new("RGBA", body.size, (0, 0, 0, 0)),
                                         sheen_m))
    edge = ImageChops.subtract(mask(W, H, 28), mask(W, H, 28, int(1.5 * S)))
    ramp = Image.new("L", (1, H * S))
    for y in range(H * S):
        ramp.putpixel((0, y), int(110 - 84 * min(1.0, y / (40.0 * S))))
    edge = ImageChops.multiply(edge, ramp.resize((W * S, H * S)))
    body.alpha_composite(Image.composite(Image.new("RGBA", body.size, WHITE), Image.new("RGBA", body.size, (0, 0, 0, 0)),
                                         edge))
    whole = body.resize((W, H), Image.LANCZOS)
    whole.crop((0, 0, W, 40)).save(os.path.join(OUT, "dock_top.png"), optimize=True)
    whole.crop((0, H - 40, W, H)).save(os.path.join(OUT, "dock_bottom.png"), optimize=True)
    whole.crop((0, H // 2, W, H // 2 + 8)).save(os.path.join(OUT, "dock_mid.png"), optimize=True)
    # Depth: a soft shadow under the panel. discord_app.inc stretches it over the panel and 36 px
    # around it (30 above, 42 below), so the panel's own shape sits 36 px in from each side.
    SW, SH = 640, 1100
    shade_l = Image.new("L", (SW, SH), 0)
    ImageDraw.Draw(shade_l).rounded_rectangle((36, 46, SW - 36, SH - 24), 28, fill=125)
    shade_l = shade_l.filter(ImageFilter.GaussianBlur(20))
    shadow = Image.new("RGBA", (SW, SH), (0, 0, 0, 0))
    shadow.putalpha(shade_l)
    shadow.save(os.path.join(OUT, "dock_shadow.png"), optimize=True)
    # Glow: the app's ring light around the whole panel, violet, pink and blue going round, kept
    # outside it. discord_app.inc stretches it over the panel and 56 px around (kPanelGlow).
    G, GW, GH = 56, 568 + 112, 1100 + 112
    colours = conic(GW // 4, GH // 4, start=-2.2).resize((GW, GH), Image.BILINEAR)
    edge_l = Image.new("L", (GW, GH), 0)
    ImageDraw.Draw(edge_l).rounded_rectangle((G, G, GW - G, GH - G), 28, outline=255, width=16)
    edge_l = edge_l.filter(ImageFilter.GaussianBlur(22)).point(lambda v: min(255, int(v * 2.2)))
    hole = Image.new("L", (GW, GH), 0)
    ImageDraw.Draw(hole).rounded_rectangle((G, G, GW - G, GH - G), 28, fill=255)
    edge_l = ImageChops.subtract(edge_l, hole)
    glow = Image.new("RGBA", (GW, GH), (0, 0, 0, 0))
    glow.paste(colours.convert("RGBA"), (0, 0), edge_l.point(lambda v: int(min(255, v * 0.9))))
    glow.save(os.path.join(OUT, "panel_glow.png"), optimize=True)
    # The aurora's lights inside the panel: a soft white disc that discord_app.inc tints and drifts.
    blob = Image.new("L", (360, 360), 0)
    ImageDraw.Draw(blob).ellipse((70, 70, 290, 290), fill=255)
    blob = blob.filter(ImageFilter.GaussianBlur(52))
    aurora = Image.new("RGBA", (360, 360), WHITE)
    aurora.putalpha(blob)
    aurora.save(os.path.join(OUT, "aurora_blob.png"), optimize=True)
    ring_dot("avatar_none", 106, (60, 64, 72, 255))
    glass("row", 519, 132, 16, CARD, (255, 255, 255, 12), 44, 12)
    # A row of someone talking: green glass with a green rim (the app's talking tile).
    glass("row_talk", 519, 132, 16, (61, 220, 132, 46), (61, 220, 132, 24), 150, 60)
    glass("tile", 122, 140, 22, TILE, (255, 255, 255, 22), 70, 18, sheen=18)
    glass("tile_live", 122, 140, 22, CORAL, (235, 100, 70, 255), 110, 30)
    glass("tile_leave", 122, 140, 22, LEAVE, (215, 58, 64, 255), 110, 30)
    # The focused tile's outline with its light around it: discord_app.inc draws it 16 px
    # larger on every side (kFocusGlow).
    focus_outline("tile_focus", 134, 152, 27, 4, glow=16, strength=1.4)
    focus_outline("row_focus", 519, 132, 16, 3)  # a person's row on the call page (the people menu)
    # The rule over the hints: violet to pink, fading at both ends.
    img = Image.new("RGBA", (519, 2), (0, 0, 0, 0))
    for x in range(519):
        t = x / 518
        fade = math.sin(t * math.pi)
        c = tuple(int(a + (b - a) * t) for a, b in zip(ACCENT[:3], (255, 143, 207)))
        for y in range(2):
            img.putpixel((x, y), c + (int(150 * fade),))
    img.save(os.path.join(OUT, "line.png"), optimize=True)
    rounded("kb_caret", 4, 40, 2, WHITE)  # the keyboard's caret (tinted coral)
    # The mini settings (tabs, rows, inline dropdown): discord_app.inc kTabW and friends.
    for w in (92, 76, 66, 76, 96):
        rounded("pill_%d" % w, w, 40, 20, WHITE)  # tinted: coral when its tab is open
    text_pill("chip_l1", 38, 26, None, "L1", 12, outline=True)
    text_pill("chip_r1", 38, 26, None, "R1", 12, outline=True)
    text_pill("chip_l1r1", 82, 28, None, "L1 / R1", 12, outline=True)
    glass("setting_row", 519, 62, 14, CARD, (255, 255, 255, 10), 30, 10)
    focus_outline("setting_focus", 519, 62, 14, 3)
    toggle("toggle_on", True)
    toggle("toggle_off", False)
    chevron("chevron_down", False)
    chevron("chevron_up", True)
    rounded("slider_track", 170, 8, 4, (255, 255, 255, 46))
    gradient_h("slider_fill", 170, 8, 4, ACCENT, ACCENT_2)
    ring_dot("slider_knob", 26)
    for k in range(2, 7):
        glass("dropdown_%d" % k, 499, 12 + 48 * k, 14, (40, 30, 82, 250), (22, 20, 54, 250), 80, 20)
    glass("option_on", 483, 44, 10, (180, 156, 255, 74), (125, 155, 255, 60), 110, 34)
    icon("check", check, 32)
    ring("ring", 106, 4, TALK)  # someone talking: green, as in the app
    glyph("glyph_cross", 37, (122, 160, 255, 255), "cross")
    glyph("glyph_circle", 37, (255, 92, 110, 255), "circle")
    glyph("glyph_triangle", 37, (110, 210, 160, 255), "triangle")
    glyph("glyph_square", 37, (236, 140, 200, 255), "square")
    glyph("glyph_dpad", 37, (232, 234, 242, 255), "dpad")
    keyboard_art()
    chat_art()
    text_pill("chip_options", 78, 28, None, "OPTIONS", 12, outline=True)
    # C: talking-only card, 16 px above/below the 56 px rows, 4 px row gaps.
    for n in range(1, 4):
        glass("glance_%d" % n, 315, 28 + 60 * n, 18, GLANCE, (16, 17, 46, 232), 110, 26, sheen=18)
    ring("ring_small", 56, 3, TALK)
    icon("eye", eye)
    # Retired talking-card chrome; no current UI references these pieces.
    for name in ("glance_0", "glance_line", "you", "pill_live"):
        old = os.path.join(OUT, name + ".png")
        if os.path.exists(old):
            os.remove(old)
    # Icons: white, tinted where they are used.
    icon("mic", lambda d, k: mic(d, k))
    icon("mic_off", lambda d, k: mic(d, k, True))
    icon("headphones", lambda d, k: headphones(d, k))
    icon("headphones_off", lambda d, k: headphones(d, k, True))
    icon("golive", golive)
    icon("leave", leave)
    icon("clock", clock)
    icon("bars", bars)


if __name__ == "__main__":
    main()
