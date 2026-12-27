# Homebrew metadata

Dcord reads optional homebrew icons and detail lines from `/data/dcord/homebrew_metadata.json` on the PS5.
PS2 games launched through **PS5SX2** (`PPSA99203`) are detected automatically through its local HTTP API
(`127.0.0.1` / console LAN IP, ports `8844` and `8845`, path `/api/state`) and use cover art from
`https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/<SERIAL>.jpg`.

## File location and limits

- Bundled copy in the app: `app/assets/homebrew_metadata.json` (packaged into `PPSA99072.zip` automatically).
- On startup, Dcord copies the bundled file to `/data/dcord/homebrew_metadata.json` if it does not exist yet. Existing files are kept so your manual edits are not overwritten.
- Path on the PS5: `/data/dcord/homebrew_metadata.json`.
- Maximum file size: **256 KiB** (`262144` bytes). Larger files are truncated when read and will fail JSON parsing.
- Format: strict UTF-8 JSON (no comments and **no trailing commas**).

## Updating automatically

You can update the bundled `app/assets/homebrew_metadata.json` from the community
[`ps5-homebrew-catalog`](https://github.com/darkxex/ps5-homebrew-catalog) using
`tools/update-homebrew-metadata.py` (Python 3 standard library only, no extra packages):

```sh
python3 tools/update-homebrew-metadata.py
```

The script fetches the catalog tarball in a single request, adds any newly listed homebrew apps, and
keeps your existing `customDetails`, `iconUrl`, and `pageUrl` values intact.

Useful flags:

- `-i <path>` / `-o <path>`: read from or write to a file other than `app/assets/homebrew_metadata.json`.
- `--local-catalog /path/to/ps5-homebrew-catalog`: read from a local clone instead of downloading.
- `--overwrite`: replace existing `iconUrl` and `pageUrl` values with the catalog's values (still keeps `customDetails`).
- `--compact`: minify output if the file approaches the 256 KiB limit.

To pick up a new bundled file on a PS5 that already has `/data/dcord/homebrew_metadata.json`, either replace it over FTP or delete it and restart Dcord.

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
