# Audio devices

Choose where you hear the call (**Output**) and which mic it uses (**Input**). They can be
different devices.

## Pick Input and Output

- In the app: in a call, choose **Audio**, then **Input device** or **Output device**.
- In a game: open the [overlay](overlay.md), then **Settings → Voice → Input** or **Output**.
- In the [Control Center menu](control-center.md): on the **Voice** page of its settings, choose
  **Input** or **Output**.

**Automatic** picks for you and shows the device in use, for example *Automatic (ddHiFi DAC)*.
If it picks the wrong one, choose yours by name.

## The choices

### TV / Controller

The PS5's own audio: the TV, or headphones plugged into the controller, and the controller's
mic. It works in games, with the controller on USB or Bluetooth. Call voices never play from
the controller's speaker, so there is no echo.

!!! note "In a game, the overlay carries this audio"
    With **TV / Controller**, the call keeps playing in games through the
    [overlay](overlay.md). If the PS5 shows **Overlay not loaded** during a call, use
    **Settings → Overlay and menus → Reload overlay**. Until then, call audio works only with the app on
    screen. The volume is the PS5's own.

### Chat audio to headphones

Your friends' voices play in the headset plugged into your controller, while game audio stays on the TV.

**How to turn it on**

1. In Dcord, set **Output** to **TV / Controller**.
2. Turn on **Settings → Voice → Chat audio to headphones**. You can also find this setting under **Settings → Voice** in the overlay.
3. In the PS5's own **Sound** settings, set **Output to Headphones** to **Chat Audio**.

**What to know**

- The [overlay](overlay.md) must be loaded.
- This setting is for a headset plugged into your controller. It does not apply to USB or Bluetooth headsets.
- If you unplug your headset, your friends' voices move to the TV. They move back when you plug it in again.
- If you hear nobody after unplugging your headset, turn off **Chat audio to headphones**.

**How to go back**

Turn off **Chat audio to headphones** to keep your friends' voices on the TV. This setting is off by default.

### USB headsets and DACs

Plug a USB headset, microphone or DAC into the PS5. A mic-only device can be Input but not
Output. See [Headsets](headsets.md#usb-headsets-and-dacs).

### Bluetooth headsets

Through a USB Bluetooth adapter plugged into the PS5. Pair it first in
**Settings → Headsets**. See [Headsets](headsets.md#bluetooth-headsets).

## Noise and echo removal

Both are experimental and on by default. While they work, the call screen shows it next to **Mic**.
Turn them off in **Settings → Voice**.

- **Noise removal** cuts fan noise, room noise and button clicks from your microphone before others
  hear you. It works best while you talk. Faint sounds can come through when you're quiet.
- **Echo removal** is for playing without a headset. It takes the voices of your call, which come out
  of the TV, out of your microphone, so others don't hear themselves. Some echo may remain, and you
  may sound a bit softer while others talk. It doesn't remove game sound. It rests while a Bluetooth
  or USB headset plays the call.
- Your voice reaches others about 0.1 seconds later.
- When the PS5 is very busy, for example while a game loads, they pause and come back by themselves.
  Others then hear your microphone as it is. If that keeps happening, they stay off until the next
  call, or until you turn them off and on.

## Game sound and the TV

With a USB or Bluetooth headset as Output, the game sound plays there too:

- **Mute TV when using a headset** (Settings → Voice, on by default) keeps the TV silent.
- **Game sound during calls** (Settings → Voice) chooses **Off**, **Lowered while talking**
  (the default) or **Full**.

## Volumes

| Setting | Where | What it changes |
|---|---|---|
| Microphone volume | Settings → Voice, or overlay Voice tab | How loud others hear you |
| Microphone sensitivity | Settings → Voice | How easily Dcord decides you are speaking |
| Call volume | Settings → Voice, or overlay Voice tab | How loud others sound to you |
| Headset volume | Settings → Voice, or overlay Voice tab | USB and Bluetooth headsets only |

For TV / Controller, use the PS5's own volume.

Problems? See [Troubleshooting → Voice](../help/troubleshooting.md#voice).
