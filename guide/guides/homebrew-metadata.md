# Homebrew metadata

Dcord reads optional homebrew icons and detail lines from `/data/dcord/homebrew_metadata.json` on the PS5.
PS2 games launched through **PS5SX2** (`PPSA99203`) are detected automatically through its local HTTP API
(`127.0.0.1` / console LAN IP, ports `8844` and `8845`, path `/api/state`) and use cover art from
`https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/<SERIAL>.jpg`.

## Automatic updates

On startup, Dcord fetches the upstream
[`ps5-homebrew-catalog`](https://github.com/darkxex/ps5-homebrew-catalog) tarball
(`https://codeload.github.com/darkxex/ps5-homebrew-catalog/tar.gz/refs/heads/main`) in a background
thread and writes `/data/dcord/homebrew_metadata.json`:

- **First run (no local file yet):** creates `/data/dcord/homebrew_metadata.json` and sends a PS5
  notification (`Homebrew metadata installed (N apps).`).
- **Subsequent runs:** only writes the file and notifies (`Homebrew metadata updated (N new apps).`)
  when **new apps** are found upstream. Existing entries are left untouched, so your `customDetails`
  and custom `iconUrl` / `pageUrl` overrides are preserved.
- **Invalid local JSON:** if the existing file cannot be parsed (for example due to a trailing comma),
  it is replaced on the next successful sync.
- **Limits:** maximum file size is **256 KiB** (`262144` bytes); format is strict UTF-8 JSON (no
  comments and **no trailing commas**).

You can also generate a local copy offline or manually using `tools/update-homebrew-metadata.py`:

```sh
python3 tools/update-homebrew-metadata.py -i homebrew_metadata.json -o homebrew_metadata.json
```

Useful flags:

- `--local-catalog /path/to/ps5-homebrew-catalog`: read from a local clone instead of downloading.
- `--overwrite`: replace existing `iconUrl` and `pageUrl` values with the catalog's values (still keeps `customDetails`).
- `--compact`: minify output if the file approaches the 256 KiB limit.

## Updating manually

Each top-level key is the app's PlayStation title ID (for example `PPSA99000`).

| Field           | Required | Notes                                                                                                    |
| --------------- | -------- | -------------------------------------------------------------------------------------------------------- |
| `iconUrl`       | No       | Direct `https://` URL to the app icon (often `sce_sys/icon0.png` on GitHub). `http://` URLs are ignored. |
| `pageUrl`       | No       | Project page URL kept for reference.                                                                     |
| `customDetails` | No       | Optional short detail line (truncated cleanly on a UTF-8 boundary at 63 bytes).                          |

Example:

```json
{
  "PPSA99203": {
    "iconUrl": "https://raw.githubusercontent.com/Swordpdf/PS5SX2/refs/heads/main/ps5/sce_sys/icon0.png",
    "pageUrl": "https://github.com/Swordpdf/PS5SX2/"
  },
  "PPSA99000": {
    "iconUrl": "https://raw.githubusercontent.com/darkxex/ProsperoStore/refs/heads/main/sce_sys/icon0.png",
    "pageUrl": "https://github.com/darkxex/ProsperoStore",
    "customDetails": "Browsing homebrew apps"
  }
}
```

Before copying the file to `/data/dcord/homebrew_metadata.json`, validate the JSON locally:

```sh
python3 -m json.tool homebrew_metadata.json > /dev/null
```

Make sure there is no comma after the last entry's closing brace `}`.
