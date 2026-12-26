#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Design tokens to C: reads themes/ (W3C Design Tokens format 2025.10) and writes src/themes.h.

    python3 tools/themes.py           write src/themes.h
    python3 tools/themes.py check     the tests: format, ids, contrast, and src/themes.h is current
    python3 tools/themes.py sync      rewrite each colour's components from its hex, after editing the hex

themes/README.md says how to add a theme.
"""
import colorsys
import json
import math
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
DIR = os.path.join(ROOT, "themes")
OUT = os.path.join(ROOT, "src", "themes.h")
EXT = "io.github.dcord"  # our key in $extensions
MAX_STOPS = 5
BLACK, WHITE = (0.0, 0.0, 0.0), (1.0, 1.0, 1.0)
# The Control Center menu lies on Sony's own popup, dark in every theme: its lightest part (from the
# guide's PS5 picture), and the same behind a message that mentions you (#faa61a22 in panel.js).
# Text and icons on the accent stay this white.
MENU, MENU_MENTION = (0x2e / 255, 0x33 / 255, 0x31 / 255), (0x49 / 255, 0x42 / 255, 0x2e / 255)
MENU_WHITE = (0xf8 / 255, 0xf9 / 255, 1.0)

# System roles, then the overlay's component tokens. (name, what it is for)
ROLES = [
    ("ground", "the page, where it is one flat colour"),
    ("surface", "a card, row or pill on the page"),
    ("surface_high", "a chip or button on a card; hover plate"),
    ("surface_off", "a field that cannot be used"),
    ("panel", "a large panel between page and card"),
    ("line", "hairlines"),
    ("track", "an off switch, the empty part of a slider"),
    ("strong", "the strongest ink: rings and marks on the page"),
    ("text", "titles and labels"),
    ("text_body", "message text"),
    ("text_title", "the channel in the chat's title"),
    ("text_soft", "a preview line on a card"),
    ("dim", "secondary text"),
    ("faint", "quiet notes, placeholders"),
    ("accent", "fill or outline: focus, live, unread"),
    ("on_accent", "ink on a button filled with accent"),
    ("on_badge", "ink on a count, a mention or a small mark filled with accent"),
    ("accent_ink", "accent as text or icon"),
    ("tint", "a card that mentions you"),
    ("tint_high", "the icon disc on that card"),
    ("own", "your own message, your own reaction"),
    ("scrim", "what dims the page behind a dialog (drawn see-through)"),
    ("veiled", "the page as it looks behind that scrim"),
    ("glyph", "the cap of a controller button in the hints"),
    ("online", "online, in a call"),
    ("idle", "idle, connecting"),
    ("danger", "do not disturb, muted, failed, leave"),
    ("danger_ink", "the same as text"),
    ("on_danger", "ink on danger"),
    ("ov_dock", "overlay: the panel"),
    ("ov_card", "overlay: a card or row"),
    ("ov_tile", "overlay: a call control"),
    ("ov_leave", "overlay: the leave control"),
    ("ov_leave_ink", "overlay: its icon and label"),
    ("ov_glance", "overlay: the speaker cards over the game"),
    ("ov_tabs", "overlay: the bar behind the tabs"),
    ("ov_field", "overlay: text field, dropdown"),
    ("ov_outline", "overlay: a field's edge, an off switch"),
    ("ov_chip", "overlay: a closed tab, the # disc"),
    ("ov_key", "overlay: a letter key"),
    ("ov_fkey", "overlay: a function key"),
    ("ov_hint", "overlay: small marks on keys and discs"),
    ("ov_mention", "overlay: a message that mentions you"),
    ("ov_strong", "overlay: icons"),
    ("ov_text", "overlay: labels"),
    ("ov_dim", "overlay: secondary labels"),
    ("ov_on_accent", "overlay: ink on a tab, badge or button filled with accent"),
    ("ov_glance_ring", "overlay: who is talking, on a speaker card"),
    ("shadow", "the soft shadow under a card"),
    ("image_scrim", "the veil over a card's picture, under its text"),
    ("image_disc", "small discs on a picture"),
    ("on_image", "text on a veiled picture"),
    ("on_image_dim", "secondary text on a veiled picture"),
    ("on_image_faint", "an empty room's bars on a picture"),
    ("on_image_live", "online, on a picture's disc"),
    ("on_image_accent", "the accent, on a picture's disc"),
]
NAMES = [n for n, _ in ROLES]
SEEDS = ("text", "dim", "accent")  # every theme gives these, and a ground or a gradient


class Bad(Exception):
    pass


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def luminance(c):
    r, g, b = (x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4 for x in c)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
    """WCAG 2 contrast ratio."""
    x, y = sorted((luminance(a), luminance(b)))
    return (y + 0.05) / (x + 0.05)


def hex_of(c):
    return "#%02x%02x%02x" % tuple(min(255, max(0, int(x * 255 + 0.5))) for x in c)


def quantised(c):
    h = hex_of(c)
    return tuple(int(h[i:i + 2], 16) / 255 for i in (1, 3, 5))


def readable(c, grounds, ratio, toward):
    """c, moved toward black or white only as far as it takes to read on every ground."""
    for step in range(101):
        got = quantised(mix(c, toward, step / 100))
        if min(contrast(got, g) for g in grounds) >= ratio:
            return got
    raise Bad("no readable shade of " + hex_of(c))


def lab(c):
    r, g, b = (x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4 for x in c)
    f = lambda t: t ** (1 / 3) if t > 0.008856 else 7.787 * t + 16 / 116
    x, y, z = (f((0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047), f(0.2126 * r + 0.7152 * g + 0.0722 * b),
               f((0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883))
    return 116 * y - 16, 500 * (x - y), 200 * (y - z)


def distance(a, b):
    """CIE76: how different two areas look. Contrast ratios are for text and say little about two pale areas."""
    return math.dist(lab(a), lab(b))


def apart(c, others, need, toward):
    """c, moved toward another colour only as far as it takes to stand out from the others."""
    for step in range(101):
        got = quantised(mix(c, toward, step / 100))
        if min(distance(got, o) for o in others) >= need:
            return got
    raise Bad("no shade of %s stands out" % hex_of(c))


# Reading the format.

def tokens(node, path=(), kind=None):
    """Yields (dotted name, type, value, extensions); a group's $type covers its tokens."""
    kind = node.get("$type", kind)
    if "$value" in node:
        yield ".".join(path), kind, node["$value"], node.get("$extensions", {}).get(EXT, {})
        return
    for key, child in node.items():
        if key.startswith("$"):
            continue
        if re.search(r"[{}.]", key) or not isinstance(child, dict):
            raise Bad("bad token or group name: " + ".".join(path + (key,)))
        yield from tokens(child, path + (key,), kind)


