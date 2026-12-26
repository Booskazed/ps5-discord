#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Turns the translations (po/*.po, gettext format) into the tables Dcord is built with.

  gen.py            write the tables
  gen.py --update   first add new English texts to every .po (empty) and drop unused ones
  gen.py --check    change nothing; fail when a text is untranslated, a placeholder is wrong
                    or a generated file is out of date (CI runs this)

A new language: add a line to LANGUAGES (at the end: the numbers are saved in users'
settings), run --update, translate po/<code>.po, run gen.py."""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))

# code, own name, the console's language numbers, plural forms, plural rule (gettext syntax).
# Only languages the baked fonts draw (tools/bake-fonts.sh, `european`).
SLAVIC = "n%10>=2 && n%10<=4 && (n%100<12 || n%100>14) ? 1 : 2"
LANGUAGES = [
    ("es", "Español", (3, 20), 2, "n != 1"),
    ("fr", "Français", (2, 22), 2, "n > 1"),
    ("de", "Deutsch", (4,), 2, "n != 1"),
    ("it", "Italiano", (5,), 2, "n != 1"),
    ("pt_BR", "Português (Brasil)", (17, 7), 2, "n > 1"),
    ("pl", "Polski", (16,), 3, "n == 1 ? 0 : " + SLAVIC),
    ("ru", "Русский", (8,), 3, "n%10==1 && n%100!=11 ? 0 : " + SLAVIC),
    ("tr", "Türkçe", (19,), 2, "n > 1"),
]
LIT = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return f.read()


def unescape(s):
    """A C string body as text."""
    out = bytearray()
    i = 0
    while i < len(s):
        if s[i] != "\\":
            out += s[i].encode()
            i += 1
        elif s[i + 1] == "x":
            digits = re.match(r"[0-9a-fA-F]+", s[i + 2:]).group(0)
            out.append(int(digits, 16))
            i += 2 + len(digits)
        elif s[i + 1] == "u":  # panel.js
            out += chr(int(s[i + 2:i + 6], 16)).encode()
            i += 6
        else:
            out += {"n": "\n", "t": "\t", "r": "\r"}.get(s[i + 1], s[i + 1]).encode()
            i += 2
    return out.decode(errors="replace")  # core sources also hold raw bytes


def c_literal(text):
    out = []
    for ch in text:
        if ch in '"\\':
            out.append("\\" + ch)
        elif ch == "\n":
            out.append("\\n")
        elif 0x20 <= ord(ch) < 0x80:
            out.append(ch)
        else:  # ASCII files; "" ends a hex escape before a following hex digit
            out.append("".join("\\x%02X" % b for b in ch.encode()) + '""')
    return re.sub(r'""$', "", '"' + "".join(out)) + '"' if out else '""'


def strip_comments(src):
    return re.sub(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|//[^\n]*|/\*.*?\*/',
                  lambda m: m.group(0) if m.group(0)[0] in "\"'" else " ", src, flags=re.S)


def joined(src):
    """Adjacent literals as one text each, in order."""
    out = []
    for m in re.finditer(r'%s(?:\s*%s)*' % (LIT.pattern, LIT.pattern), src):
        out.append("".join(unescape(x) for x in LIT.findall(m.group(0))))
    return out


def calls(src, names):
    """(name, argument source) of each marker call."""
    for m in re.finditer(r"(?<![\w.])(?<!::)(%s)\(" % "|".join(names), src):
        depth, i = 1, m.end()
        while depth and i < len(src):
            if src[i] == '"':
                i = LIT.match(src, i).end()
                continue
            depth += {"(": 1, ")": -1}.get(src[i], 0)
            i += 1
        yield m.group(1), src[m.end():i - 1]


def source_texts():
    """Every text that needs translating: {(context, one): many or None}."""
    found = {}

    def scan(path, names, context):
        for name, args in calls(strip_comments(read(path)), names):
            texts = [t for t in joined(re.sub(r"[=!]=\s*" + LIT.pattern, "", args)) if re.search(r"[^\W\d_]", t)]
            if name == "Tn":
                found[context, texts[0]] = texts[1]
            else:
                for t in texts[:1] if name == "Tf" and "TN(" not in args else texts:
                    found.setdefault((context, t), None)

    for folder, _, files in sorted(os.walk(os.path.join(ROOT, "app/src"))):
        for name in sorted(files):
            if name.endswith((".cpp", ".hpp")) and not name.startswith("i18n"):
                scan(os.path.relpath(os.path.join(folder, name), ROOT), ("T", "TN", "Tf", "Tn"), "")
    for path in ("overlay/src/app/discord_app.inc", "overlay/src/app/overlay_buttons.hpp"):
        scan(path, ("tr", "TN"), "overlay")
    for text in help_texts():
        found.setdefault(("", text), None)
    # The Control Center menu shares the overlay's and the app's translations; only the rest is its own.
    for text, many in menu_texts().items():
        if ("overlay", text) not in found and found.get(("", text), "none") != many:
            found["menu", text] = many
    for text in ("Mute", "Unmute", "Deafen", "Undeafen"): # its narrowest buttons
        found["menu", text] = None
    for text in model_texts():
        found.setdefault(("overlay", text), None)
    core = " ".join(strip_comments(read(os.path.join("src", f))) for f in sorted(os.listdir(os.path.join(ROOT, "src")))
                    if f.endswith(".c")) + strip_comments(read("src/bt/headset.cpp"))
    core = core.replace("CONSOLE_DUMMY_NAME", re.search(r'CONSOLE_DUMMY_NAME ("[^"]*")', read("src/console_user.h")).group(1))
    known = set(joined(core))
    for text in core_messages():
        if text not in known:
            sys.exit("core_messages.txt: no longer in src/: %r" % text)
        found.setdefault(("", text), None)
    return found


def core_messages():
    return [t for t in read("app/tools/i18n/core_messages.txt").splitlines() if t and not t.startswith("#")]


def menu_texts():
    """The texts of control-center/scripts/panel.js: {one: many or None}."""
    source = read("control-center/scripts/panel.js")
    found = {}
    for name, args in calls(re.sub(r"(?<!:)//[^\n]*", " ", source), ("tr", "TN", "Tf", "Tn")):
        texts = [t for t in joined(re.sub(r"[=!]=\s*" + LIT.pattern, "", args)) if re.search(r"[^\W\d_]", t)]
        if name == "Tn":
            if texts:  # not Tn's own definition
                found[texts[0]] = texts[1]
        else:
            for t in texts[:1] if name == "Tf" else texts:
                found.setdefault(t, None)
    status = re.search(r'title: ("Status").*?labels: \[(.*?)\], help: (".*?") \} // gen\.py: menu', source)
    for group in status.groups():
        for t in joined(group.replace(", ", ",")):
            found.setdefault(t, None)
    return found


def model_texts():
    """Titles, groups and choices of src/settings_model.h, less those that are only numbers and units."""
    source = strip_comments(read("src/settings_model.h"))
    texts = re.findall(r'SETTING\(\w+,\s*\w+,\s*"([^"]+)"', source) + re.findall(r'SPECIAL\(\w+,\s*"\w+",\s*"([^"]+)"', source)
    for names in re.findall(r"\*const \w+\[\] = \{(.*?)\};", source, re.S):
        texts += joined(names)
    return [text for text in texts if not re.search(r"\d", text)]


def help_texts():
    """Titles and texts of src/settings_help.h; the app and the overlay both show them."""
    body = strip_comments(read("src/settings_help.h")).split("kSettingHelp[]", 1)[1].split("};", 1)[0]
    texts = []
    for entry in re.findall(r"\{(\s*\".*?)\}\s*,", body, re.S):
        texts += joined(entry)[1:]
    return texts


# ---- .po files ---------------------------------------------------------------------------

def po_path(code):
    return "app/tools/i18n/po/%s.po" % code


def load_po(code, texts=None):
    """{(context, msgid): [forms]}; with texts, without those whose English plural changed since."""
    out, fields, key, seen = {}, {}, None, set()

    def done():
        entry = fields.get("msgctxt", ""), fields.get("msgid")
        if entry[1] and entry in seen:
            sys.exit("%s: two entries for %r" % (po_path(code), entry[1]))
        seen.add(entry)
        if "msgstr" in fields and any(k.startswith("msgstr[") for k in fields):
            sys.exit("%s: msgstr with and without a number for %r" % (po_path(code), entry[1]))
        now = (texts or {}).get((fields.get("msgctxt", ""), fields.get("msgid")))
        if fields.get("msgid") and (now is None or fields.get("msgid_plural") == now):
            count = max([int(k[7:-1] or 0) if "[" in k else 0 for k in fields if k.startswith("msgstr")] or [0]) + 1
            forms = [fields.get("msgstr[%d]" % k, fields.get("msgstr", "") if count == 1 else "") for k in range(count)]
            out[fields.get("msgctxt", ""), fields["msgid"]] = forms
        fields.clear()

    if not os.path.exists(os.path.join(ROOT, po_path(code))):
        return out
    for line in read(po_path(code)).splitlines() + [""]:
        line = line.strip()
        if not line:
            done()
        elif line.startswith("#,") and "fuzzy" in line:
            sys.exit("%s: an entry is marked fuzzy: check its translation, then remove the mark" % po_path(code))
        elif line.startswith("#"):
            continue
        else:
            m = re.match(r"(msgctxt|msgid_plural|msgid|msgstr(?:\[\d\])?)\s+(.*)", line)
            if m:
                key, line = m.groups()
                if key in fields:
                    sys.exit("%s: %s twice for %r" % (po_path(code), key, fields.get("msgid")))
                fields[key] = ""
            fields[key] += unescape(LIT.match(line).group(1))
    return out


def save_po(language, texts, old):
    code, name, _, forms, rule = language

    def q(text):
        return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'

    lines = ["# Dcord in %s." % name,
             "# Texts with the context \"overlay\" sit in narrow boxes: keep them about as long as the English.",
             'msgid ""', 'msgstr ""', '"Language: %s\\n"' % code, '"MIME-Version: 1.0\\n"',
             '"Content-Type: text/plain; charset=UTF-8\\n"', '"Content-Transfer-Encoding: 8bit\\n"',
             '"Plural-Forms: nplurals=%d; plural=(%s);\\n"' % (forms, rule), ""]
    for (context, one), many in sorted(texts.items()):
        was = old.get((context, one), [])
        if context:
            lines.append("msgctxt " + q(context))
        lines.append("msgid " + q(one))
        if many is None:
            lines.append("msgstr " + q(was[0] if was else ""))
        else:
            lines.append("msgid_plural " + q(many))
            for k in range(forms):
                lines.append("msgstr[%d] %s" % (k, q(was[k] if k < len(was) else "")))
        lines.append("")
    path = os.path.join(ROOT, po_path(code))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


# ---- checks ------------------------------------------------------------------------------

def slots(text):
    """Placeholders in order-free form; printf conversions in their order, with every percent sign."""
    printf = re.findall(r"%[-+#0-9.]*(?:hh|ll|[hlLjzt])?[a-zA-Z%]", text)
    return sorted(re.findall(r"\{\d\}", text)), printf, text.count("%") if printf else 0


def form_problems(language, one, many, forms):
    """What is wrong with one text's translation."""
    if len(forms) != (1 if many is None else language[3]) or not all(forms):
        return ["untranslated: %r" % one]
    out = []
    for text in forms:
        if slots(text) != slots(one):
            out.append("placeholders differ: %r -> %r" % (one, text))
        if (text[:1] == " ", text[-1:] == " ") != (one[:1] == " ", one[-1:] == " "):
            out.append("outer spaces differ: %r -> %r" % (one, text))
        bad = sorted({c for c in text if ord(c) >= 0x80 and not drawable(c) and c not in one})
        if bad:
            out.append("the app's font has no %s: %r" % (bad, text))
    return out


