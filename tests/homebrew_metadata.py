#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""tools/update-homebrew-metadata.py: the same limits as the console, and never half a file."""

import gzip
import importlib.util
import io
import json
import sys
import tarfile
import tempfile
from pathlib import Path
from unittest import mock

path = Path(__file__).resolve().parent.parent / "tools" / "update-homebrew-metadata.py"
spec = importlib.util.spec_from_file_location("homebrew_metadata_tool", path)
tool = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(tool)


def packed(apps):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w") as tf:
        for name, body in apps.items():
            info = tarfile.TarInfo(f"catalog-main/apps/{name}.json")
            info.size = len(body)
            tf.addfile(info, io.BytesIO(body))
    return out.getvalue()


def app(title):
    return json.dumps({"titleid": title, "icon_url": f"https://x/{title}.png"}).encode()


def run(folder, data, *args):
    """The tool's exit code (or its error text) for a download of data."""
    with mock.patch.object(tool.urllib.request, "urlopen", lambda *a, **k: io.BytesIO(data)), \
            mock.patch.object(sys, "argv", ["tool", "-o", str(folder / "out.json"), *args]):
        try:
            return tool.main()
        except SystemExit as stop:
            return str(stop.code)


with tempfile.TemporaryDirectory() as name:
    folder = Path(name)
    out = folder / "out.json"
    whole = packed({"a": app("PPSA99000"), "bad": b"{", "latin": b'"\xe9"', "big": b" " * (tool.MAX_APP + 1),
                    "deep": b"[" * tool.MAX_APP, "long": app("PPSA99003").replace(b".png", b"x" * tool.MAX_URL),
                    "half": app("PPSA99004").replace(b".png", b"\\ud800"), "b": app("PPSA99001"),
                    "line": app("PPSA99005\n")})
    # One bad entry does not stop the others.
    assert run(folder, gzip.compress(whole)) == 0
    first = out.read_text()
    assert sorted(json.loads(first)) == ["PPSA99000", "PPSA99001"]

    # Cut short, too large, or no archive: an error in words, and the old file stays.
    more = packed({"c": app("PPSA99002")})
    marked = more.rstrip(b"\0")
    assert "incomplete" in run(folder, gzip.compress(marked + b"\0" * (-len(marked) % 512)))
    assert "incomplete" in run(folder, gzip.compress(more)[:-9])
    assert "damaged" in run(folder, b"<html>")
    with mock.patch.object(tool, "MAX_DOWNLOAD", 100):
        assert "larger" in run(folder, gzip.compress(more))
    with mock.patch.object(tool, "MAX_UNPACKED", 1000):
        assert "larger" in run(folder, gzip.compress(more))
    with mock.patch.object(tool, "MAX_BYTES", 100):
        assert run(folder, gzip.compress(more)) == 1
    assert out.read_text() == first

    # A write that fails half way leaves the old file, and nothing beside it.
    def half(self, data):
        with self.open("wb") as f:
            f.write(data[:10])
        raise OSError("disk full")

    with mock.patch.object(tool.Path, "write_bytes", half):
        try:
            run(folder, gzip.compress(more))
            raise AssertionError("no error")
        except OSError:
            pass
    assert out.read_text() == first and [p.name for p in folder.iterdir()] == ["out.json"]

    # The user's changes are kept, and a file that is no metadata is refused as it is.
    out.write_text('{"PPSA99000": {"iconUrl": "https://mine/x.png", "customDetails": "Mine"}}')
    assert run(folder, gzip.compress(whole)) == 0
    kept = json.loads(out.read_text())
    assert kept["PPSA99000"]["iconUrl"] == "https://mine/x.png" and len(kept) == 2
    out.write_text('{"PPSA99000": "x"}')
    assert "must be a JSON object" in run(folder, gzip.compress(whole))
    assert out.read_text() == '{"PPSA99000": "x"}'
print("homebrew metadata tool: ok")