def colour(value, table, seen=()):
    if isinstance(value, str):
        name = value[1:-1]
        if value[:1] + value[-1:] != "{}" or name not in table or name in seen:
            raise Bad("bad reference " + value)
        if table[name][0] != "color":
            raise Bad(value + " is not a colour")
        return colour(table[name][1], table, seen + (name,))
    if not isinstance(value, dict) or value.get("colorSpace") != "srgb" or value.get("alpha", 1) != 1:
        raise Bad("colours are opaque srgb objects, got " + json.dumps(value))
    c = value["components"]
    if len(c) != 3 or not all(isinstance(x, (int, float)) and 0 <= x <= 1 for x in c):
        raise Bad("components are three numbers from 0 to 1: " + json.dumps(value))
    if "hex" in value and value["hex"].lower() != hex_of(c):
        raise Bad("%s and its components differ; run: python3 tools/themes.py sync" % value["hex"])
    return quantised(c)


def angle_of(value):
    if type(value) not in (int, float) or not -360 <= value <= 360: # NaN is in no range
        raise Bad("the page's angle is a number from -360 to 360")
    return float(value)


def load(path):
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    about = doc.get("$extensions", {}).get(EXT, {})
    table = {name: (kind, value, ext) for name, kind, value, ext in tokens(doc)}
    theme = {"file": os.path.basename(path), "id": about["id"], "name": about["name"], "group": about["group"],
             "raw": [],
             "light": {"light": True, "dark": False}[about["mode"]], "angle": 0.0, "stops": []}
    given = {}
    for name, (kind, value, ext) in table.items():
        group, _, role = name.partition(".")
        if group == "role":
            if role not in NAMES:
                raise Bad("unknown role " + role)
            if kind != "color":
                raise Bad("role." + role + " is not a color token")
            given[role] = colour(value, table)
        elif name == "page":
            if kind != "gradient" or not 2 <= len(value) <= MAX_STOPS:
                raise Bad("page is a gradient of 2 to %d stops" % MAX_STOPS)
            veil = WHITE if theme["light"] else BLACK
            at = [s["position"] for s in value]
            if at != sorted(at) or at[0] < 0 or at[-1] > 1:
                raise Bad("gradient positions rise from 0 to 1")
            theme["angle"] = angle_of(ext["angle"])
            # The veil is laid over the gradient here, so the console draws it in one go.
            theme["raw"] = [colour(s["color"], table) for s in value]
            theme["stops"] = [(p, quantised(mix(colour(s["color"], table), veil, ext["veil"])))
                              for p, s in zip(at, value)]
        elif group != "palette":
            raise Bad("unknown group " + group)
    for seed in SEEDS + (() if theme["stops"] else ("ground",)):
        if seed not in given:
            raise Bad("missing role." + seed)
    theme["given"] = given
    theme["role"] = derive(theme, given)
    return theme