def problems(texts, tables):
    """What is wrong with the translations, one line each."""
    return ["%s: %s" % (language[0], problem) for language in LANGUAGES for (context, one), many in texts.items()
            for problem in form_problems(language, one, many, tables[language[0]].get((context, one), []))]


def drawable(c):
    """In the baked `european` set (tools/font-baker/bake_font.cpp)."""
    n = ord(c)
    return (0xA1 <= n <= 0x17F or 0x386 <= n <= 0x3CE or 0x410 <= n <= 0x44F
            or n in (0x401, 0x451, 0x2018, 0x2019, 0x201C, 0x201D, 0x201E, 0x20AC, 0x2122, 0x2013, 0x2014, 0x2022, 0x2026))


# ---- generated files ---------------------------------------------------------------------

BANNER = "// Generated by app/tools/i18n/gen.py from app/tools/i18n/po: edit those, not this file.\n" \
         "// SPDX-License-Identifier: AGPL-3.0-or-later\n"


def rows(texts, tables, context):
    """(key, [translation per language]) with one row per plural form."""
    for (ctx, one), many in sorted(texts.items()):
        if ctx != context:
            continue
        if many is None:
            yield one, [(tables[lang[0]].get((ctx, one)) or [""])[0] for lang in LANGUAGES]
        else:
            for k in range(max(lang[3] for lang in LANGUAGES)):
                forms = [tables[lang[0]].get((ctx, one)) or [] for lang in LANGUAGES]
                yield one + "\x01%d" % k, [f[k] if k < len(f) else "" for f in forms]


