#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes the guide's theme gallery: one picture a theme, one of all themes, and the page.

    python3 tools/theme_gallery.py <pages> <overlay>

<pages>/<id>/ holds the app's pictures (make -C app host-snapshots, then
DCORD_THEME=<id> hui_snapshots app/assets <pages>/<id>) and <overlay>/<id>.png the overlay's
(overlay/tools/preview.py). Both show made-up people and servers only. Needs Pillow.
"""
import json
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
import themes  # noqa: E402

GUIDE = os.path.join(os.path.dirname(__file__), "..", "guide")
PAGES = ("01-Dcord-home-after-settings", "01-Dcord-tab-servers", "01-Dcord-chat", "01-Dcord-voice-room", "01-Dcord-settings-voice")
INTRO = """# Themes

A theme changes the colours of the app, of the overlay in games, of the accents in Dcord's Control Center menu, and of the controller's light bar while Dcord is in front. It also has its own stock pictures for servers, voice rooms and people that have no picture of their own. The screenshots on this page use made-up people and servers.

## Change the theme

1. Go to **Settings**, then **Appearance**, and press <kbd>Cross</kbd>.
2. Press <kbd>Left</kbd> or <kbd>Right</kbd> to move through the themes.
3. Press <kbd>Up</kbd> to go to the preview, then use <kbd>Left</kbd> or <kbd>Right</kbd> to see other screens.
4. Press <kbd>Down</kbd> to return to the themes.
5. Press <kbd>Cross</kbd> to keep the highlighted theme.

![Matinee, a dark red theme: a large Home screen preview with made-up people, above a row of themes with Matinee highlighted.](../screenshots/themes/theme-page.webp)

You can press <kbd>L1</kbd> or <kbd>R1</kbd> to jump between theme groups, or <kbd>Circle</kbd> to leave and go back to the theme you had. Your theme is saved for this PS5 user only and doesn't change your Discord account.

![Theme page in the light Sandstone theme. The server page preview is highlighted after the user moved up to it.](../screenshots/themes/theme-page-preview.webp)

![All 38 themes](../screenshots/themes/all.webp)
"""
# The theme page itself: Matinee, and the preview's server page in Sandstone.
THEME_PAGE = (("32/01-Dcord-settings-theme.png", "theme-page.webp"), ("12/01-Dcord-settings-theme-server.png", "theme-page-preview.webp"))
GROUPS = {
    "Dcord": "This group has the default theme, Dcord, and 10 themes made for Dcord.",
    "Solid": "These 4 themes each have one flat page colour.",
    "Colour blends": "These 23 themes have a page with a soft gradient.",
}


def grid(pictures, columns, w, gap):
    h, rows = w * 9 // 16, -(-len(pictures) // columns)
    out = Image.new("RGB", (columns * (w + gap) - gap, rows * (h + gap) - gap), (24, 25, 28))
    for i, path in enumerate(pictures):
        with Image.open(path) as im:
            out.paste(im.convert("RGB").resize((w, h), Image.LANCZOS), (i % columns * (w + gap), i // columns * (h + gap)))
    return out


def slug_of(theme):
    return theme["file"].removesuffix(".tokens.json")


def write_page(everything):
    text, group = [INTRO], None
    for t in everything:
        with open(os.path.join(themes.DIR, t["file"]), encoding="utf-8") as f:
            about = json.load(f)["$description"]
        if t["group"] != group:
            group = t["group"]
            text.append("## %s\n\n%s\n" % (group, GROUPS[group]))
        text.append("### %s\n\n%s\n\n![%s: Home, servers, a chat, a voice room, Settings and the overlay](../screenshots/themes/%s.webp)\n" % (
            t["name"], about, t["name"], slug_of(t)))
    os.makedirs(os.path.join(GUIDE, "themes"), exist_ok=True)
    with open(os.path.join(GUIDE, "themes", "index.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(text))


def main(pages, overlay):
    everything = themes.load_all()
    out = os.path.join(GUIDE, "screenshots", "themes")
    os.makedirs(out, exist_ok=True)
    for t in everything:
        shots = [os.path.join(pages, str(t["id"]), p + ".png") for p in PAGES] + [os.path.join(overlay, "%d.png" % t["id"])]
        grid(shots, 2, 800, 8).save(os.path.join(out, slug_of(t) + ".webp"), quality=80, method=6)
    for shot, name in THEME_PAGE:
        grid([os.path.join(pages, shot)], 1, 1600, 0).save(os.path.join(out, name), quality=82, method=6)
    grid([os.path.join(pages, str(t["id"]), PAGES[1] + ".png") for t in everything], 6, 400, 6).save(
        os.path.join(out, "all.webp"), quality=80, method=6)
    write_page(everything)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