def page_average(stops):
    at = lambda t: next((mix(a[1], b[1], (t - a[0]) / max(1e-6, b[0] - a[0])) for a, b in zip(stops, stops[1:])
                         if a[0] <= t <= b[0]), stops[0][1] if t < stops[0][0] else stops[-1][1])
    points = [at(i / 64) for i in range(65)]
    return tuple(sum(p[i] for p in points) / len(points) for i in range(3))


def derive(theme, given):
    """Every role the file leaves out, from the ones it gives. The order matters: later roles use earlier ones."""
    light, r = theme["light"], {}

    def role(name, make):
        r[name] = given.get(name) or quantised(make())

    text, accent = given["text"], given["accent"]
    toward = BLACK if light else WHITE
    shade = mix(text, accent, 0.5)
    if light:  # a pale page is deepened until near-white cards stand out on it
        paper = given.get("surface") or mix(WHITE, accent, 0.012)
        theme["stops"] = [(p, apart(c, [paper], 9, shade)) for p, c in theme["stops"]]
        if "ground" in given:
            given = dict(given, ground=apart(given["ground"], [paper], 9, shade))
        given.setdefault("surface", quantised(paper))
    role("ground", lambda: page_average(theme["stops"]))
    ground = r["ground"]
    top = max(ground)  # dark surfaces rise toward a light tint of the page's own hue
    lift = mix(WHITE, tuple(c / top for c in ground) if top > 0.02 else accent, 0.45 if top > 0.02 else 0.1)
    page = [c for _, c in theme["stops"]] or [ground]
    role("surface", lambda: apart(mix(ground, lift, 0.10), page, 5, lift))
    role("surface_high", lambda: apart(mix(ground, shade, 0.06), page, 6, shade) if light else mix(ground, lift, 0.165))
    surface, high = r["surface"], r["surface_high"]
    cards = page + [surface, high]
    role("surface_off", lambda: mix(ground, surface, 0.5))
    role("panel", lambda: mix(ground, surface, 0.25 if light else 0.4))  # rows lie on it as surfaces
    role("line", lambda: mix(ground, text, 0.2 if light else 0.12))
    role("track", lambda: readable(mix(ground, text, 0.38), [surface], 3, BLACK) if light else high)
    role("strong", lambda: mix(text, toward, 0.6))
    role("text", None)
    role("text_title", lambda: readable(mix(text, accent, 0.4), page, 4.5, toward))
    given = dict(given, dim=readable(given["dim"], cards + [apart(mix(surface, accent, 0.14), page, 5, accent)], 5.5 if light else 4.5, toward) if theme["id"] else given["dim"])
    role("dim", None)
    role("text_soft", lambda: mix(text, r["dim"], 0.45))
    role("accent", None)
    ink = WHITE if contrast(WHITE, accent) >= 4.5 else mix(BLACK, accent, 0.1)
    role("on_accent", lambda: ink)
    role("on_badge", lambda: r["on_accent"])
    role("tint", lambda: apart(mix(surface, accent, 0.14), page, 5, accent))
    role("tint_high", lambda: mix(r["tint"], accent, 0.14))
    role("own", lambda: apart(mix(surface, accent, 0.13), page + [surface], 7, accent))
    notes = page + [surface, high, r["own"], r["tint"]]  # "(edited)" stands in every kind of bubble
    role("faint", lambda: readable(readable(mix(r["dim"], ground, 0.4), notes, 3, toward), page, 4 if light else 3, toward))
    role("text_body", lambda: readable(mix(text, ground, 0.08), cards + [r["tint"], r["own"]], 7, toward))
    role("accent_ink", lambda: readable(accent, cards + [r["tint"], r["tint_high"], r["own"]], 4.5, toward))
    role("scrim", lambda: mix(BLACK, mix(text, accent, 0.4), 0.16) if light else mix(BLACK, ground, 0.55))
    role("veiled", lambda: mix(ground, r["scrim"], 0.74))
    role("glyph", lambda: r["scrim"] if light else ground)
    for name, dark_c, light_c in (("online", 0x3ddc84, 0x1c8a4e), ("idle", 0xf5b544, 0xa86a00), ("danger", 0xed4245, 0xd6363f)):
        value = light_c if light else dark_c
        value = tuple((value >> s & 255) / 255 for s in (16, 8, 0))
        role(name, lambda: readable(value, cards, 4.5 if name == "online" else 3, toward))  # "Connected" is text
    role("danger_ink", lambda: readable(r["danger"], cards, 4.5, toward))
    role("on_danger", lambda: WHITE if contrast(WHITE, r["danger"]) >= 3 else mix(BLACK, r["danger"], 0.1))
    role("ov_dock", lambda: ground)
    role("ov_card", lambda: surface)
    role("ov_tile", lambda: high)
    role("ov_leave", lambda: mix(surface, r["danger"], 0.20))
    role("ov_leave_ink", lambda: readable(r["danger"], [r["ov_leave"]], 4.5, toward))
    # Over the game, with white names at any opacity: dark in light themes too.
    role("ov_glance", lambda: mix(BLACK, accent, 0.14) if light else mix(ground, surface, 0.35))
    role("ov_tabs", lambda: mix(ground, text, 0.07) if light else mix(ground, BLACK, 0.25))
    role("ov_field", lambda: surface if light else mix(ground, BLACK, 0.18))
    role("ov_outline", lambda: r["track"] if light else mix(ground, lift, 0.26))
    role("ov_chip", lambda: mix(ground, lift, 0.18) if not light else apart(high, [r["ov_dock"], r["ov_tabs"]], 6, shade))
    role("ov_key", lambda: surface if light else mix(ground, lift, 0.18))
    role("ov_fkey", lambda: mix(ground, text, 0.16) if light else apart(mix(ground, lift, 0.25), [r["ov_key"]], 5.5, lift))
    role("ov_hint", lambda: readable(r["dim"], [r["ov_fkey"], r["ov_chip"]], 4.5, toward))
    role("ov_mention", lambda: mix(r["ov_card"], accent, 0.14))
    role("ov_strong", lambda: r["strong"])
    role("ov_text", lambda: text)
    role("ov_dim", lambda: readable(r["dim"], [r[n] for n in ("ov_dock", "ov_card", "ov_tabs", "ov_mention")], 4.5, toward))
    role("ov_on_accent", lambda: r["on_accent"])
    role("ov_glance_ring", lambda: readable(accent, [r["ov_glance"]], 3, WHITE))
    fixed = lambda n: tuple((n >> s & 255) / 255 for s in (16, 8, 0))
    role("shadow", lambda: mix(BLACK, shade, 0.45) if light else BLACK)
    role("image_scrim", lambda: surface if light else fixed(0x0d0e12))
    role("image_disc", lambda: surface if light else fixed(0x16181d))
    disc = [r["image_disc"]]
    role("on_image", lambda: r["strong"] if light else fixed(0xf2f3f5))
    role("on_image_dim", lambda: r["text_body"] if light else fixed(0xd8dbe2))
    role("on_image_faint", lambda: r["faint"] if light else fixed(0xa3a9b6))
    role("on_image_live", lambda: readable(r["online"], disc, 3, toward) if light else fixed(0x3ddc84))
    role("on_image_accent", lambda: readable(accent, disc, 3, toward))
    return r


