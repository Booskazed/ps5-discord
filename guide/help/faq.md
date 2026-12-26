# FAQ

## General

**Is Dcord made by Discord or Sony?**
No. Dcord is an independent open-source project under the AGPL-3.0 licence.

**Does it need a jailbroken PS5?**
Yes. It runs as homebrew with kstuff, ShadowMount and elfldr. See [Install](../start/install.md).

**Which firmwares work?**
Go Live with H.264 was tested on 4.03, 13.00 and 14.42. Other 14.xx versions get the
same encoder settings as 14.42 but haven't been tested on a console. On other firmwares,
Dcord has encoder settings or looks for them. Please [report how it
goes](logs-and-bugs.md).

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

**Can I stream my game?**
Yes. [Go Live](../guides/go-live.md) uses the console's own encoder. If the PS5 refuses
to start it, Dcord can switch to Remote Play after a one-time setup.

**Can I use Dcord with another overlay?**
You can load nexHEN 1.10 before or after Dcord. **Load OnionHEN 0.9 beta before opening
Dcord.** Loading it afterwards froze the PS5 in tests. Both were tested on 13.00.

## Updates

**How do I update?**
On 0.8.2-alpha.1 or later in `/data/homebrew`, open **Settings → About → Updates → Check**.
On USB or extended storage, use FTP to replace `PPSA99072` there.
See [Updating](../start/updating.md).

**Why does 0.6 say the new version must be installed by hand?**
The 0.6 updater can't install 0.9.0. Install it by hand once with the USB installer, FTP
or a homebrew store that lists 0.9.0. After a successful install, the installer tries to sign the
PS5 browser out of Discord for the user on screen. See [Moving from 0.6](../start/from-0.6.md).
