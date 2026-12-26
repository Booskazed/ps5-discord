# Install Dcord

## What you need

- A jailbroken PS5 running **kstuff**, **ShadowMount** and **elfldr** (port 9021).
  Run them after every console boot.
- A USB drive and a payload sender, or an FTP server on the console and an FTP client
  on your computer.
- Go Live with H.264 was tested on **4.03**, **13.00** and **14.42**. Other **14.xx**
  versions get the same encoder settings as **14.42** but haven't been tested on a
  console. On other firmwares, Dcord has encoder settings or looks for them. Please
  [report how it goes](../help/logs-and-bugs.md).
- Optional: a USB headset or DAC, or a USB Bluetooth adapter for a Bluetooth headset.
  See [Headsets](../guides/headsets.md).

## Install from a USB drive

This is the easiest way. The installer always puts Dcord in `/data/homebrew`, where you
can get updates inside the app. If Dcord is already on USB or extended storage, use
[FTP](#install-by-ftp) there instead.

**What you need**

- A USB drive your PS5 can read.
- A computer.
- The same jailbreak tools listed above, with `elfldr` running on port `9021`.
- A payload sender to send a file to your PS5.

**How to install**

1. Download `dcord-app-v0.9.0.zip` and `dcord-installer.elf` from the
   [0.9.0 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0).
   The page also has `SHA256SUMS` if you want to check your downloads.
2. Copy the zip to the top folder of your USB drive. Leave it zipped. It should be the only
   Dcord zip on the drive.
3. Plug the USB drive into your PS5.
4. Use your payload sender to send `dcord-installer.elf` to port `9021` on your PS5.
5. Follow the progress page that opens in the PS5 browser.
6. When the page says Dcord is installed, open Dcord from the home screen.
7. [Sign in](sign-in.md) if this is your first install.

If the page does not open, open [http://127.0.0.1:9060/](http://127.0.0.1:9060/) in the PS5 browser while the installer is running.

**How to tell it worked**

The progress page and a PS5 notification both show this message, with your version number in place of `<version>`.

> Dcord `<version>` installed. Open Dcord from the home screen.

If Dcord does not appear or open right away, wait up to a minute for ShadowMount to find it.

**What happens during installation**

If Dcord is running, the installer closes it for you. If it cannot, it asks you to close it.

The installer replaces the whole `/data/homebrew/PPSA99072` folder. It leaves your Dcord
sign-in and settings in `/data/dcord` untouched.

After a successful install, it tries to sign the PS5 browser out of Discord for the PS5 user who
was on screen when the installer started. It leaves other websites alone.
If that fails, the install is still fine.

**If the installation fails**

If the new version won't start, the installer tries to put the previous version back
and tells you whether it worked.

You can find the installer log at `/data/homebrew/.dcord-installer/installer.log`.

## Install by FTP

1. Download `dcord-app-v0.9.0.zip` from the
   [0.9.0 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0) and unzip it.
2. Copy its `PPSA99072` folder to `/data/homebrew/` on the console over FTP.
   The result must be `/data/homebrew/PPSA99072/eboot.bin`, not one folder deeper.
3. With kstuff and ShadowMount running, **Dcord** appears on the home screen. Open it.
4. [Sign in](sign-in.md) if this is your first install.

If you install on USB or extended storage instead, you'll need to replace `PPSA99072`
there by hand for each update.

!!! tip "Keep the file modes"
    The console only starts an app when every file in its folder is open to all users
    (`777`). If you see **CE-107750-0**, copy the folder again with an FTP client that keeps
    the zip's modes, or set `777` on the whole folder (recursive).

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
