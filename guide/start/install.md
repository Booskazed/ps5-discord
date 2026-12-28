# Install Dcord

## What you need

- A jailbroken PS5 running **kstuff**, **ShadowMount** and **elfldr** (port 9021).
  Run them after every console boot.
- A payload sender, to send an installer to the PS5. If you can't use the installers, you need
  an FTP server on the console and an FTP client on your computer.
- Go Live supports all firmwares: the PS5's own video encoder has settings for
  firmwares up to **14.xx** in the app. If the encoder doesn't start, Remote Play is the
  fallback, and a walkthrough in the app guides you through its one-time setup.
- Optional: a USB headset or DAC, or a USB Bluetooth adapter for a Bluetooth headset.
  See [Headsets](../guides/headsets.md).

## Which installer

| Your situation | File | Version it installs |
| --- | --- | --- |
| The PS5 has internet | `dcord-installer-online.elf` (about 2 MB) | The latest release |
| The PS5 has no internet | `dcord-installer-offline.elf` (about 72 MB) | 0.9.2 |
| You prefer a USB drive | `dcord-installer.elf` | The zip on your drive |

All three are on the
[0.9.2 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.2). None needs unpacking.

The installers always put Dcord in `/data/homebrew`, where you can get updates inside the app.
If Dcord is already on USB or extended storage, use [FTP](#install-by-ftp) there instead.

## Online installer

Use it when the PS5 has internet. No USB drive is needed. It downloads the latest Dcord release
from GitHub, so you can send the same file again to install a later release.

1. Download `dcord-installer-online.elf`.
2. Check that the PS5 has about 210 MB of free space.
3. With `elfldr` running, send the file to port `9021` on your PS5.
4. Follow the progress page. It shows the percentage of the download.

The installer checks that the release is signed by Dcord and that the download is complete before
it changes anything. If the download fails, nothing is changed. The page says what happened and
has a **Try again** button.

## Offline installer

Use it when the PS5 has no internet. Dcord 0.9.2 is inside the file, so no USB drive is needed.

1. On your computer, download `dcord-installer-offline.elf`.
2. Check that the PS5 has about 210 MB of free space.
3. With `elfldr` running, send the file to port `9021` on your PS5, or start it from
   Payload Manager.
4. Follow the progress page.

This installer needs a payload loader that passes on the whole file. Port `9021` and Payload Manager
0.6.6 do. With a loader that passes on only the first part, the page says that Dcord didn't fully
arrive. Select **Close** and send the file from a computer to port `9021`, or select **Download**
if the PS5 has internet.

## Install from a USB drive

You need a computer and a USB drive your PS5 can read.

1. Download `dcord-app-v0.9.2.zip` and `dcord-installer.elf`.
   The release page also has `SHA256SUMS` if you want to check your downloads.
2. Copy the zip to the top folder of your USB drive. Leave it zipped. It should be the only
   Dcord zip on the drive.
3. Plug the USB drive into your PS5.
4. With `elfldr` running, send `dcord-installer.elf` to port `9021` on your PS5.
5. Follow the progress page.

## What the installers do

A progress page opens in the PS5 browser. If it doesn't, open
[http://127.0.0.1:9060/](http://127.0.0.1:9060/) there while the installer is running.

The installer then:

1. Closes a running Dcord. If it can't, it asks you to close it.
2. Replaces the whole `/data/homebrew/PPSA99072` folder, or creates it on a new install. It doesn't
   matter whether the Dcord there is older, the same or newer.
3. Sets the file permissions the console needs.
4. Starts the new version. If it won't start, the installer tries to put the previous version back
   and tells you whether that worked.

Your Dcord sign-in and settings in `/data/dcord` stay.

After a successful install, the installer also tries to sign the PS5 browser out of Discord for the
PS5 user who was on screen when it started. It leaves other websites alone. If that fails, the
install is still fine.

**How to tell it worked**

The progress page and a PS5 notification both show this message, with your version number in place
of `<version>`.

> Dcord `<version>` installed. Open Dcord from the home screen.

[Sign in](sign-in.md) if this is your first install. If Dcord does not appear or open right away,
wait up to a minute for ShadowMount to find it.

If an older Dcord was already loaded since you switched on your console, the home screen may reload
once, a few seconds after the new Dcord's first start, while Dcord replaces its older version there.
This can happen after an installer, FTP or an update inside the app. It's normal; open Dcord again.

**If the installation fails**

The page says what went wrong. The log is at `/data/homebrew/.dcord-installer/installer.log`.

If power is lost during an install, run any of the three installers again to finish the job. A USB
installer from 0.9.1 or older may stop with **previous backup needs attention**; see
[Updates](../help/troubleshooting.md#updates).

## Install by FTP

Use FTP if you can't use an [installer](#which-installer), or if Dcord is on USB or extended
storage.

1. Download `dcord-app-v0.9.2.zip` from the
   [0.9.2 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.2) and unzip it.
2. Copy its `PPSA99072` folder to `/data/homebrew/` on the console over FTP.
   The result must be `/data/homebrew/PPSA99072/eboot.bin`, not one folder deeper.
3. With kstuff and ShadowMount running, **Dcord** appears on the home screen. Open it.
4. [Sign in](sign-in.md) if this is your first install.

If the home screen reloads once after the first start, that's normal; open Dcord again.

If you install on USB or extended storage instead, you'll need to replace `PPSA99072`
there by hand for each update.

!!! tip "Keep the file modes"
    The console only starts an app when every file in its folder is open to all users
    (`777`). If you see **CE-107750-0**, copy the folder again with an FTP client that keeps
    the zip's modes, or set `777` on the whole folder (recursive).

**Homebrew stores:** Dcord is also listed on [ProsperoStore](https://prosperostore.net/app/PPSA99072/) and
[RecompStore](https://recompstore.com/game/PPSA99072). New versions can arrive there a little later than on GitHub. The store
page shows which version it offers.

## What runs where

Dcord has three parts. You only install the app; it brings the others along.

| Part | What it does |
|---|---|
| The app | The screens you see. Opening it starts the core if it isn't running. |
| The core | Runs in the background: your Discord session, calls, headsets, alerts and updates. It keeps running after you close the app. |
| The overlay | Runs inside the PS5's system screens: the in-game panel and call audio while you play. |

Closing the app with the PS button leaves the core running, so alerts and calls keep working.
See [Running and quitting](../guides/running-and-quitting.md).

## Coming from an older version

Coming from 0.6.0 or earlier? See [Moving from 0.6](from-0.6.md).
