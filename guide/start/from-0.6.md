# Moving from 0.6

Version 0.6 was called **ps5-discord**. The app is now called **Dcord**.
The repository moved to [github.com/abhi245y/dcord](https://github.com/abhi245y/dcord).

## Install by hand once

The updater in 0.5 and 0.6 shows **v0.9.1 must be installed by hand** instead of an Update
button. Dcord 0.6 or older can't update to 0.9.1 inside the app. Get the files from the
[0.9.1 release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.1). If Dcord is on USB or
extended storage, use FTP. Otherwise pick one way:

- **PS5 with internet:** send the [online installer](install.md#online-installer),
  `dcord-installer-online.elf`.
- **PS5 without internet:** send the [offline installer](install.md#offline-installer),
  `dcord-installer-offline.elf`.
- **With a USB drive:** put `dcord-app-v0.9.1.zip` on it and send `dcord-installer.elf`. See
  [Install from a USB drive](install.md#install-from-a-usb-drive).
- **[FTP](install.md#install-by-ftp)**, if you can't use an installer or Dcord is on USB or
  extended storage: unzip `dcord-app-v0.9.1.zip` and replace the `PPSA99072` folder where you
  installed the app.

Your Dcord sign-in and settings stay whichever way you install it.

After that, new versions come as updates inside the app if Dcord is in `/data/homebrew`.
See [Updating](updating.md).

## What happens on first start

Open Dcord and follow these steps once.

- **Delete the old tile.** Dcord shows **One more step to finish the update**:
    1. Press **OK**. The app closes.
    2. On the home screen, highlight the app, press <kbd>Options</kbd>, then **Delete**.
    3. ShadowMount adds it back with the new name.

    If it doesn't come back, close any running game, then start (send) ShadowMount again the way
    you normally do. Wait up to a minute for the icon to appear. You do not need to restart your
    PS5 or install Dcord again. A missing icon does not affect your Dcord sign-in or settings.
- **Your data moves.** Everything moves from `/data/ps5-discord` to `/data/dcord`.
  A copy of your sign-in, settings and pairings stays in `/data/ps5-discord`, so an older
  version still works if you go back. It is made once: later changes don't reach it. If you sign
  out, your sign-in is removed from the copy too.

  In rare cases your old sign-in could not be moved. You can tell because Dcord shows the QR code
  after the update although you were signed in before. Signing out then does not remove the old
  sign-in: it stays in a file named `token` in `/data/ps5-discord`, and may also be in a file named
  `token` in `/data/dcord`. After you sign out, delete the file named exactly `token` over FTP in
  both folders where it exists. Don't delete any other file.
- **Logs move** to `/data/dcord/logs/`.

## What changed

- New: the [in-game overlay](../guides/overlay.md), the
  [Control Center menu](../guides/control-center.md), [voice while you play](../guides/audio.md),
  [USB and Bluetooth headsets](../guides/headsets.md),
  [Go Live through the console's encoder](../guides/go-live.md),
  [38 colour themes](../themes/index.md) and [menus in nine languages](../guides/language.md).
- Calls start muted, and mute matches the controller and the PS menu.
- Settings are regrouped. See the [settings reference](../settings/index.md).
- If the PS5 refuses to start its encoder, Go Live can switch to Remote Play after a
  [one-time setup](../guides/go-live.md).
- **TV / Controller** replaces USB controller audio.

Full list: [CHANGELOG](https://github.com/abhi245y/dcord/blob/v0.9.1/CHANGELOG.md).