def load_all(canvases=True):
    with open(os.path.join(DIR, "dcord.resolver.json"), encoding="utf-8") as f:
        book = json.load(f)
    if book.get("version") != "2025.10":
        raise Bad("dcord.resolver.json: version is 2025.10")
    if book["resolutionOrder"] != [{"$ref": "#/modifiers/theme"}]:
        raise Bad("dcord.resolver.json: resolutionOrder is the theme modifier alone")
    modifier = book["modifiers"]["theme"]
    themes = []
    for name, sources in modifier["contexts"].items():
        (source,) = sources
        path = source["$ref"]
        try:
            theme = load(os.path.join(DIR, path))
            if path != name + ".tokens.json":
                raise Bad("context and file names differ")
        except (Bad, KeyError, TypeError, ValueError) as why:
            raise Bad("themes/%s: %s: %s" % (path, type(why).__name__, why))
        themes.append(theme)  # the file's order is the picker's
    if any(type(t["id"]) is not int for t in themes):
        raise Bad("an id is a whole number")
    ids = sorted(t["id"] for t in themes)
    if ids != list(range(len(themes))):
        raise Bad("ids run from 0 with no gap or repeat, got %s" % ids)
    if len(themes) > 255:
        raise Bad("the picker's list holds 255 themes")
    if next(t for t in themes if t["id"] == 0)["file"] != modifier["default"] + ".tokens.json":
        raise Bad("theme 0 is the default")
    extra = {f for f in os.listdir(DIR) if f.endswith(".tokens.json")} - {t["file"] for t in themes}
    if extra:
        raise Bad("not listed in dcord.resolver.json: " + ", ".join(sorted(extra)))
    # Its stock pictures are cut from one canvas (tools/canvases.py makes and checks it); theme 0 has paintings.
    for t in themes if canvases else ():
        for name in ["canvas-%02d.webp" % t["id"]] if t["id"] else ["scene-%02d.jpg" % i for i in range(16)]:
            if not os.path.exists(os.path.join(ROOT, "app", "assets", "art", name)):
                raise Bad("%s has no app/assets/art/%s" % (t["name"], name))
    if len({t["name"] for t in themes}) != len(themes):
        raise Bad("two themes share a name")
    return themes


