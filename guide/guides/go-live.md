# Go Live

Go Live streams your screen and game sound into the call, end-to-end encrypted.
With **Capture method** set to **Automatic**, Dcord tries the console's own video encoder
first. If the PS5 refuses to start it, Dcord can switch to Remote Play.

## Set up Remote Play

The console's encoder needs no pairing. Remote Play needs a one-time setup.

1. Leave the call. After the PS5 refuses to start its encoder, choose **Set up Remote Play**
   in **Settings → Go Live** or **Settings → About → System check**. To set it up before
   that happens, choose **Remote Play** under **Capture method** in **Settings → Go Live**.
2. Follow the guide to create a second local PS5 user named `dcord-live-dummy` and
   activate it without signing in to PSN.
3. Restart the PS5 once and follow the pairing steps.

You keep using your own game, controller and Discord account. Choose **Automatic** to try
the console's encoder first, or **Remote Play** to use it even when the encoder works.

After an encoder refusal, **Automatic** keeps using Remote Play until **Check again** in
**System check** succeeds or Dcord gets new encoder settings for your firmware.

## Start and stop

1. Choose **Stream quality** in **Settings → Go Live**. **Bitrate** defaults to **Auto**.
   720p · 30 fps is recommended. Higher qualities may need Nitro or a boosted server.
   Dcord asks before using one because the stream may lag or fail for viewers.
2. Join a voice room, DM call or group call, then choose **Go Live**.
3. It shows **Going live…**, then **Live**. Open your game. The overlay's live badge shows the status.
4. Choose **Stop live** in the room, or **Stop** in the overlay. Leaving the call also stops the stream.

## H.264 or H.265

The console's encoder uses H.264 by default. With **Capture method** set to **Automatic**,
leave the call and turn on **H.265 (encoder, experimental)** to try H.265. Dcord tests it
for a few seconds. If the test fails, it keeps using H.264. If the console's encoder has already
failed on this PS5, turning it on only saves your choice and no test starts.

**H.265 (Remote Play)** is on by default. This switch appears when you choose **Remote Play**
or when Remote Play is ready to use with **Automatic**.

Viewers need the Discord desktop app or a phone that can play H.265. Discord's website
may show an error instead of the stream. If the stream never loads for them, turn off
H.265 for your capture method and start the stream again.

## Things to know

- Viewers see the whole screen, including menus and any alert on screen.
  **Notifications while streaming** is off by default (**Settings → Notifications**), which
  hides PS5 notifications from Dcord about messages and incoming calls, and its message
  cards. Viewers can still read chats open in Dcord or its overlay. While Dcord is open,
  they can also see the recent conversations on Home and a caller's name.
- Protected apps or scenes can show a black picture.
- The stream keeps going through the screen change when a game starts. It pauses while the
  display is in a mode it cannot capture, and resumes after.
- If the stream ends, the room says why.
- Some games stutter slightly at 30 fps; try 60 fps if your account allows it.
- A wired network connection helps.

## Other firmwares

Go Live with H.264 was tested on **4.03**, **13.00** and **14.42**. H.265 on the
console's encoder was tested in Dcord only on **13.00**. Other **14.xx** versions get
the same encoder settings as **14.42** but haven't been tested on a console.

On other firmwares, Dcord has encoder settings or looks for them. On 13.60 the first
Go Live can take a few seconds longer to start. Dcord saves the working settings.

On another firmware? Please try it and [report how it went](../help/logs-and-bugs.md),
with the firmware, game, display mode and quality.

Problems? See [Troubleshooting → Go Live](../help/troubleshooting.md#go-live).
