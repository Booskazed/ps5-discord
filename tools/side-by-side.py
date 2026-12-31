#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Fork only: turns this checkout into a test edition that runs beside an installed Dcord.

It gets its own title (PPSA99073), its own data folder (/data/dview) and its own loopback ports
(914x), so both cores can run at once and neither reads or writes the other's files. It never loads
anything into the system UI (no overlay, no Control Center menu), never updates itself, and starts
with its alerts and its game status off, because the installed Dcord already does those.

Run once, before building. `check <folder>` fails when a built file still names the installed Dcord.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TREES = ["src", "capture", "overlay", "control-center", "app/src", "app/host", "app/tools",
         "tools/vpad-probe", "tools/ds5-usb-bridge"]
KINDS = {".c", ".h", ".cpp", ".hpp", ".inc", ".js", ".mjs", ".po", ".txt", ".py", ".sh", ".mk"}
SKIP = {"nn", ".deps", "build", "dist", "node_modules"}

# Same length where the code counts characters. The old folders must not exist: Dcord moves or tidies
# what it finds there at its first start.
NAMES = [("PPSA99072", "PPSA99073"),
         ("/data/ps5-discord", "/data/ps5-dviewold"),
         ("/data/discord-overlay-poc", "/data/dview-overlay-poc"),
         ("/data/dcord", "/data/dview")]
# A generated file (src/menu_words.inc) breaks its strings anywhere, also inside a name.
BREAK = re.compile(r'"\r?\n\s*"')
SPLIT = {old: re.compile(rf"(?:{BREAK.pattern})?".join(map(re.escape, old))) for old, _ in NAMES}
PORT = re.compile(r"(?<![0-9A-Za-z_.])904([1-7])(?![0-9A-Za-z_])")

# (file, text that is there exactly once, its replacement)
EDITS = [
    ("src/overlay_launch.inc", "static int send_elf(const char *path)\n{\n",
     "static int send_elf(const char *path)\n{\n"
     "    LOG(\"side by side: %s stays out of the system UI\", path);\n    return 0;\n"),
    ("src/update.c", "void update_check(int force)\n{\n",
     "void update_check(int force)\n{\n    (void)force;\n    return; // side by side: a release would not fit this title\n"),
    ("src/main.c", '"dcord-core.elf"', '"dcwatch-core.elf"'),
    ("src/prefs.c", '{"overlay", 0, 1, 1, 1}', '{"overlay", 0, 0, 0, 0}'),
    ("src/prefs.c", '{"overlay_load_on_start", 0, 1, 1, 1}', '{"overlay_load_on_start", 0, 0, 0, 0}'),
    ("src/prefs.c", '{"control_center", 0, 1, 1, 1}', '{"control_center", 0, 0, 0, 0}'),
    ("src/prefs.c", '{"share_game", 0, 1, 1, 1}', '{"share_game", 0, 1, 0, 0}'),
]
DEFAULTS_OFF = ["notify_dm", "notify_server", "notify_system"]  # src/settings_model.h
GONE = [b"PPSA99072", b"/data/dcord", b"/data/ps5-discord", b"/data/discord-overlay-poc", b"127.0.0.1:904"]


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def convert():
    names = ports = 0
    for tree in TREES:
        for path in sorted((ROOT / tree).rglob("*")):
            rel = path.relative_to(ROOT)
            if not path.is_file() or path.suffix not in KINDS and path.name != "Makefile" or SKIP & set(rel.parts):
                continue
            try:
                text = was = read(path)
            except UnicodeDecodeError:
                continue
            for old, new in NAMES:
                names += text.count(old)
                text = text.replace(old, new)
                text, n = SPLIT[old].subn(lambda m: new + BREAK.search(m[0])[0], text)
                names += n
            text, n = PORT.subn(r"914\1", text)
            ports += n
            if text != was:
                write(path, text)
    for name, old, new in EDITS:
        text = read(ROOT / name)
        if text.count(old) != 1:
            sys.exit(f"{name}: {text.count(old)} places for {old!r}, expected 1")
        write(ROOT / name, text.replace(old, new))
    model = ROOT / "src/settings_model.h"
    text = read(model)
    for key in DEFAULTS_OFF:
        text, n = re.subn(rf"(SETTING\(ALERTS,\s+{key},\s+\"[^\"]*\",\s+[A-Z]+,\s+0, \d+,\s+)\d+", r"\g<1>0", text)
        if n != 1:
            sys.exit(f"settings_model.h: {n} rows for {key}")
    write(model, text)
    ports_h = read(ROOT / "src/watch.h") + read(ROOT / "src/voice_audio.h") + read(ROOT / "src/main.c")
    for port in range(9141, 9148):
        if str(port) not in ports_h:
            sys.exit(f"port {port} is missing")
    print(f"side by side: {names} names, {ports} ports")


def check(folder):
    bad = 0
    for path in sorted(Path(folder).rglob("*")):
        if not path.is_file() or path.suffix in {".md"} or path.name.startswith(("LICENSE", "THIRD_PARTY")):
            continue
        data = path.read_bytes()
        for name in GONE:
            for at in [m.start() for m in re.finditer(re.escape(name), data)]:
                print(f"::error::{path}: still names {name.decode()}: {data[max(0, at - 40):at + 60]!r}")
                bad += 1
    sys.exit(1 if bad else print("side by side: nothing names the installed Dcord"))


if __name__ == "__main__":
    check(sys.argv[2]) if sys.argv[1:2] == ["check"] else convert()