def menu(theme):
    """The accent on the Control Center menu: behind white text, as a mark or text, behind an initial."""
    accent = theme["role"]["accent"]
    fill = readable(accent, [MENU], 2.0, WHITE)
    # Darker with half of the greying that plain black gives: gold stays gold, a pastel does not turn neon.
    h, l, s = colorsys.rgb_to_hls(*fill)
    fill = next(c for c in (quantised(mix(mix(fill, BLACK, k / 100), colorsys.hls_to_rgb(h, l * (1 - k / 100), s), 0.5)) for k in range(100))
                if contrast(c, MENU_WHITE) >= 4.5)
    return [quantised(c) for c in (fill, readable(accent, [MENU, MENU_MENTION], 4.5, WHITE), mix(fill, BLACK, 0.18))]


def turned(c, by):
    h, l, s = colorsys.rgb_to_hls(*c)
    return colorsys.hls_to_rgb((h + by) % 1, l, s)


# (role, grounds, ratio). "page" is every stop of the page's gradient.
NEEDS = [
    ("text", ("page", "surface", "surface_high", "panel", "tint", "own"), 7.0),
    ("text_body", ("page", "surface", "own", "tint"), 7.0),
    ("text_soft", ("surface", "tint"), 4.5),
    ("dim", ("page", "surface", "surface_high", "tint"), 4.5),
    ("faint", ("page", "surface", "surface_high", "own", "tint"), 3.0),
    ("accent", ("page", "surface"), 3.0),
    ("accent_ink", ("page", "surface", "surface_high", "tint", "tint_high", "own"), 4.5),
    ("on_accent", ("accent",), 4.5),
    ("on_badge", ("accent",), 4.5),
    ("on_danger", ("danger",), 3.0),
    ("online", ("surface", "surface_high"), 4.5),
    ("danger", ("page", "surface"), 3.0),
    ("danger_ink", ("page", "surface", "surface_high"), 4.5),
    ("ov_strong", ("ov_dock", "ov_card", "ov_tile", "ov_key", "ov_fkey", "ov_field", "ov_tabs", "ov_mention"), 4.5),
    ("ov_text", ("ov_dock", "ov_card", "ov_tile", "ov_key", "ov_fkey", "ov_field", "ov_mention", "ov_chip"), 4.5),
    ("ov_dim", ("ov_dock", "ov_card", "ov_tabs", "ov_mention"), 4.5),
    ("ov_hint", ("ov_fkey", "ov_chip"), 4.5),
    ("ov_leave_ink", ("ov_leave",), 4.5),
    ("ov_on_accent", ("accent",), 4.5),
    ("white", ("ov_glance",), 7.0),  # names on a speaker card
    ("ov_glance_ring", ("ov_glance",), 3.0),
    ("accent", ("ov_card", "ov_dock"), 3.0),
]
# Parts that lie on each other must look like two parts: (role, grounds, distance in dark themes, in light ones).
APART = [
    ("surface", ("page",), 4.5, 8.5),
    ("surface", ("panel",), 3.0, 6.0),
    ("surface_high", ("page", "surface"), 4.5, 5.5),
    ("tint", ("page", "surface"), 5.0, 5.0),
    ("own", ("page", "surface"), 6.5, 6.5),
    ("line", ("page", "panel"), 7.0, 7.0),
    ("ov_card", ("ov_dock",), 4.5, 6.0),
    ("ov_key", ("ov_dock",), 4.5, 6.0),
    ("ov_fkey", ("ov_dock", "ov_key"), 5.0, 5.0),
    ("ov_chip", ("ov_dock", "ov_tabs"), 5.0, 5.0),
]
# Theme 0 is the look Dcord already had; these known misses stay as they were.
KNOWN = {("faint", "own"), ("faint", "surface_high"), ("danger_ink", "surface"), ("danger_ink", "surface_high"), ("danger_ink", "page"), ("on_badge", "accent"), ("accent_ink", "tint_high"), ("ov_hint", "ov_fkey"),
         ("ov_on_accent", "accent")}


