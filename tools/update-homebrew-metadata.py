#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Sync homebrew_metadata.json from the community ps5-homebrew-catalog.

Existing entries are preserved so customDetails and custom iconUrl/pageUrl
overrides are never overwritten unless --overwrite is passed.

Usage:
    python3 tools/update-homebrew-metadata.py
    python3 tools/update-homebrew-metadata.py -i existing.json -o homebrew_metadata.json
    python3 tools/update-homebrew-metadata.py --local-catalog /path/to/ps5-homebrew-catalog
"""

import argparse
import io
import json
import re
import sys
import tarfile
import urllib.request
from pathlib import Path

CATALOG_TARBALL = "https://codeload.github.com/darkxex/ps5-homebrew-catalog/tar.gz/refs/heads/main"
TITLE_ID_RE = re.compile(r"^[A-Z]{4}[0-9]{5}$")
MAX_BYTES = 256 * 1024  # HOMEBREW_DB_MAX in src/playing.c


def iter_remote_apps(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": "dcord-homebrew-metadata/1"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = resp.read()
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tf:
        for member in tf.getmembers():
            parts = member.name.split("/")
            if member.isfile() and len(parts) == 3 and parts[1] == "apps" and parts[2].endswith(".json"):
                f = tf.extractfile(member)
                if f is not None:
                    yield json.loads(f.read().decode("utf-8"))


def iter_local_apps(catalog_dir: Path):
    apps_dir = catalog_dir / "apps"
    if not apps_dir.is_dir():
        raise SystemExit(f"error: {apps_dir} does not exist")
    for path in sorted(apps_dir.glob("*.json")):
        yield json.loads(path.read_text(encoding="utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-i", "--input", type=Path, help="existing homebrew_metadata.json to merge into")
    parser.add_argument("-o", "--output", type=Path, default=Path("app/assets/homebrew_metadata.json"), help="output JSON path")
    parser.add_argument("--local-catalog", type=Path, help="path to a local clone of ps5-homebrew-catalog")
    parser.add_argument("--catalog-url", default=CATALOG_TARBALL, help="tar.gz URL for ps5-homebrew-catalog")
    parser.add_argument("--overwrite", action="store_true", help="replace iconUrl/pageUrl on existing entries")
    parser.add_argument("--compact", action="store_true", help="write compact JSON to stay under 256 KiB")
    args = parser.parse_args()

    existing_path = args.input or (args.output if args.output.is_file() else None)
    metadata = {}
    if existing_path:
        raw = existing_path.read_text(encoding="utf-8")
        try:
            loaded = json.loads(raw)
        except json.JSONDecodeError as exc:
            raise SystemExit(f"error: {existing_path} is not valid JSON (no trailing commas allowed): {exc}")
        if not isinstance(loaded, dict):
            raise SystemExit(f"error: {existing_path} must contain a top-level JSON object")
        metadata = loaded

    apps = iter_local_apps(args.local_catalog) if args.local_catalog else iter_remote_apps(args.catalog_url)
    added = 0
    updated = 0
    for app in apps:
        if not isinstance(app, dict):
            continue
        title_id = app.get("titleid", "")
        icon_url = app.get("icon_url", "")
        page_url = app.get("source_repo", "")
        if not isinstance(title_id, str) or not TITLE_ID_RE.match(title_id):
            continue
        if not isinstance(icon_url, str) or not icon_url.startswith("https://"):
            continue

        if title_id not in metadata:
            entry = {"iconUrl": icon_url}
            if isinstance(page_url, str) and page_url.startswith("https://"):
                entry["pageUrl"] = page_url
            metadata[title_id] = entry
            added += 1
        else:
            entry = metadata[title_id]
            changed = False
            if args.overwrite or not entry.get("iconUrl"):
                if entry.get("iconUrl") != icon_url:
                    entry["iconUrl"] = icon_url
                    changed = True
            if isinstance(page_url, str) and page_url.startswith("https://"):
                if args.overwrite or not entry.get("pageUrl"):
                    if entry.get("pageUrl") != page_url:
                        entry["pageUrl"] = page_url
                        changed = True
            if changed:
                updated += 1

    ordered = dict(sorted(metadata.items()))
    indent = None if args.compact else 2
    separators = (",", ":") if args.compact else (",", ": ")
    rendered = json.dumps(ordered, indent=indent, separators=separators, ensure_ascii=False) + "\n"
    size = len(rendered.encode("utf-8"))
    if size > MAX_BYTES:
        print(
            f"warning: output is {size} bytes, exceeding the {MAX_BYTES}-byte limit in src/playing.c. "
            "Try --compact or prune unused entries.",
            file=sys.stderr,
        )
        return 1

    args.output.write_text(rendered, encoding="utf-8")
    print(f"wrote {len(ordered)} entries ({added} added, {updated} updated, {size} bytes) to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
