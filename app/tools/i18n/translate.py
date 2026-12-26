#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Fills the untranslated texts of po/*.po with a language model, then checks them.

  translate.py [code...] [--with "command"]

The command gets the prompt as its last argument and prints JSON; the default is Google's
`agy` command line tool. Answers that break a placeholder or use a letter the fonts lack are
left out and stay English. These are machine translations: have a speaker read them."""
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys

import gen

BATCH = 60
DEFAULT = "agy --model gemini-4-neon-low --mode plan --sandbox --print-timeout 600s -p"
PROMPT = """Translate interface text of Dcord, a Discord app for the PS5, from English to %(name)s (%(code)s).
Do not use any tool or command: answer directly.
Rules:
- Natural, short interface wording, informal address, sentence case as the language uses it. Keep the final full stop, or its absence.
- Use the terms Discord and the PS5 system software use in this language: Remote Play, Rest Mode, Settings menus, the Options button and so on.
- Keep unchanged: Dcord, Discord, Nitro, PS5, PSN, Bluetooth, USB, QR, PIN, DualSense, H.264, H.265, dcord-live-dummy, file paths, numbers, and placeholders such as {0}. A placeholder may move in the sentence.
- Keep leading and trailing spaces, line breaks, and the symbols of the original.
- "Go Live" is Discord's name for streaming your game: use Discord's own word for it in this language, the same one everywhere.
- "Overlay" is Dcord's panel over the game. "Core" is Dcord's background program.
- "where":"overlay" or "menu" marks words in very narrow boxes: use the shortest natural word, no longer than the English if possible.
- "forms" is the number of plural forms wanted, for the gettext rule %(rule)s, first form first. Keep {0} in every form.
Already translated, for consistent wording: %(known)s
Answer with only a JSON array: one item per text, in order, each an array of strings with exactly "forms" items.
Texts: %(texts)s"""


def ask(command, language, items, known):
    asked = [{"text": one, **({"plural": many} if many else {}), "forms": language[3] if many else 1,
              **({"where": ctx} if ctx else {})} for (ctx, one), many in items]
    prompt = PROMPT % {"name": language[1], "code": language[0], "rule": language[4],
                       "known": json.dumps(known, ensure_ascii=False), "texts": json.dumps(asked, ensure_ascii=False)}
    try:
        run = subprocess.run(shlex.split(command) + [prompt], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=900)
    except subprocess.TimeoutExpired:
        print("%s: no answer in 15 minutes for %d texts" % (language[0], len(items)))
        return {}
    found = re.search(r"\[.*\]", run.stdout, re.S)
    try:
        try:
            answer = json.loads(found.group(0))
        except ValueError:  # one array a line instead of an array of them
            answer = [json.loads(line.rstrip(",")) for line in found.group(0).splitlines() if line.strip()]
        assert len(answer) == len(items)
    except (AttributeError, ValueError, AssertionError):
        print("%s: no usable answer for %d texts: %s" % (language[0], len(items), (run.stdout[-300:] or run.stderr[-200:]).strip()))
        return {}
    return {key: forms for (key, _), forms in zip(items, answer)}


def main():
    args = sys.argv[1:]
    command = DEFAULT
    if "--with" in args:
        at = args.index("--with")
        command = args[at + 1]
        del args[at:at + 2]
    texts = gen.source_texts()
    jobs = []
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        for language in gen.LANGUAGES:
            if args and language[0] not in args:
                continue
            table = gen.load_po(language[0], texts)
            missing = [(key, many) for key, many in sorted(texts.items()) if len(table.get(key, [])) != (1 if many is None else language[3]) or not all(table[key])]
            known = {one: table[ctx, one][0] for ctx, one in sorted(table) if table[ctx, one][0] and len(one) < 24}
            known = dict(list(known.items())[:150])
            for i in range(0, len(missing), BATCH):
                jobs.append((language, pool.submit(ask, command, language, missing[i:i + BATCH], known)))
    for language in gen.LANGUAGES:
        new = {}
        for owner, job in jobs:
            if owner is language:
                new.update(job.result())
        if not new:
            continue
        table = gen.load_po(language[0], texts)
        taken = 0
        for key, forms in new.items():
            was = table.get(key, [])
            if isinstance(forms, dict):  # some models answer {"text": ...}
                forms = forms.get("text")
            if isinstance(forms, str):
                forms = [forms]
            if isinstance(forms, list):  # a form a person wrote stays
                forms = [was[k] if k < len(was) and was[k] else form for k, form in enumerate(forms)]
            if isinstance(forms, list) and all(isinstance(f, str) and f for f in forms) and \
                    not gen.form_problems(language, key[1], texts[key], forms):
                table[key] = forms
                taken += 1
            else:
                print("%s: rejected %r -> %r" % (language[0], key[1], forms))
        gen.save_po(language, texts, table)
        print("%s: %d translated" % (language[0], taken))


if __name__ == "__main__":
    os.chdir(gen.HERE)
    main()