def contrast_misses(theme):
    r = dict(theme["role"], white=WHITE)
    for role, grounds, need in NEEDS:
        for g in grounds:
            for c in ([s for _, s in theme["stops"]] or [r["ground"]]) if g == "page" else [r[g]]:
                got = contrast(r[role], c)
                if got < need and not (theme["id"] == 0 and (role, g) in KNOWN):
                    yield "%s: %s on %s is %.2f:1, needs %.1f" % (theme["name"], role, g, got, need)
    fill, mark, disc = menu(theme)
    for what, a, b, need in (("text on a button", MENU_WHITE, fill, 4.5), ("a button", fill, MENU, 1.9), ("a name", mark, MENU, 4.5), ("a name in a mention", mark, MENU_MENTION, 4.5),
                             ("an initial", MENU_WHITE, disc, 4.5)):
        if contrast(a, b) < need:
            yield "%s: %s in the Control Center menu is %.2f:1, needs %.1f" % (theme["name"], what, contrast(a, b), need)
    for role, grounds, dark, light in APART:
        for g in grounds:
            for c in ([s for _, s in theme["stops"]] or [r["ground"]]) if g == "page" else [r[g]]:
                got, need = distance(r[role], c), light if theme["light"] else dark
                if got < need:
                    yield "%s: %s hardly stands out from %s: %.1f, needs %.1f" % (theme["name"], role, g, got, need)


def header(themes):
    by_id = sorted(themes, key=lambda t: t["id"])
    out = ["// SPDX-License-Identifier: AGPL-3.0-or-later",
           "// Generated by tools/themes.py from themes/. Do not edit: change a token file, then run it.",
           "// Shared by the core, the app and the overlay.",
           "#pragma once", "", "#include <stdint.h>", "",
           "enum { THEME_COUNT = %d, THEME_MAX_STOPS = %d };" % (len(themes), MAX_STOPS), "",
           "enum theme_role {"]
    out += ["    THEME_%s, // %s" % (n.upper(), about) for n, about in ROLES]
    out += ["    THEME_ROLES", "};", "",
            "typedef struct {", "    const char *name, *group;",
            "    uint8_t id, light;",
            "    uint8_t stops;                    // 0: a flat page in THEME_GROUND",
            "    float angle;                      // CSS degrees: 180 runs top to bottom",
            "    float at[THEME_MAX_STOPS];        // 0..1 along the gradient",
            "    uint32_t stop[THEME_MAX_STOPS];   // 0xRRGGBB, the veil already laid over",
            "    uint32_t role[THEME_ROLES];       // 0xRRGGBB",
            "    uint32_t menu[3];                 // the Control Center menu: buttons, marks and names, behind an initial", "} theme_data;", "",
            "// A theme by its saved id; anything unknown is the default.",
            "static inline const theme_data *theme_by_id(int id)", "{",
            "    static const theme_data all[THEME_COUNT] = {"]
    num = lambda c: "0x" + hex_of(c)[1:]
    for t in by_id:
        at = ", ".join("%.4ff" % p for p, _ in t["stops"]) or "0"
        stops = ", ".join(num(c) for _, c in t["stops"]) or "0"
        roles = [num(t["role"][n]) for n in NAMES]
        out.append('        {%s, %s, %d, %d, %d, %.2ff, {%s}, {%s}, { // %d' % (
            json.dumps(t["name"], ensure_ascii=False), json.dumps(t["group"], ensure_ascii=False), t["id"], t["light"], len(t["stops"]), t["angle"], at, stops, t["id"]))
        out += ["            " + ", ".join(roles[i:i + 9]) + "," for i in range(0, len(roles), 9)]
        out.append("        }, {%s}}," % ", ".join(num(c) for c in menu(t)))
    out += ["    };", "    return &all[id > 0 && id < THEME_COUNT ? id : 0];", "}", "",
            "// The picker's order: position to id.", "static inline int theme_in_order(int position)", "{",
            "    static const uint8_t order[THEME_COUNT] = {" + ", ".join(str(t["id"]) for t in themes) + "};",
            "    return order[position > 0 && position < THEME_COUNT ? position : 0];", "}", ""]
    return "\n".join(out)


