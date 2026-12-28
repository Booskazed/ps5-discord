#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build homebrew_catalog.json from the community ps5-homebrew-catalog, as Dcord does itself.

Existing entries are preserved so customDetails and custom iconUrl/pageUrl
overrides are never overwritten unless --overwrite is passed.

Usage:
    python3 tools/update-homebrew-metadata.py
    python3 tools/update-homebrew-metadata.py -i existing.json -o homebrew_catalog.json
    python3 tools/update-homebrew-metadata.py --local-catalog /path/to/ps5-homebrew-catalog
"""

import argparse
import io
import json
import os
import re
import sys
import tarfile
import urllib.request
import zlib
from pathlib import Path

CATALOG_TARBALL = "https://codeload.github.com/darkxex/ps5-homebrew-catalog/tar.gz/refs/heads/main"
TITLE_ID_RE = re.compile(r"^[A-Z]{4}[0-9]{5}$")
# The limits of src/playing.c: HOMEBREW_DB_MAX, _TAR_MAX, _DECOMP_MAX, _APP_MAX.
MAX_BYTES = 256 * 1024
MAX_DOWNLOAD = 16 * 1024 * 1024
MAX_UNPACKED = 64 * 1024 * 1024
MAX_APP = 16 * 1024
MAX_URL = 400  # merge_catalog_app takes shorter ones only


def parse_app(raw: bytes, name: str):
    try:
        if len(raw) > MAX_APP:
            raise ValueError(f"larger than {MAX_APP} bytes")
        return json.loads(raw.decode("utf-8"))
    except (ValueError, RecursionError) as exc:  # one bad entry does not stop the others
        print(f"warning: {name} skipped: {exc}", file=sys.stderr)
        return None


def usable(url) -> bool:
    try:
        return isinstance(url, str) and url.startswith("https://") and len(url.encode()) < MAX_URL
    except UnicodeEncodeError:  # half a surrogate pair
        return False


def iter_remote_apps(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": "dcord-homebrew-metadata/1"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = resp.read(MAX_DOWNLOAD + 1)
    if len(data) > MAX_DOWNLOAD:
        raise SystemExit(f"error: the catalog download is larger than {MAX_DOWNLOAD} bytes")
    unpack = zlib.decompressobj(16 + zlib.MAX_WBITS)
    try:
        tar = unpack.decompress(data, MAX_UNPACKED + 1)
    except zlib.error as exc:
        raise SystemExit(f"error: the catalog download is damaged: {exc}")
    if len(tar) > MAX_UNPACKED:
        raise SystemExit(f"error: the unpacked catalog is larger than {MAX_UNPACKED} bytes")
    if not unpack.eof or not tar.endswith(b"\0" * 1024):
        raise SystemExit("error: the catalog download is incomplete")
    try:
        with tarfile.open(fileobj=io.BytesIO(tar), mode="r:") as tf:
            for member in tf:
                parts = member.name.split("/")
                if member.isfile() and len(parts) == 3 and parts[1] == "apps" and parts[2].endswith(".json"):
                    yield parse_app(tf.extractfile(member).read(MAX_APP + 1), member.name)
    except tarfile.TarError as exc:
        raise SystemExit(f"error: the catalog download is damaged: {exc}")


def iter_local_apps(catalog_dir: Path):
    apps_dir = catalog_dir / "apps"
    if not apps_dir.is_dir():
        raise SystemExit(f"error: {apps_dir} does not exist")
    for path in sorted(apps_dir.glob("*.json")):
        with path.open("rb") as f:
            yield parse_app(f.read(MAX_APP + 1), path.name)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-i", "--input", type=Path, help="existing file to merge into")
    parser.add_argument("-o", "--output", type=Path, default=Path("homebrew_catalog.json"), help="output JSON path")
    parser.add_argument("--local-catalog", type=Path, help="path to a local clone of ps5-homebrew-catalog")
    parser.add_argument("--catalog-url", default=CATALOG_TARBALL, help="tar.gz URL for ps5-homebrew-catalog")
    parser.add_argument("--overwrite", action="store_true", help="replace iconUrl/pageUrl on existing entries")
    parser.add_argument("--compact", action="store_true", help="write compact JSON to stay under 256 KiB")
    args = parser.parse_args()

    existing_path = args.input or (args.output if args.output.is_file() else None)
    metadata = {}
    if existing_path:
        try:
            loaded = json.loads(existing_path.read_text(encoding="utf-8"))
        except ValueError as exc:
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
        if not isinstance(title_id, str) or not TITLE_ID_RE.fullmatch(title_id):
            continue
        if not usable(icon_url):
            continue

        if not isinstance(metadata.get(title_id, {}), dict):
            raise SystemExit(f"error: {title_id} in {existing_path} must be a JSON object")
        if title_id not in metadata:
            entry = {"iconUrl": icon_url}
            if usable(page_url):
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
            if usable(page_url):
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

    # Whole or not at all: the old file stays until the new one is complete.
    part = args.output.with_name(args.output.name + ".tmp")
    try:
        part.write_bytes(rendered.encode("utf-8"))
        os.replace(part, args.output)
    finally:
        part.unlink(missing_ok=True)
    print(f"wrote {len(ordered)} entries ({added} added, {updated} updated, {size} bytes) to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
