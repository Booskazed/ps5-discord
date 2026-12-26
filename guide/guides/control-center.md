# The Control Center menu

The Control Center menu lets you use Dcord for your call, rooms, messages, streaming and
settings without leaving your game.

![The Dcord Control Center menu open on the home screen](../screenshots/control-center/menu.webp)

## How to open it

The Dcord icon appears about 15 seconds after Dcord starts. It takes longer if the overlay has
to load first.

1. Press the <kbd>PS</kbd> button.
2. Go to the bottom row.
3. Select the Dcord icon, which is the first one on the left. With nexHEN, it is right after
   nexHEN's icon.
4. Press <kbd>Cross</kbd>.

Press <kbd>Circle</kbd> to go back. On the first page, <kbd>Circle</kbd> closes the menu.

![The bottom row of the Control Center with the Dcord icon selected](../screenshots/control-center/icon.webp)

The Dcord icon in the bottom row of the Control Center is a speech bubble that shows a smiling
face when you are not in a call, a microphone when you are in one, a crossed-out microphone
when you are muted, or a crossed-out headset when you are deafened. The round badge at the top
right shows your status: Online, Idle, Do Not Disturb or Offline, where Offline can also mean
that you are Invisible or that Dcord is not running. While you stream in a call, you see a red
badge with a broadcast symbol there instead.

## What each page does

**First page during a call:** You can see your call, use Mute, Deafen, Go Live (or Stop while
you are live) and Leave, or open Rooms, Messages and Settings.

**Voice Chat:** Choose your call to set the volume of each person, the Call Volume and the Mic
Volume.

![The call page in the Control Center menu](../screenshots/control-center/voice.webp)

**Rooms:** This page has "Live now" (voice rooms with people in them), "Group calls" and
"Servers". Choose a server to see its voice channels, or choose a room to join it. Press
<kbd>Square</kbd> to jump to the next section.

![The Rooms page with voice rooms, group calls and servers](../screenshots/control-center/rooms.webp)

**Messages:** You can open recent chats, Friends and Servers. In a chat, you can read messages,
load older ones, and write a message with the PS5 keyboard. Submit it with the keyboard, or
choose Send.

![A chat open in the Control Center menu](../screenshots/control-center/chat.webp)

**Go Live:** You can only go live from a call, so join a room first and then choose Go Live on
the first page. Set the Stream quality and Bitrate, then choose Start Streaming. You cannot
change these two settings while you are live.

**Settings:** Voice, Go Live, Overlay and Alerts have the same settings as in the app. Status is
available separately in the menu. Learn more in [The overlay](overlay.md), [Go Live](go-live.md) and the
[Settings reference](../settings/index.md).

## How to turn it off

The menu is on by default.

1. Open Settings in Dcord.
2. Go to **Settings → Overlay and menus → Control Center menu**.
3. Turn the switch off.

The icon disappears after a few seconds. Turn the switch on again to bring it back.

![The Control Center menu switch in Dcord's Settings](../screenshots/control-center/setting.webp)

## What to know

- Dcord must be running. If it is not, the menu says Offline, and you need to open the Dcord
  app to start it.
- The menu works even when the overlay is turned off.
- If the home screen restarts, the icon comes back by itself.
- Record combo is not in the menu. Record combos in the overlay only.
- The Rooms page lists up to 300 rooms, with rooms that have people in them first. Use the app
  or the overlay to see the rest.
- You cannot use reactions in the menu.
- Names and messages in scripts such as Malayalam, Hindi or Hebrew are drawn by Dcord and
  can be read. Some decorative letters and symbols in names can still show as empty boxes.
- So far, the menu has only been tested on firmwares 13.00 and 14.42.
- The menu was tested with nexHEN v1.10 on firmware 13.00. Both icons work whether you load
  nexHEN before or after the menu. Other versions of nexHEN have not been tested.

## If the icon isn't there

- Check that Dcord has been started.
- Wait at least 15 seconds, or longer if the overlay has to load first.
- Check that **Settings → Overlay and menus → Control Center menu** is on.
- If the menu fails to stay loaded twice, Dcord turns it off and tells you. You can turn it on
  again in Settings.
- The logs for the menu are called `menu-loader.log` and `menu-worker.log`.

Problems? See [Troubleshooting](../help/troubleshooting.md).