def sync():
    def fix(node):
        if isinstance(node, dict):
            if "hex" in node and "components" in node:
                node["components"] = [round(int(node["hex"][i:i + 2], 16) / 255, 4) for i in (1, 3, 5)]
            for child in node.values():
                fix(child)
        elif isinstance(node, list):
            for child in node:
                fix(child)
    for name in sorted(os.listdir(DIR)):
        if name.endswith(".tokens.json"):
            path = os.path.join(DIR, name)
            with open(path, encoding="utf-8") as f:
                doc = json.load(f)
            fix(doc)
            with open(path, "w", encoding="utf-8") as f:
                f.write(dump(doc))


def dump(doc):
    """JSON with one token or gradient stop to a line."""
    text = json.dumps(doc, indent=2, ensure_ascii=False)
    squeeze = lambda m: re.sub(r"\s*\n\s*", " ", m.group(0))
    text = re.sub(r"\[[^\[\]{}]*\]", squeeze, text)         # components
    text = re.sub(r"\{[^{}]*\}", squeeze, text)             # colour objects
    text = re.sub(r'\{\s*"(?:\$value|color)": \{[^{}]*\}[^{}]*\}', squeeze, text)
    return text + "\n"


def self_check():
    """The parts a wrong palette would not show."""
    assert abs(contrast(WHITE, BLACK) - 21) < 1e-6 and contrast(WHITE, WHITE) == 1
    red = {"colorSpace": "srgb", "components": [1, 0, 0], "hex": "#ff0000"}
    table = {"palette.a": ("color", red, {}), "palette.b": ("color", "{palette.a}", {}),
             "palette.c": ("color", "{palette.d}", {}), "palette.d": ("color", "{palette.c}", {})}
    assert colour("{palette.b}", table) == (1, 0, 0)
    for wrong in ("{palette.c}", "{palette.x}", "#ff0000", dict(red, hex="#fe0000"), dict(red, alpha=0.5)):
        try:
            colour(wrong, table)
        except Bad:
            continue
        raise AssertionError("accepted %s" % (wrong,))
    assert angle_of(180) == 180
    for wrong in ("NaN", "180", math.nan, 1e100, None):
        try:
            angle_of(wrong)
        except Bad:
            continue
        raise AssertionError("accepted the angle %s" % (wrong,))


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "write"
    try:
        if what == "sync":
            return sync()
        themes = load_all()
        text = header(themes)
        if what == "check":
            self_check()
            wrong = [m for t in themes for m in contrast_misses(t)]
            with open(OUT, encoding="utf-8") as f:
                if f.read() != text:
                    wrong.append("src/themes.h is out of date; run: python3 tools/themes.py")
            if wrong:
                sys.exit("\n".join(wrong))
            print("themes: %d ok" % len(themes))
        else:
            with open(OUT, "w", encoding="utf-8") as f:
                f.write(text)
    except Bad as why:
        sys.exit(str(why))


if __name__ == "__main__":
    main()
