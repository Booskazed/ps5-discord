# Moving from 0.6

Version 0.6 was called **ps5-discord**. The app is now called **Dcord**.
The repository moved to [github.com/abhi245y/dcord](https://github.com/abhi245y/dcord).

## Install by hand once

The updater in 0.5 and 0.6 shows **v0.9.1 must be installed by hand** instead of an Update
button. Get [0.9.1](https://github.com/abhi245y/dcord/releases/tag/v0.9.1) and use the USB installer if you
can. If Dcord is on USB or extended storage, use FTP there instead.

- **[USB installer](install.md#install-from-a-usb-drive) (recommended)**: Put
  `dcord-app-v0.9.1.zip` in the top folder of a USB drive and send `dcord-installer.elf` to the
  PS5. It replaces `/data/homebrew/PPSA99072`. If the new version won't start, it tries to put
  the old one back. After a successful install, it tries to sign the PS5 browser out of Discord
  for the user on screen.
- **[FTP](install.md#install-by-ftp)**, if you can't use the installer: Unzip
  `dcord-app-v0.9.1.zip` and replace the `PPSA99072` folder where you installed the app.

Your Dcord sign-in and settings stay whichever way you install it.

After that, new versions come as updates inside the app if Dcord is in `/data/homebrew`.
See [Updating](updating.md).

## What happens on first start

Whether you used the USB installer or FTP, open Dcord and follow these steps once.

- **Delete the old tile.** Dcord shows **One more step to finish the update**:
    1. Press **OK**. The app closes.
    2. On the home screen, highlight the app, press <kbd>Options</kbd>, then **Delete**.
    3. ShadowMount adds it back with the new name.

    If it doesn't come back, close any running game, then start (send) ShadowMount again the way
    you normally do. Wait up to a minute for the icon to appear. You do not need to restart your
    PS5 or install Dcord again. A missing icon does not affect your Dcord sign-in or settings.
- **Your data moves.** Everything moves from `/data/ps5-discord` to `/data/dcord`.
  A copy stays in `/data/ps5-discord` so an older version still works if you roll back.
  The copy is one-time: later changes are not synced back.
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
