<div align="center">

# ps5-discord

**A native Discord client for the PlayStation 5.**

Text chat, voice calls, Go Live and an in-game overlay, on a jailbroken PS5.

[![Release](https://img.shields.io/github/v/release/abhi245y/ps5-discord?include_prereleases&label=release)](https://github.com/abhi245y/ps5-discord/releases)
[![Tests](https://github.com/abhi245y/ps5-discord/actions/workflows/test.yml/badge.svg)](https://github.com/abhi245y/ps5-discord/actions/workflows/test.yml)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue)](LICENSE)
![Firmware 13.00](https://img.shields.io/badge/PS5_firmware-13.00-black)

[Install](#install) · [Guides](#guides) · [Troubleshooting](TROUBLESHOOTING.md) · [Develop](#development) · [Roadmap](ROADMAP.md) · [Changelog](CHANGELOG.md)

![Home](screenshots/02-home.jpg)

</div>

## Features

- **Chat**: servers, channels and DMs. Send, reply, react, edit and delete. Colour emoji,
  server emoji, stickers and image previews.
- **Sign in with a QR code** from the Discord mobile app, with a browser sign-in as a fallback.
  Each PS5 user has their own Discord account.
- **Voice calls** in servers and DMs, with Discord's end-to-end encryption (DAVE).
- **Voice while you play**: the **TV / Controller** audio option keeps your call going in games,
  with the controller on USB or Bluetooth.
- **Headsets**: USB headsets and DACs, and Bluetooth headsets through a USB Bluetooth adapter.
  The game sound and the call follow the device you pick.
- **Mute that matches the console**: calls start muted, and the app's Mute, the controller's
  mute button and the PS menu's mic toggle are always in sync.
- **Go Live**: stream your game into the call through the console's own encoder.
- **In-game overlay**: call controls, who is talking, chat and settings, on top of any game.
- **Notifications** for DMs and mentions, and **"Playing"** status from the game you're in.
- **Self-updating**: signed updates from this repo's releases, with roll back.

## Screenshots

| | |
|---|---|
| ![Sign in with the QR code](screenshots/01-sign-in.jpg) Sign in by scanning a QR code | ![Friends](screenshots/03-friends.jpg) Friends |
| ![Servers](screenshots/04-servers.jpg) Servers | ![A server](screenshots/05-server.jpg) A server: voice rooms and text channels |
| ![Chat](screenshots/06-chat.jpg) Chat with emoji and reactions | ![Chat while in a call](screenshots/13-chat-in-call.jpg) Chat while you are in a call |
| ![Emoji picker](screenshots/07-emoji-picker.jpg) The emoji picker | ![Stickers](screenshots/08-stickers.jpg) Stickers |
| ![A sticker sent](screenshots/09-sticker-sent.jpg) A sticker in the chat | ![Voice room](screenshots/10-voice-room.jpg) A voice call, with Go Live |
| ![Notification](screenshots/11-notification.jpg) A message banner | ![Settings](screenshots/12-settings.jpg) Settings |

## Install

### Requirements

- A PS5 on firmware **13.00**, jailbroken, with **kstuff**, **ShadowMount** and **elfldr**
  (port 9021) running. 13.60 works in parts, from contributor reports; the overlay does not
  load there yet.
- An FTP server on the console to copy the app over.

> [!CAUTION]
> Never install or trigger a firmware update to 14.00 or later.

### Steps

1. Download the latest release zip from [Releases](https://github.com/abhi245y/ps5-discord/releases).
2. Copy its `PPSA99072` folder to `/data/homebrew/` on the console.
3. With kstuff and ShadowMount running, the app appears on the home screen. Open it.
4. Scan the QR code with the Discord mobile app (**Settings → Scan QR Code**).
   If that fails, choose **Try browser login** and sign in on Discord's website.

Your sign-in is saved encrypted on the console, so you only do this once per PS5 user.

### Updating

Open **Settings → About → Updates → Check**. The update downloads in the background and
installs when you restart the app. **Previous version** rolls back to the one before.

If an update won't open at all, copy a release's `PPSA99072` folder over the app by FTP.

## Guides

- [Voice calls and Go Live](VOICE_AND_GO_LIVE.md): audio devices, TV / Controller, headsets, mute and streaming.
- [Troubleshooting](TROUBLESHOOTING.md): sign-in, voice, overlay, Go Live and updates.
- [Roadmap](ROADMAP.md) and [Changelog](CHANGELOG.md).

## Development

### How it fits together

| Part | Folder | What it does |
|---|---|---|
| App | [`app/`](app/) | The native PS5 app (title `PPSA99072`) that draws the UI. |
| Core | [`src/`](src/) | A background payload the app starts. Holds the Discord session, voice, audio devices and updates. |
| Overlay | [`overlay/`](overlay/) | Runs inside the PS5 system UI: the in-game overlay and the TV / Controller call audio. |
| Capture | [`capture/`](capture/) | The Go Live helper that reads the console's hardware video encoder. |
| Tools | [`tools/`](tools/) | Dependency builds (DAVE, FFmpeg), release signing, and helpers used by tests. |
| Vendored code | [`third_party/`](third_party/) | Bluetooth stack, Remote Play client and codecs, with their licences. |

### Build

Builds on Linux with clang.

```sh
make deps                        # pinned PS5 payload SDK and libraries
make dave                        # Discord's E2EE library (once per machine, slow)
make                             # core and capture helper
make -C overlay                  # overlay (needs PS5_PAYLOAD_SDK set)
cd app && make                   # app folder in app/dist/PPSA99072, with the core bundled
```

> [!IMPORTANT]
> Voice needs `make dave`. Without it the build still passes, but links a stub and every
> voice call fails. Check the build doesn't warn "building the no-DAVE stub".

### Test

```sh
make test                        # core host tests
make -C overlay test             # overlay host tests
```

### Run on a console

```sh
make deploy PS5_HOST=<ps5-ip>    # stop the running core and send a development build to elfldr
make stop PS5_HOST=<ps5-ip>
```

Copy `app/dist/PPSA99072` to the console for app changes. A development core also answers
`/api/state` and `make stop` from your LAN; a release core answers only the app.

### Contributing

Branch from `develop` (`feat/*` or `fix/*`) and open pull requests against `develop`.
`main` only gets tested releases. Please test on a console and say which firmware you used.

## Security

- The core's control API listens on the console only. The app proves itself with a key in
  `/data/homebrew/PPSA99072/control.key`, which other homebrew on the console can read.
- Updates install only from this repo's releases, signed with the project's offline keys.
- Logs never contain your token, the login QR code or message text.

## Credits

- [**Booskazed**](https://github.com/Booskazed): the in-game voice idea (#11), Go Live fixes
  and the sentence-start fix (#9, #10).
- [**ps5-homebrew-ui**](app/THIRD_PARTY_NOTICES.md) by BlackBearReloaded: the app toolkit.
- [**chiaki-ng**](third_party/README.md), **bluev**, **libdave** and the other libraries listed
  in [third_party/README.md](third_party/README.md) and [app/THIRD_PARTY_NOTICES.md](app/THIRD_PARTY_NOTICES.md).

## License

[AGPL-3.0-or-later](LICENSE). The app toolkit files keep their GPL-3.0-or-later headers, and
the core includes AGPL-3.0-only code from chiaki-ng, so the core as built is AGPL-3.0-only.
See [third_party/README.md](third_party/README.md) for details.
