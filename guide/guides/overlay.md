# The overlay

The overlay puts your call on top of any game: who is talking, mute and deafen, audio devices,
Go Live, chat and mentions. The overlay is on by default, but the overlay menu is off for new
users.

![The overlay](../screenshots/14-overlay-call.jpg)

## Open and close it

If the overlay menu is off, turn it on first. The **Overlay menu** row only shows while
**Overlay**, on the same page, is on. So under **Settings → Overlay and menus**, turn on
**Overlay** first if it is off, then **Overlay menu**.

- **Hold <kbd>Options</kbd>** in a game for about half a second. The hold time is in
  **Settings → Overlay and menus → Button hold time**.
- Or use your own button combo (below).
- <kbd>Circle</kbd> closes it.

## The tabs

Switch tabs with <kbd>L1</kbd> / <kbd>R1</kbd>.

### Call

Mute, deafen, Go Live (or **Stop**) and **Leave**, plus who is in the call and the call timer.
<kbd>Cross</kbd> selects.

### Chat

Read and write in the call's chat, or another chat.

![Overlay chat](../screenshots/15-overlay-chat.jpg)

- <kbd>Triangle</kbd> (**Type**) opens the keyboard. <kbd>R2</kbd> jumps to the latest message.
- <kbd>Square</kbd> (**Chats**) opens the chat picker. **Auto** follows the call or the chat open
  in the app.

### Mentions

Messages that mention you. <kbd>Cross</kbd> (**Read**) expands one; from there, **Chat** opens it.

### Rooms

Join a voice room without leaving your game. Rooms with people in them come first,
followed by other rooms you can join. Select a room and press <kbd>Cross</kbd>.

If you're already in a call, **Switch calls?** shows both rooms and their servers.
Choose **Stay** to keep your current call or **Switch** to join the other room.

## Speaker card and live badge

With the menu closed, a small **speaker card** shows who is talking.

![Speaker card](../screenshots/16-overlay-speaker.jpg)

- **Speaker card**: **Off**, **While someone talks** (default) or **Always**.
- **Card style**: **Full** (default), **Compact** or **Avatar only**.
- **Background opacity**: Goes from 100% to none.
- **Speaker card position**: Put the card in any corner or at the middle of any side. The default is top right. At the top and bottom middle it shows only avatars, in one row.
- **Live badge position**: Choose **Top middle** or **Bottom middle** (default). When your stream starts, or comes back after breaking off, a small dark notch grows out of that screen edge and says "You're live" with a red live symbol. After about five seconds, the notch shrinks to a red light at the same edge of the screen, and the light stays there while you stream.

![Card settings and positions in the Control Center](../screenshots/control-center/card-position.webp)

**Card style** and **Background opacity** are in Dcord's **Settings → Overlay and menus** and in the
Control Center menu, not in the overlay's own Settings. The others are in
**Settings → Overlay and menus**, and in the overlay's own Settings.

## Overlay settings in a game

Press <kbd>Options</kbd> with the overlay open to show its Settings. Tabs: **Voice**, **Go Live**,
**Overlay**, **Alerts** and **Headset**. <kbd>Triangle</kbd> shows help for the highlighted row.

![Overlay settings](../screenshots/17-overlay-settings.jpg)

The full list: [Settings reference](../settings/index.md#overlay-settings-in-a-game).

## Use your own button combo

1. Open the overlay, then its Settings (<kbd>Options</kbd>), then the **Overlay** tab.
2. Choose **Record combo**.
3. Hold 2 or more buttons together for 2 seconds. Touchpad counts.
   Holding <kbd>Circle</kbd> alone cancels.
4. **Overlay button** switches to **Custom buttons**.

An empty or one-button combo falls back to **Hold Options**.

## If the overlay isn't there

- During a call, the PS5 shows **Overlay not loaded**.
- Use **Settings → Overlay and menus → Reload overlay**. The home screen reloads; a running game keeps
  running.
- **Load when Dcord starts** reloads the home screen by itself when Dcord starts without the
  overlay.

!!! note
    You can load nexHEN 1.10 before or after Dcord. It's the only nexHEN version we have
    tested, so we don't know how newer ones work with Dcord. **Load OnionHEN 0.9 beta before
    opening Dcord**, because loading it afterwards can freeze the PS5.

Problems? See [Troubleshooting](../help/troubleshooting.md#voice).
