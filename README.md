<div align="center">

<img src="app/sce_sys/icon0.png" alt="Dcord icon" width="128">

# Dcord

**An unofficial native Discord client for the PlayStation 5.**

Dcord is not affiliated with Discord or Sony.

Text chat, voice calls, Go Live and an in-game overlay, on a jailbroken PS5.

[![Release](https://img.shields.io/badge/release-v0.9.0--rc.1-blue)](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1)
[![Tests](https://github.com/abhi245y/dcord/actions/workflows/test.yml/badge.svg)](https://github.com/abhi245y/dcord/actions/workflows/test.yml)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue)](LICENSE)
![Go Live on all firmwares](https://img.shields.io/badge/Go_Live-all_firmwares-black)

[**User guide**](https://abhi245y.github.io/dcord/) · [Install](#install) · [Troubleshooting](TROUBLESHOOTING.md) · [Develop](#development) · [Roadmap](ROADMAP.md) · [Changelog](CHANGELOG.md)

![Home](screenshots/02-home.jpg)

</div>

## Features

- [x] **Go Live** on all firmwares: stream your game with the PS5's own encoder, or with Remote
      Play as the fallback, with a walkthrough in the app for its
      [one-time setup](guide/guides/go-live.md#set-up-remote-play).
      Stream with H.264, or **H.265** for sharper streams at the same bitrate.
      Bitrate defaults to **Auto**.
- [x] **Control Center menu**: join calls, read messages, start Go Live and change settings
      without leaving your game.
- [x] **Per-person volume and mute**: set each person's volume from 0 to 200% or mute them
      just for you.
- [x] **Chat audio to headphones**: hear the call through headphones plugged into the
      controller while game sound stays on the TV.
- [x] **Noise removal (experimental)**: cuts fan noise, room noise and button clicks from your
      microphone before others hear you. On by default.
- [x] **Echo removal (experimental)**: play without a headset and keep the call voices from your TV
      out of your microphone. On by default.
- [x] **38 colour themes** for the app and overlay.
- [x] **Languages**: menus, overlay and Control Center menu in English, Spanish, French, German,
      Italian, Brazilian Portuguese, Polish, Russian and Turkish. Dcord follows your PS5's language
      by default.
- [x] **Messages in many languages**: read messages in the app, the overlay's chat and the Control
      Center menu, with fonts that come with Dcord.
      South Asian: Hindi, Marathi, Nepali, Bengali, Assamese, Tamil, Telugu, Kannada, Malayalam, Gujarati, Punjabi (Gurmukhi), Odia, Sinhala, Urdu and Dhivehi.
      Middle Eastern: Arabic, Persian and Hebrew. Caucasus and East Africa: Armenian, Georgian, Amharic and Tigrinya.
      Southeast Asian: Khmer, Lao and Burmese. Japanese, Chinese, Korean and Thai use the PS5's own fonts.
      Languages in Latin, Cyrillic and Greek letters show as before. Dcord does not translate
      messages.
- [x] **Chat**: servers, channels, DMs and group chats. Send, reply, react, edit and delete.
      Colour emoji, server emoji, stickers and image previews.
- [x] **Latest messages and mentions**: catch up on a server or open a mention in its chat.
- [x] **Sign in with a QR code** from the Discord mobile app, with a browser sign-in as a fallback.
      Each PS5 user has their own Discord account.
- [x] **Voice calls** in servers, DMs and groups, with Discord's end-to-end encryption (DAVE).
- [x] **Voice while you play**: the **TV / Controller** audio option keeps your call going in games,
      with the controller on USB or Bluetooth.
- [x] **Headsets**: USB headsets and DACs, and Bluetooth headsets through a USB Bluetooth adapter.
      The game sound and the call follow the device you pick.
- [x] **Mute that matches the console**: calls start muted, and the app's Mute, the controller's
      mute button and the PS menu's mic toggle are always in sync.
- [x] **In-game overlay**: call controls, voice rooms, who is talking, chat and settings.
- [x] **System check**: find problems with sign-in, the app, audio and Go Live.
- [x] **Notifications** for DMs and mentions, and **"Playing"** status with the game's icon.
- [x] **Signed updates** inside the app, with roll back, when installed in `/data/homebrew`.

Planned (see the [roadmap](ROADMAP.md)):

- [ ] Push to talk.
- [ ] Camera support, and seeing other people's cameras in a call, in the overlay.
- [ ] YouTube in a picture-in-picture window while you play.
- [ ] Integration with Spot5.
- [ ] Videos sent in chat play as a stream, without downloading them.
- [ ] Sending files from the PS5's storage, and saving received files to it.

## Screenshots

Press the PS button, then select the Dcord icon in the bottom row, first on the left. The icon
shows your call and your status.

![PS5 Control Center with the Dcord menu open and its icon circled, above the icon's call states and status badges](screenshots/27-control-center-icon.jpg)

| | |
|---|---|
| ![Voice room call screen](screenshots/10-voice-room.jpg) Twelve people in a voice room, with "Noise and echo removal" by your microphone level | ![Dcord menu in Control Center](screenshots/18-control-center.jpg) The Dcord menu in Control Center: main, call and voice rooms, without leaving the game |
| ![One person's call window](screenshots/20-person-volume.jpg) Set one person's volume from 0 to 200 percent, or use "Mute for me" | ![Go Live settings page](screenshots/21-go-live-settings.jpg) "Go Live" settings: stream quality, bitrate on "Auto", H.265 switches and "Set up Remote Play" |
| ![Server page](screenshots/05-server.jpg) A server's voice rooms and text channels, with "Latest messages" on the right | ![Mentions view on Home](screenshots/22-mentions.jpg) "Mentions" on Home: your list on the left, the chosen mention and picture on the right |
| ![Speaker card sizes](screenshots/16-overlay-speaker.jpg) The speaker card in "Full", "Compact" and "Avatar only" sizes, with the "You're live" badge | ![Overlay Rooms tab](screenshots/19-overlay-rooms.jpg) Join a voice room from the overlay's "Rooms" tab without leaving the game |
| ![Overlay Call tab](screenshots/14-overlay-call.jpg) Call controls on the overlay's "Call" tab | ![Overlay chat with keyboard](screenshots/15-overlay-chat.jpg) The overlay's "Chat" tab with the on-screen keyboard |
| ![Voice settings page](screenshots/23-voice-settings.jpg) "Voice" settings: volumes, "Echo removal (experimental)" and "Noise removal (experimental)" | ![Colour theme picker](screenshots/24-theme-picker.jpg) Pick a colour theme with a live preview |
| ![Welcome page](screenshots/25-welcome.jpg) The "Welcome" page at the first start | ![System check screen](screenshots/26-system-check.jpg) The system check before sign-in, here with everything ready |
| ![Friends view on Home](screenshots/03-friends.jpg) "Friends" on Home: who is in voice, online or away | ![Servers view on Home](screenshots/04-servers.jpg) The "Servers" view on Home |
| ![Chat with a picture](screenshots/06-chat.jpg) A chat with a picture and a mention | ![Chat with call controls](screenshots/13-chat-in-call.jpg) A chat with the call's controls beside it |
| ![Emoji picker](screenshots/07-emoji-picker.jpg) The emoji picker | ![Message banner on Home](screenshots/11-notification.jpg) A message banner shows who wrote, where and what they said |
| ![QR code sign-in](screenshots/01-sign-in.jpg) Sign in by scanning a QR code | ![Overlay settings](screenshots/17-overlay-settings.jpg) The overlay's settings |

Dcord has colour themes for the app and the overlay in games, each with its own stock pictures. See [all 38 themes](guide/themes/index.md) in the guide.

![All 38 themes](guide/screenshots/themes/all.webp)

## Install

### Requirements

- A jailbroken PS5, with **kstuff**, **ShadowMount** and **elfldr**
  (port 9021) running. 
- A USB drive and a payload sender for the USB installer (recommended). If you can't use
  it, you need an FTP server on the console and an FTP client on your computer.

**Go Live supports all firmwares**: the PS5's own video encoder has settings for
firmwares up to 14.xx in the app. If the encoder doesn't start, Remote Play is the
fallback, and a walkthrough in the app guides you through its one-time setup.

You can load nexHEN 1.10 before or after Dcord. **Load OnionHEN 0.9 beta before opening
Dcord**, because loading it afterwards can freeze the PS5.

### Steps

**USB installer (recommended)**

Use the installer because it installs everything properly: it closes a running Dcord, replaces
the whole `/data/homebrew/PPSA99072` folder, sets the file permissions the console needs, keeps
your sign-in and settings, and tries to put the previous version back if the new one won't start.
If Dcord is already on USB or extended storage, use FTP there instead.

1. Download `dcord-app-v0.9.0-rc.1.zip` and `dcord-installer.elf` from the
   [0.9.0-rc.1 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1).
   `SHA256SUMS` is there too if you want to check your downloads.
2. Put the zip in the top folder of a USB drive. Leave it zipped and remove any other
   Dcord zips from the drive.
3. Plug the drive into the PS5. Send `dcord-installer.elf` to port `9021` with your
   payload sender.
4. Follow the progress page in the PS5 browser. When it says Dcord is installed, open
   Dcord from the home screen.

Your sign-in and settings live in `/data/dcord`. After a successful install, the installer tries
to sign the PS5 browser out of Discord for the PS5 user who was on screen when it started.

**FTP, if you can't use the installer**

1. Download and unzip `dcord-app-v0.9.0-rc.1.zip`.
2. Copy `PPSA99072` to `/data/homebrew/` on the PS5. Check that `eboot.bin` is directly
   inside `/data/homebrew/PPSA99072/`.
3. With kstuff and ShadowMount running, open Dcord from the home screen.

You can also install by FTP on USB or extended storage. Updates there are manual.

**Homebrew stores:** Dcord is also listed on [ProsperoStore](https://prosperostore.net/app/PPSA99072/) and
[RecompStore](https://recompstore.com/game/PPSA99072). New versions can arrive there a little later than on GitHub. The store
page shows which version it offers.

**First sign-in**

Scan the QR code with the Discord mobile app (**Settings → Scan QR Code**).
If that fails, choose **Try browser login** and sign in on Discord's website.

Your sign-in is saved encrypted on the console, so you only do this once per PS5 user.

Install folders are discovered from the app's live sandbox mount, then the saved
`/data/dcord/app-path`, then `homebrew/PPSA99072` under `/data`, `/mnt/usb0`–`usb7`
and `/mnt/ext0`–`ext1`. Launch the app once after moving it to a custom folder.
The folder must contain `sce_sys/param.json` and `assets/`. In-app updates work only
in `/data/homebrew` and use `/data/homebrew/.PPSA99072.update`.
`make stop` reads the copied runtime key.
ShellUI reads copied artwork and the boot key from `/user/data/dcord/overlay`, independent of the app's install mount.

### Updating

**Getting 0.9.0-rc.1 today:** This release candidate can't be installed through the update
inside the app. Install it from the [0.9.0-rc.1 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1)
with the [USB installer](#steps) (recommended). If you can't use it, use FTP.
This applies if you are new, or on 0.6 or earlier, 0.8.2-alpha.1 or 0.8.3-alpha.
Your Dcord sign-in and settings stay. Coming from 0.6 or earlier? Follow
[Moving from 0.6](guide/start/from-0.6.md) to remove the old tile once.

Until 0.9.1 is out, **Check** under **Settings → About → Updates** on 0.6, 0.8.2-alpha.1 or
0.8.3-alpha says **v0.9.0-rc.1 is not a valid release**. That is no fault. Install rc.1 with
the USB installer.

**Updating inside the app (0.9.1 and later):** 0.9.1 is the next version that comes as an
update inside the app. When it is out, open **Settings → About → Updates → Check** on
0.8.2-alpha.1, 0.8.3-alpha or 0.9.0-rc.1 in `/data/homebrew`. Press **Update** to download and
unpack the new version in the background. When it's ready, press **Restart now**. The app
closes. Open it again to use the new version. **Previous version → Roll back** restores the
version before the last update.

On 0.6 or earlier, Dcord then shows **v0.9.1 must be installed by hand**. Use the USB installer.

**On USB or extended storage:** Update by FTP there, because the installer always installs in
`/data/homebrew`. Replace `PPSA99072` with the folder from the new release zip. The app says
**In-app updates need the app in /data/homebrew**.

Release candidates and alphas are offered newer pre-releases and stable releases. Stable
versions are offered stable releases only.

**Trouble after an update?** If Dcord won't open, something is missing or the app behaves
oddly, reinstall the same version with `dcord-installer.elf` (recommended). If you can't use
the installer, copy it again by FTP.
If Dcord is on USB or extended storage, use FTP there instead.
Your Dcord sign-in and settings stay either way.

The installer always installs in `/data/homebrew`. After a successful install, it tries to sign
the PS5 browser out of Discord for the user on screen.

## Guides

The [**Dcord user guide**](https://abhi245y.github.io/dcord/) covers install, every feature and every setting.
The guide for the newest development build is at [abhi245y.github.io/dcord/dev](https://abhi245y.github.io/dcord/dev/).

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
make ffmpeg                      # FFmpeg AAC decoder for AirPods mic (once per machine)
make                             # core and capture helper
make -C overlay                  # overlay (needs PS5_PAYLOAD_SDK set)
cd app && make                   # app folder in app/dist/PPSA99072, with the core bundled
```

The core payload is `build/dcord.elf`. Each release includes `dcord-app-vVERSION.zip`,
`dcord-installer.elf` and `SHA256SUMS`. Releases for the update inside the app also include
`update.txt` and `update.sig`.
`make release` also builds `dcord-core-vVERSION.elf`, which is not published.

The app bundles `assets/dcord.elf` plus an identical
`assets/ps5-discord.elf` compatibility copy: updaters through v0.6.0-alpha.2 require
the old entry. Release signing checks both copies match. The app accepts both core
names and both `dcord.prev.elf` and `ps5-discord.prev.elf` fallback names. New updaters
keep the installed core as `dcord.prev.elf`, also keeping the legacy fallback name
when the target package includes the legacy core. Rollback restores the whole old
assets directory. Update manifest magic and signature namespace stay unchanged.

> [!IMPORTANT]
> Voice needs `make dave`, and AirPods mic decoding needs `make ffmpeg`. Without `make dave`
> the build still passes, but links a stub and every voice call fails; without `make ffmpeg`
> AirPods play audio but their mic does not decode. Check the build doesn't warn about a
> missing libdave or FFmpeg (`make release` requires both).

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

Copy `app/dist/PPSA99072` to the console for app changes. LAN access to `/api/state` and `make stop` requires
`CORE_LAN=1`, enabled by `make deploy`. Ordinary development builds default to
`CORE_LAN=0` and answer only the app, as release builds do.

### Contributing

Branch from `develop` (`feat/*` or `fix/*`) and open pull requests against `develop`.
`main` only gets tested releases. Please test on a console and say which firmware you used.

## Security

- The core's control API listens on the console only. The app proves itself with a key in
  `<install-folder>/control.key`, copied to `/data/dcord/overlay/control.key` for runtime workers.
  Other homebrew on the console can read these files.
- Updates install only from this repo's releases, signed with the project's offline keys.
- Share only `/data/dcord/logs/`; never share files outside it. Private sign-in tokens,
  preferences and Bluetooth bonds live in `/data/dcord/`. A one-time real-directory
  rollback snapshot in `/data/ps5-discord/` also holds private data; it is never synced
  with later Dcord changes. Logs exclude your sign-in token, login QR code and message
  text, but may include names and IDs.

## License

[AGPL-3.0-or-later](LICENSE). The app toolkit files keep their GPL-3.0-or-later headers, and
the core includes AGPL-3.0-only code from chiaki-ng, so the core as built is AGPL-3.0-only.
See [third_party/README.md](third_party/README.md) for details.
