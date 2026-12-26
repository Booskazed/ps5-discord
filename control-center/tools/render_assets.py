#!/usr/bin/env python3
"""Render the panel PNGs (glyphs, dock icon, badges) from the browser mockup.

Dev-time only; the PNGs in assets/ are committed. MOCKUP is the mockup's index.html. Set CHROMIUM if Playwright's
own browser is missing.
"""
import os
from pathlib import Path
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "assets"
WHITE, RED, GREEN = "#f8f9ff", "#ff8585", "#5ce698"
GLYPHS = {n: (n, WHITE) for n in (
    "back next mic muted headset deaf live chat settings speaker hash bell off send").split()}
GLYPHS |= {"leave": ("leave", RED), "speaker-off": ("speakerOff", "#ff9292"),
           "speaker-green": ("speaker", GREEN)}

# Dock icon: one solid white speech bubble on Sony's 48px icon grid (drawn at 48, 96 on a 4K output). What is
# cut out of it tells the call: the Dcord face, or a mic, slashed mic or slashed headset in a call.
def _line(d, width, color="#fff"):
    return f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{width}" stroke-linecap="round" stroke-linejoin="round"/>'


def _slashed(shape, line, width, gap):
    return (f'<mask id="slash" maskUnits="userSpaceOnUse" x="-30" y="-30" width="60" height="60"><rect x="-30" y="-30" width="60" height="60" fill="#fff"/>'
            f'{_line(line, width + 2 * gap, "#000")}</mask><g mask="url(#slash)">{shape}</g>{_line(line, width)}')


_BUBBLE = ('<path fill="#fff" d="M17.500 9.500h9C33.500 9.500 38.500 14.300 38.500 21v4.500C38.500 32.200 33.500 37 26.500 37H21.300L15.200 41.200'
           'C13.700 42.200 11.800 41.300 11.800 39.600V35.800C7.700 34 5.500 30.300 5.500 25.500V21C5.500 14.300 10.500 9.500 17.500 9.500Z"/>')
_MIC = '<rect x="-3.800" y="-10.300" width="7.600" height="12.900" rx="3.800" fill="#fff"/>' + _line("M-7.300 -1.300a7.300 7.300 0 0 0 14.600 0M0 6.300v3.300", 2.7)
_HEADSET = (_line("M-8.200 2.500v-2.300a8.200 8.200 0 0 1 16.400 0v2.300", 3.1)
            + "".join(f'<rect x="{x}" y=".9" width="6.400" height="8.500" rx="2" fill="#fff"/>' for x in (-10.5, 4.1)))
def _place(x, y, scale):  # the bubble's middle (22 23.25) goes to x y
    return f"translate({x} {y}) scale({scale}) translate(-22 -23.250)"


_INNER = {  # shape, where it sits in the bubble, and where that sits in the icon
    "": ('<g fill="#fff"><rect x="14.400" y="17" width="4.700" height="8" rx="2.350"/><rect x="24.900" y="17" width="4.700" height="8" rx="2.350"/></g>'
         + _line("M15.800 29.200q6.200 4.300 12.400 0", 2.9), "0 0", _place(22.3, 25.3, .95)),
    "mic": (_MIC, "21.8 23.3", _place(22.3, 25.3, .95)),
    "muted": (_slashed(_MIC, "M-8.900 -8.900L8.900 8.900", 2.5, 1.7), "21.8 23.3", _place(22.3, 25.3, .95)),
    "deaf": (_slashed(_HEADSET, "M-8.500 -8.500L1.500 9.500", 2.6, 1.6), "22 22.6", _place(22.4, 25.4, .95)),  # steeper than the mic's, so the two differ
}


def dock(voice):
    shape, at, place = _INNER[voice]
    return (f'<svg viewBox="0 0 48 48" style="stroke:none">'
            f'<mask id="holes" maskUnits="userSpaceOnUse" x="0" y="0" width="48" height="48"><rect width="48" height="48" fill="#fff"/>'
            f'<g transform="{place}"><g transform="translate({at})" style="filter:brightness(0)">{shape}</g></g></mask>'
            f'<g mask="url(#holes)"><g transform="{_place(23, 24.75, 1)}">{_BUBBLE}</g></g></svg>')


# Discord's own status shapes: unit-square masks, black parts are cut out.
STATUS = {
    "online": ("#23a55a", ""),
    "idle": ("#f0b232", '<circle cx=".25" cy=".25" r=".375"/>'),
    "dnd": ("#f23f43", '<rect x=".125" y=".375" width=".75" height=".25" rx=".125"/>'),
    "offline": ("#80848e", '<circle cx=".5" cy=".5" r=".25"/>'),
}


def status_svg(color, cut):
    return (f'<svg viewBox="0 0 1 1" style="width:48px;height:48px;display:block;stroke:none"><mask id="s" maskUnits="userSpaceOnUse" x="0" y="0" width="1" height="1">'
            f'<circle cx=".5" cy=".5" r=".5" fill="#fff"/><g fill="#000">{cut}</g></mask><rect width="1" height="1" fill="{color}" mask="url(#s)"/></svg>')


# Live: a broadcast mark, on the 16 grid.
LIVE = ('<svg viewBox="0 0 16 16" style="stroke:none"><circle cx="8" cy="8" r="8" fill="#f23f43"/><circle cx="8" cy="8" r="2" fill="#fff"/>'
        + _line("M4.300 4.300a5.200 5.200 0 0 0 0 7.400M11.700 4.300a5.200 5.200 0 0 1 0 7.400", 2) + "</svg>")


with sync_playwright() as p:
    browser = p.chromium.launch(executable_path=os.environ.get("CHROMIUM"))
    page = browser.new_page(viewport=dict(width=1280, height=720), device_scale_factor=2, reduced_motion="reduce")
    page.goto(Path(os.environ["MOCKUP"]).resolve().as_uri())
    page.add_style_tag(content="html,body{background:transparent!important;min-height:0}"
                       "#x{display:inline-block;position:absolute;left:0;top:0}#x svg{display:block}")

    def save(name, html, color=WHITE):
        page.evaluate("([h,c])=>{document.body.innerHTML='<div id=x>'+h+'</div>';x.style.color=c;const v=x.firstElementChild.style;v.width=v.height='48px'}", [html, color])
        page.wait_for_timeout(40)
        page.locator("#x").screenshot(path=str(OUT / f"{name}.png"), omit_background=True)

    for name, (glyph, color) in GLYPHS.items():
        save(name, page.evaluate("n=>icon(n)", glyph), color)
    for voice in _INNER:
        save("dock" + (voice and "-" + voice), dock(voice))
    save("status-live", LIVE)
    for name, shape in STATUS.items():
        save("status-" + name, status_svg(*shape))
    for name, color in {"rooms": WHITE, "rooms-green": GREEN}.items():
        bars = "".join(f'<path d="M{x} {12-n}v{2*n}"/>' for x, n in ((3, 1.5), (7.5, 5), (12, 8.5), (16.5, 5), (21, 1.5)))
        save(name, f'<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">{bars}</svg>', color)
    browser.close()
