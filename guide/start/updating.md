# Updating

Dcord updates itself from this project's GitHub releases. It installs only releases signed
with the project's keys.

## Get 0.9.0-rc.1 today

0.9.0-rc.1 can't be installed through the update inside the app. Get it from the
[release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1) and install it with the
[USB installer](install.md#install-from-a-usb-drive) (recommended), or by
[FTP](install.md#install-by-ftp) if you can't use it. Your Dcord sign-in and settings stay.
If Dcord is on USB or extended storage, use FTP there instead.
Coming from 0.6 or earlier? See [Moving from 0.6](from-0.6.md).

Until 0.9.1 is out, **Check** on 0.6, 0.8.2-alpha.1 or 0.8.3-alpha says
**v0.9.0-rc.1 is not a valid release**. That is no fault. Install rc.1 with the USB installer.

## Update from inside the app

This is how you get 0.9.1 and later. 0.9.1 is the next version that comes as an update inside
the app.

Coming from 0.6 or earlier? When 0.9.1 is out, you see **v0.9.1 must be installed by hand**.
Use the [USB installer](install.md#install-from-a-usb-drive).

In-app updates work only in `/data/homebrew`. If you see **In-app updates need the app
in /data/homebrew**, open the [releases page](https://github.com/abhi245y/dcord/releases), choose
the release with the version number that Dcord shows, download its zip and unzip it. Use FTP to replace `PPSA99072` where you installed Dcord.

On 0.8.2-alpha.1, 0.8.3-alpha or 0.9.0-rc.1 in `/data/homebrew`, follow these steps to get a new
version.

1. Open **Settings → About → Updates** and press **Check**.
2. When a new version is found, Dcord shows **A new version is available**.
   <kbd>Square</kbd> (**What's new**) shows the release notes. <kbd>Cross</kbd> (**Update**) starts it.
3. It downloads and unpacks in the background. <kbd>Circle</kbd> (**Hide**) lets you keep using the app.
4. At **Restart to finish**, press <kbd>Cross</kbd> (**Restart now**). The app closes; open it again to
   use the new version. The PS5 confirms *Dcord updated to {version}*.

Dcord also checks once when it starts, and offers new versions the same way. **Later** puts
the offer away.

Restarting ends a call or Go Live.

After the update, Dcord shows a system check, then **What's new** (when there is something new
to see), then Home. See [First start](first-start.md#after-an-update).

## Which releases you are offered

- On a pre-release (release candidate, alpha or beta), you are offered newer pre-releases and stable releases.
- On a stable version, you are offered stable releases only.

## Roll back

**Settings → About → Previous version → Roll back** puts back the version you had before the
last update. The app closes; open it again. Roll back stays available until the next update.

A rolled-back version is not offered again when the app starts, but **Check** offers it.

## If the new version won't open

If Dcord won't open, something is missing or the app behaves oddly, install the same
version again with [dcord-installer.elf](install.md#install-from-a-usb-drive) (recommended).
It always installs in `/data/homebrew`. After a successful install, it tries to sign the PS5
browser out of Discord for the user on screen.

If Dcord is on USB or extended storage, use [FTP](install.md#install-by-ftp) there instead. In
`/data/homebrew`, use FTP only if you can't use the installer. Replace `PPSA99072` with the
folder from the same version's zip. Your Dcord sign-in and settings stay either way.

Update messages and what to do: [Troubleshooting → Updates](../help/troubleshooting.md#updates).
