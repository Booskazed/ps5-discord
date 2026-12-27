# Updating

Dcord updates itself from this project's GitHub releases. It installs only releases signed
with the project's keys.

## Update from inside the app

Coming from 0.6 or earlier? If you see **v0.9.1 must be installed by hand**,
[install it by hand once](from-0.6.md).

In-app updates work only in `/data/homebrew`. If you see **In-app updates need the app
in /data/homebrew**, open the [releases page](https://github.com/abhi245y/dcord/releases), choose
the release with the version number that Dcord shows, download its zip and unzip it. Use FTP to replace `PPSA99072` where you installed Dcord.

On 0.8.2-alpha.1, 0.8.3-alpha or 0.9.0-rc.1 in `/data/homebrew`, follow these steps to get a new
version. If 0.8.2 or 0.8.3 says **Could not reach GitHub**, press **Check** again.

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
