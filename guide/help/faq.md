# FAQ

## General

**Is Dcord made by Discord or Sony?**
No. Dcord is an independent open-source project under the AGPL-3.0 licence.

**Does it need a jailbroken PS5?**
Yes. It runs as homebrew with kstuff, ShadowMount and elfldr. See [Install](../start/install.md).

**Which firmwares work?**
Go Live supports all firmwares: the PS5's own video encoder has settings for
firmwares up to 14.xx in the app. If the encoder doesn't start, Remote Play is the
fallback, and a walkthrough in the app guides you through its one-time setup.

**Is my sign-in safe?**
Your sign-in is saved encrypted on the console, per PS5 user, in `/data/dcord`. Never share
the `token-*` files from that folder.

## Using it

**Why does every call start muted?**
So nobody hears you by surprise. Press <kbd>Square</kbd> or the controller's mute button to unmute.
Mute in the app, on the controller and in the PS menu always match.

**Does Dcord keep running when I close it?**
Yes, if you close it with the PS button: alerts and calls keep working. **Quit Dcord** in
Settings stops it completely. See [Running and quitting](../guides/running-and-quitting.md).

**Can two PS5 users have their own Discord accounts?**
Yes. Each PS5 user signs in with their own account, and Dcord follows the user on screen.
See [Users and accounts](../guides/users-and-accounts.md).

**Do I need a headset?**
No. **TV / Controller** plays the call on the TV or on headphones in the controller, and uses
the controller's mic. USB and Bluetooth headsets work too. See [Audio devices](../guides/audio.md).
If you play without one, **Echo removal (experimental)** takes the call voices that come out of
the TV out of your microphone, though some echo may remain.

**Can I stream my game?**
Yes. [Go Live](../guides/go-live.md) uses the console's own encoder. If the PS5 refuses
to start it, Dcord can switch to Remote Play after a one-time setup.

**What if Go Live doesn't start?**

1. Open **Settings → About → System check** and choose **Check again**.
2. If the encoder still doesn't start, use **Set up Remote Play** in **Settings → Go Live**.
   The app walks you through it.
3. If it still doesn't work, [report it](logs-and-bugs.md) with the firmware, app version,
   game, display mode, quality and `/data/dcord/logs/`.

**Can I use Dcord with another overlay?**
You can load nexHEN 1.10 before or after Dcord. It's the only nexHEN version we have tested,
so we don't know how newer ones work with Dcord. **Load OnionHEN 0.9 beta before opening
Dcord**, because loading it afterwards can freeze the PS5.

## Updates

**How do I get 0.9.0-rc.1?**
Install it from the [release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1) with the
USB installer (recommended), or by FTP if you can't use it. It can't be installed through the
update inside the app. Your sign-in and settings stay.
If Dcord is on USB or extended storage, use FTP there instead. See [Install](../start/install.md).

**How do I update?**
From 0.9.1 on, new versions come as updates inside the app. In `/data/homebrew`, open
**Settings → About → Updates → Check**. 0.9.1 is the next version that comes this way, and
0.8.2-alpha.1, 0.8.3-alpha and 0.9.0-rc.1 can get it. On USB or extended storage, use FTP to
replace `PPSA99072` there. See [Updating](../start/updating.md).

**Why does Check say v0.9.0-rc.1 is not a valid release?**
That is no fault. 0.6, 0.8.2-alpha.1 and 0.8.3-alpha all say this until 0.9.1 is out. Install rc.1
with the USB installer. When 0.9.1 is out, 0.6 and earlier show
**v0.9.1 must be installed by hand**. Use the USB installer then too. After a successful install,
it tries to sign the PS5 browser out of Discord for the user on screen. See
[Moving from 0.6](../start/from-0.6.md).
