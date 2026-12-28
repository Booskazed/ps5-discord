# Homebrew metadata

While **Share game activity** is on (**Settings → Privacy**), your Discord profile shows the PS5 or
PS4 game, homebrew app or PS2 game you are running, with its cover. Turn the switch off to stop this.

## PS2 games

PS2 games are shown when they run in the **PS5SX2** emulator (`PPSA99203`). Your profile then also
shows the line `Playing PS2 via PS5SX2` or `Browsing PS2 library`. This line is always
in English, because other people read it on your profile.

Only while PS5SX2 is the running app, Dcord asks PS5SX2's own state page on the console every
15 seconds (`127.0.0.1` and the console's own LAN address, ports `8844` and `8845`, path
`/api/state`). The cover's address is
`https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/<SERIAL>.jpg`. Dcord gives
that address to Discord, which loads the picture.

## Where homebrew covers come from

Dcord looks in this order:

1. Your own file, `/data/dcord/homebrew_metadata.json`.
2. The usual sources: Discord's game list, prosperopatches.com or orbispatches.com, and the
   PlayStation Store.
3. The public homebrew list
   [`ps5-homebrew-catalog`](https://github.com/darkxex/ps5-homebrew-catalog) by darkxex.

## The homebrew list

Dcord does not download the list at start. It downloads it only when all of this is true:

- **Share game activity** is on.
- You are signed in to Discord.
- An app is running.
- None of the other sources knows the app.
- The app is not in the list Dcord already has.

This happens at most once a day. After a failed download, Dcord waits an hour before it tries again.
The list is one file from `https://codeload.github.com` (about 1 MB now). The download does not name
the app you run, and there is no notification about it.

Dcord saves the list as `/data/dcord/homebrew_catalog.json`, plus a small file
`homebrew_catalog.try` that only notes the time of the last download. Every download replaces
`homebrew_catalog.json`, so do not put your own changes there.

## Your own file

`/data/dcord/homebrew_metadata.json` belongs to you. Dcord only reads it and never changes, replaces
or deletes it.

Each top-level key is the app's PlayStation title ID (for example `PPSA99000`).

| Field           | Required | Notes                                                                                                    |
| --------------- | -------- | -------------------------------------------------------------------------------------------------------- |
| `iconUrl`       | No       | Direct `https://` URL to the app icon (often `sce_sys/icon0.png` on GitHub). `http://` URLs are ignored. |
| `pageUrl`       | No       | Project page URL kept for reference.                                                                     |
| `customDetails` | No       | Optional short detail line (truncated cleanly on a UTF-8 boundary at 63 bytes).                          |

`customDetails` is only read from this file.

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

The file must be strict JSON in UTF-8, at most **256 KiB** (`262144` bytes), with no comments and no
comma after the last entry. Check it before you copy it to the console:

```sh
python3 -m json.tool homebrew_metadata.json > /dev/null
```

If the file is damaged (for example a comma too many), too large or cannot be read, Dcord leaves it
as it is, uses nothing from it and writes one line into the log in `/data/dcord/logs`.

A changed `customDetails` line shows after about half a minute. A changed `iconUrl` shows after you
start Dcord again.

## Making the list by hand

If your console cannot reach GitHub, make the list on a computer:

```sh
python3 tools/update-homebrew-metadata.py
```

This writes `homebrew_catalog.json`. Copy it to `/data/dcord/homebrew_catalog.json`, then
[quit Dcord](running-and-quitting.md#quit-dcord-stops-everything) and open it again. Closing the app
is not enough. The tool has the same limits as Dcord and replaces a file only when the new one is
complete.

Flags:

- `--local-catalog /path/to/ps5-homebrew-catalog`: read from a local clone instead of downloading.
- `--overwrite`: replace existing `iconUrl` and `pageUrl` values with the catalog's values (still keeps `customDetails`).
- `--compact`: minify output if the file approaches the 256 KiB limit.
- `-i`: existing file to merge into.
- `-o`: where to write the result.