def entry(key, translations):
    return "{%s,{%s}}," % (c_literal(key), ",".join(c_literal(t) if t else "nullptr" for t in translations))


def generated(texts, tables):
    count = len(LANGUAGES)
    header = "// ps5-discord - The languages Dcord speaks, for the core, the app and the overlay.\n" + BANNER
    header += "#pragma once\n\n// The \"language\" setting's values. Saved in users' settings: never renumber.\n"
    header += "enum {\n    LANGUAGE_AUTOMATIC = 0, // follow the console\n    LANGUAGE_ENGLISH = 1,\n"
    header += "    LANGUAGE_FIRST_TRANSLATED = 2,\n    LANGUAGE_COUNT = %d\n};\n\n" % (count + 2)
    header += "// Each language in its own words, by value from LANGUAGE_ENGLISH on.\n"
    header += "#define LANGUAGE_NAMES %s\n\n" % ", ".join('"%s"' % n for n in ["English"] + [l[1] for l in LANGUAGES])
    header += "// The console's system language (sceSystemServiceParamGetInt 1) as one of ours; English when\n"
    header += "// Dcord does not speak it.\nstatic inline int language_of_console(int sce)\n{\n    switch (sce) {\n"
    for i, lang in enumerate(LANGUAGES):
        header += "    %s return %d; // %s\n" % (" ".join("case %d:" % n for n in lang[2]), i + 2, lang[0])
    header += "    default: return LANGUAGE_ENGLISH;\n    }\n}\n"

    app = BANNER + '#include "core/i18n_tables.hpp"\n\nnamespace hui::i18n\n{\n\nconst Entry kEntries[] = {\n'
    app += "".join("    %s\n" % entry(k, t) for k, t in rows(texts, tables, ""))
    app += "};\nconst std::size_t kEntryCount = sizeof kEntries / sizeof *kEntries;\n\n"
    app += "int plural_form(int language, unsigned long long n)\n{\n    switch (language)\n    {\n"
    for i, lang in enumerate(LANGUAGES):
        app += "    case %d: return %s; // %s\n" % (i + 2, lang[4], lang[0])
    app += "    default: return n != 1;\n    }\n}\n\n} // namespace hui::i18n\n"
    tables_h = BANNER + "#pragma once\n#include <cstddef>\n\nnamespace hui::i18n\n{\n\nstruct Entry\n{\n    const char *english;\n"
    tables_h += "    const char *text[%d]; // by language - LANGUAGE_FIRST_TRANSLATED; nullptr: English\n};\n" % count
    tables_h += "extern const Entry kEntries[];\nextern const std::size_t kEntryCount;\n"
    tables_h += "int plural_form(int language, unsigned long long n);\n\n} // namespace hui::i18n\n"

    # The overlay runs inside ShellUI: a plain table, no allocation. Its own short words win over
    # the shared settings help.
    overlay = dict(rows(texts, tables, "overlay"))
    shared = dict(rows(texts, tables, ""))
    for text in help_texts():
        overlay.setdefault(text, shared[text])
    inc = BANNER + "struct TrEntry { const char* english; const char* text[%d]; };\n" % count
    inc += "constexpr TrEntry kTranslations[]={\n" + "".join("    %s\n" % entry(k, t) for k, t in overlay.items()) + "};\n"

    # What the core sends the Control Center menu, a JSON object for each language.
    menu = BANNER + "static const char *const kMenuWords[%d] = {\n" % count
    shown = dict.fromkeys(list(menu_texts()) + model_texts() + help_texts())
    shown.update(dict.fromkeys(one for (ctx, one), many in texts.items() if ctx == "" and one in core_messages()))
    rows_of_settings = set(model_texts())
    for lang in LANGUAGES:
        words = {}
        for one in shown:
            # The app's full words where there is room, the overlay's short ones in the rows of settings.
            order = ("menu", "overlay", "") if one in rows_of_settings else ("menu", "", "overlay")
            context = next(c for c in order if (c, one) in texts)
            forms = tables[lang[0]].get((context, one)) or [""]
            if all(forms) and forms != [one]:
                words[one] = forms if texts[context, one] else forms[0]
        # Pieces: compilers need not take a literal over 4095 bytes.
        body = json.dumps(words, separators=(",", ":"))
        menu += "    // %s\n%s,\n" % (lang[0], "\n".join("    " + c_literal(body[i:i + 100]) for i in range(0, len(body), 100)))
    menu += "};\n"
    return {"src/menu_words.inc": menu, "src/languages.h": header, "app/src/core/i18n_tables.cpp": app,
            "app/src/core/i18n_tables.hpp": tables_h, "overlay/src/app/i18n_tables.inc": inc}


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    if mode not in ("", "--update", "--check"):
        sys.exit(__doc__)
    texts = source_texts()
    tables = {lang[0]: load_po(lang[0], texts) for lang in LANGUAGES}
    if mode == "--update":
        for lang in LANGUAGES:
            save_po(lang, texts, tables[lang[0]])
        tables = {lang[0]: load_po(lang[0]) for lang in LANGUAGES}
    bad = problems(texts, tables)
    for lang in LANGUAGES:
        bad += ["%s: not used any more: %r" % (lang[0], one) for ctx, one in tables[lang[0]] if (ctx, one) not in texts]
    for path, content in generated(texts, tables).items():
        full = os.path.join(ROOT, path)
        if mode != "--check":
            with open(full, "w", encoding="utf-8") as f:
                f.write(content)
        elif not os.path.exists(full) or read(path) != content:
            bad.append("%s is out of date: run app/tools/i18n/gen.py" % path)
    print("\n".join(bad[:40] + (["... and %d more" % (len(bad) - 40)] if len(bad) > 40 else [])))
    print("%d texts, %d languages, %d problems" % (len(texts), len(LANGUAGES), len(bad)))
    if mode == "--check" and bad:
        sys.exit(1)


if __name__ == "__main__":
    main()
