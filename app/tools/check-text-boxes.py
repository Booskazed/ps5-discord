#!/usr/bin/env python3
"""Finds text that does not fit in the pictures of host-snapshots.sh.

usage: check-text-boxes.py <picture folder> [<picture folder> ...]

Reads the .boxes file beside each picture: every text and filled shape in drawing order. Reports a text that
  overlaps   another text on the same surface,
  under      is under a pill or button drawn later,
  leaves     the card, button or row it starts in,
  offscreen  the screen,
or a text of ours (from the .po files; not a name or a message) that is
  cut        with an ellipsis,
  small      drawn smaller than %d px to fit.
Exit code 1 when there is one. A list that scrolls, or a card over a page, is not one.
"""
import re
import sys
from pathlib import Path

READABLE = 18  # px on a 1080p television
SAMPLES = {"@you in #game-night"}  # English in every language: from app/src/discord/sample.cpp, long on purpose
__doc__ %= READABLE


def ours():
    found = set()
    for po in (Path(__file__).parent / "i18n" / "po").glob("*.po"):
        for text in re.findall(r'^msg(?:id|id_plural|str|str\[\d\]) "(.+)"$', po.read_text(encoding="utf-8"), re.M):
            found.add(text.replace('\\"', '"').replace("\\n", " "))
    return found


OURS = ours()
# Texts with a name or number in them. Cut they are fine when the name is long: only its first 24 letters count.
FILLED = re.compile("|".join(re.sub(r"\\\{\d\\\}", "(?:.{1,24}?)", re.escape(t))
                             for t in sorted(OURS) if re.search(r"\{\d\}", t) and re.search(r"\w{3}", re.sub(r"\{\d\}", "", t))))


def read(path):
    out = []
    for line in path.read_text(encoding="utf-8").splitlines():
        p = line.split("\t", 11)
        n = [float(v) for v in p[1:11]]
        out.append((p[0], n[0:4], n[4], n[5], n[6:10], p[11]))
    return out


def shared(a, b):
    return [max(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3])]


def inside(a, b, slack=1.0):
    return a[0] >= b[0] - slack and a[1] >= b[1] - slack and a[2] <= b[2] + slack and a[3] <= b[3] + slack


def problems(raw):
    found = [("cut" if k == "C" else "small", text, "at %.0f px" % size) for k, _, _, size, _, text in raw
             if text not in SAMPLES and (text in OURS or FILLED.fullmatch(text)) and (k == "C" or k == "S" and size < READABLE)]
    raw = [r for r in raw if r[0] in "TR"]
    # A shape is what its clip leaves of it.
    items = [(k, b if k == "T" else shared(b, c), a, size, c, text) for k, b, a, size, c, text in raw]
    texts = []
    for i, (kind, box, alpha, size, clip, text) in enumerate(items):
        if kind != "T" or alpha < 0.3 or len(text.strip()) < 2:  # one letter: a face in a row that scrolls
            continue
        screen = [0, 0, 1920, 1080]
        # Not with the card it is on: that is a row that scrolls.
        if clip == screen and (box[0] < 0 or box[2] > 1920 or box[1] < 0 or box[3] > 1080) and not any(
                k == "R" and inside([box[0], box[1], box[0], box[3]], b) and (b[0] < 0 or b[2] > 1920 or b[1] < 0 or b[3] > 1080) for k, b, _, _, _, _ in raw[:i]):
            found.append(("offscreen", text, "at %d,%d to %d,%d" % tuple(box)))
        seen = shared(box, clip)
        if seen[2] <= seen[0] or seen[3] - seen[1] < (box[3] - box[1]) * 0.6:
            continue
        # Under a pill or button drawn next over it. A card, a menu or the dimmed page first: it is meant to be hidden.
        for k, b, al, _, _, _ in items[i + 1:]:
            s = shared(seen, b)
            if k == "R" and al > 0.5 and s[2] - s[0] > 3 and s[3] - s[1] > 0.35 * size:
                if 40 <= b[3] - b[1] <= 90 and b[2] - b[0] <= 700:
                    found.append(("under", text, "a later shape at %d,%d" % (b[0], b[1])))
                break
        # Covered later by something solid: a card or a menu over it.
        if any(k == "R" and a > 0.7 and inside(seen, b) for k, b, a, _, _, _ in items[i + 1:]):
            continue
        texts.append((i, seen, size, text))
        box = seen  # what a clip cuts off does not show
        # The topmost shape under its middle line that holds one end of it, but not the other.
        y = (box[1] + box[3]) / 2
        homes = [b for k, b, al, _, c, _ in reversed(items[:i]) if k == "R" and al > 0.05 and b[3] - b[1] >= size
                 and b[2] - b[0] >= 60 and b[1] <= y <= b[3]]
        for x, other in ((box[0], box[2]), (box[2], box[0])):
            home = next((b for b in homes if b[0] <= x <= b[2]), None)
            if home and not home[0] - 1 <= other <= home[2] + 1:
                found.append(("leaves", text, "%d px past its box" % max(home[0] - other, other - home[2])))
                break
        else:  # centred, and wider than the card or button on both sides
            middle = (box[0] + box[2]) / 2
            home = next((b for b in homes if b[0] <= middle <= b[2]), None)
            if home and box[0] < home[0] - 1 and box[2] > home[2] + 1 and abs(home[0] + home[2] - box[0] - box[2]) < 4:
                found.append(("leaves", text, "%d px past its box on both sides" % (home[0] - box[0])))
    for n, (i, a, size, text) in enumerate(texts):
        for j, b, other_size, other in texts[n + 1:]:
            s = shared(a, b)
            twice = other == text and abs(a[0] - b[0]) < 4 and abs(a[1] - b[1]) < 4  # its own shadow
            if not twice and s[2] - s[0] > 3 and s[3] - s[1] > 0.35 * min(size, other_size) and \
                    not any(k == "R" and al > 0.7 and inside(s, r) for k, r, al, _, _, _ in items[i + 1:j]):
                found.append(("overlaps", text, "%d px of: %s" % (s[2] - s[0], other)))
    return found


def main(folders):
    seen = {}
    for folder in map(Path, folders):
        files = sorted(folder.glob("*.boxes"))
        if not files:
            sys.exit("no .boxes files in %s" % folder)
        for path in files:
            for kind, text, note in problems(read(path)):
                seen.setdefault((str(folder), kind, text[:60], note[:70]), []).append(path.stem)
    for (folder, kind, text, note), places in seen.items():
        print("%s  %-9s %r  %s  [%s%s]" % (folder, kind, text, note, places[0], " +%d" % (len(places) - 1) if len(places) > 1 else ""))
    print("%d problems" % len(seen))
    return 1 if seen else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]) if len(sys.argv) > 1 else __doc__)
