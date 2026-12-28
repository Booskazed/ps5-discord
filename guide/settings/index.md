# Settings reference

Open Settings with <kbd>Options</kbd> on Home. Pick a section on the left, then a row. Choices open
as a dropdown; sliders move with the D-pad. The help pane on the right explains the
highlighted row.

![Settings](../screenshots/12-settings.jpg)

Most settings are saved per PS5 user and apply at once. Some are also in the
[overlay's Settings](#overlay-settings-in-a-game), so you can change them in a game.

## Account

| Setting | What it does |
|---|---|
| **Account** | The Discord account signed in for this PS5 user. Each PS5 user signs in separately. |
| **Sign out** | Signs this PS5 user out of Discord and ends the session. You then choose **Browser login** or **Scan a QR code** to sign in again. If it fails, the row says whether Discord or the core could not be reached. |
| **Quit Dcord** | Ends calls, streams and notifications, and closes Dcord. Closing with the PS button instead keeps calls and notifications running. See [Running and quitting](../guides/running-and-quitting.md). |

## Voice

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Microphone volume** | 0–200% | 100% | How loud others hear you. Join a call to see your level move as you speak. |
| **Microphone sensitivity** | 0–100% | 50% | How easily Dcord decides you are speaking. Higher picks up quieter speech, and more background noise. Start in the middle; raise it if others miss your first words. |
| **Echo removal (experimental)** | On, Off | On | For playing without a headset. Takes the call voices from the TV out of your microphone. It doesn't remove game sound. Your voice reaches others about 0.1 seconds later. Only in the app's Settings, not in the overlay or the Control Center menu. |
| **Noise removal (experimental)** | On, Off | On | Cuts fan noise, room noise and button clicks from your microphone. Your voice reaches others about 0.1 seconds later. Only in the app's Settings, not in the overlay or the Control Center menu. |
| **Call volume** | 0–200% | 100% | How loud other people sound in calls, on every output. |
| **Headset volume** | 0–100% | 100% | Volume of USB and Bluetooth headsets. For TV / Controller, use the PS5's own volume. |
| **Chat audio to headphones** | On, Off | Off | Plays your friends' voices in the headset plugged into your controller while game audio stays on the TV. See [Audio devices](../guides/audio.md#chat-audio-to-headphones). |
| **Game sound during calls** | Off, Lowered while talking, Full | Lowered while talking | Game sound in a USB or Bluetooth headset during a call. **Lowered while talking** turns the game down whenever someone speaks. **Off** plays only the call. |
| **Mute TV when using a headset** | On, Off | On | Keeps the TV silent while a USB or Bluetooth headset plays the game. Turn it off to hear the game on both. |

Input and Output are picked in the call itself. See [Audio devices](../guides/audio.md).

## Headsets

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **USB headset** | Automatic, Always, Manual, Off | Automatic | **Automatic** uses USB headsets the PS5 can't use itself. **Always** also takes headsets the PS5 supports, during calls (experimental). **Manual** uses only the device you pick (experimental). **Off** leaves USB audio to the PS5. |
| **USB headset device** | Connected USB audio devices | None | Shown in Manual mode: the USB headset Dcord uses. Plug it in, then pick it here. |
| **Bluetooth** | On, Off | | Dcord's own Bluetooth, through a USB Bluetooth adapter plugged into the PS5. The PS5's built-in Bluetooth can't carry headset audio for apps. |
| **Bluetooth headset** | Paired headsets | None | Pair and connect a Bluetooth headset. A paired headset reconnects when Bluetooth turns on. |
| **Bluetooth call mode** | High quality, Low latency | High quality | **High quality** sounds best. **Low latency** uses the headset's hands-free mode: less delay, phone-quality sound. |

How to pair: [Headsets](../guides/headsets.md).

## Go Live

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Stream quality** | 720p · 30 fps, 720p · 60 fps, 1080p · 30 fps, 1080p · 60 fps | 720p · 30 fps | Resolution and frame rate of your stream. Above 720p · 30 fps may need Nitro or a boosted server. Applies from your next stream. |
| **Bitrate** | Auto, 2–10 Mbit/s (720p), 2–20 Mbit/s (1080p) | Auto | How much data your stream uses. Auto uses 4 Mbit/s without Nitro. With Nitro, it uses 6 Mbit/s at 720p · 30 fps, 8 at 720p · 60 fps and 9 at 1080p. Lower it if viewers stutter. Applies from your next stream. |
| **Capture method** | Automatic, Remote Play | Automatic | Automatic tries the console's encoder first. If it fails, Go Live can use Remote Play once you've set it up. Choose Remote Play to use it even when the encoder works. |
| **H.265 (encoder, experimental)** | On, Off | Off | Shown with Automatic. Leave the call to turn it on. Dcord tests H.265 for a few seconds. If the test fails, the switch stays off and Go Live uses H.264. If the console's encoder has already failed on this PS5, turning it on only saves your choice and no test starts. Applies from your next stream. |
| **H.265 (Remote Play)** | On, Off | On | Shown when you choose Remote Play or when it's ready to use with Automatic. Turn it off if viewers can't play H.265. |
| **Set up Remote Play** | Checking…, Create user, Activate, Restart PS5, Pair, Ready | Depends on setup | Appears when you choose Remote Play or the console refuses to start its encoder. Follow the guide to set up a second local PS5 user named `dcord-live-dummy`. When it says Ready, this row opens your pairings. |
| **Manage pairings** | Open | | Opens your Remote Play pairings. Shown during setup if at least one PS5 user is already paired. |

H.265 can give a sharper picture at the same bitrate. Viewers need the Discord desktop
app or a phone that can play H.265. Discord's website may show an error instead of the
stream. If the stream never loads for them, turn off H.265 for your capture method and
start the stream again.

To run the checks again, open **Settings → About → System check** and choose
**Check again**. It also tests the console's encoder if the encoder is not known to work yet.

See [Go Live](../guides/go-live.md).

## Overlay and menus

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Overlay** | On, Off | On | Loads the overlay: the speaker card, the live badge, TV / Controller call audio in games, and the overlay menu. Turning it on reloads the home screen once. The row shows whether it is loaded. |
| **Overlay menu** | On, Off | Off for new users, On if you updated | The panel over the game for your call, chat, mentions, rooms and settings. When it is off, the overlay button goes to the game, while the speaker card, live badge and call audio still work. **Overlay button** and **Button hold time** are then hidden. This switch is also in the Control Center menu's Settings, under Overlay. |
| **Overlay button** | Hold Options, Custom buttons | Hold Options | How you open the overlay menu in a game: hold Options, or a combo of 2 or more buttons. Record a combo in the overlay: **Settings → Overlay → Record combo**. |
| **Button hold time** | 0.3–1.5 s | 0.6 s | How long to hold the overlay button before the menu opens. Longer avoids opening it by accident. |
| **Speaker card** | Off, While someone talks, Always | While someone talks | A small card showing who is talking while the overlay menu is closed. |
| **Card style** | Full, Compact, Avatar only | Full | Choose what appears on the speaker card. At the top and bottom middle it always shows only avatars. |
| **Background opacity** | 100%, 75%, 50%, 25%, None | 100% | Change the background behind speakers. Names and avatars stay visible. |
| **Speaker card position** | Top left, Top right, Bottom left, Bottom right, Middle left, Middle right, Top middle, Bottom middle | Top right | Where the speaker card sits on screen. At the top and bottom middle, it shows only avatars, in one row. |
| **Live badge position** | Top middle, Bottom middle | Bottom middle | Where the live badge sits while you stream. |
| **Load when Dcord starts** | On, Off | On | If the overlay isn't loaded when Dcord starts, the home screen reloads once to load it. |
| **Reload overlay** | Button | | Reloads the home screen to load the overlay again. Use it if the overlay stops responding. A running game keeps running. |
| **Control Center menu** | On, Off | On | Adds a Dcord icon to the PS5 Control Center. It opens a menu for your call, rooms, messages, streaming and settings without leaving your game. It works by itself, also with **Overlay** off. |

See [The overlay](../guides/overlay.md).

## Notifications

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **DMs and mentions** | On, Off | On | Banners and PS5 notifications for direct messages and @mentions. Chats you muted in Discord stay quiet. |
| **Server messages** | Off, Follow Discord, All messages | Follow Discord | Messages in servers that don't mention you. **Follow Discord** uses each server's setting from your account. **All messages** notifies for every one. |
| **Notifications while gaming** | On, Off | On | PS5 notifications when a game or another app is in front of Dcord. Inside Dcord, banners show instead. |
| **Notifications while streaming** | On, Off | Off | PS5 message and call notifications and message cards during your stream. Off hides them, but viewers still see chats open in Dcord or its overlay, and, while Dcord is open, recent conversations on Home and caller names. |
| **Quiet hours** | Off, 22:00–07:00, 23:00–08:00, 00:00–08:00, 21:00–06:00 | Off | No sounds and no PS5 notifications during these hours. Banners inside Dcord still show. |

See [Notifications](../guides/notifications.md).

## Sounds and controls

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Language** | Automatic, English, Spanish, French, German, Italian, Brazilian Portuguese, Polish, Russian, Turkish | Automatic | Sets the language of the app, the overlay and the Control Center menu. Automatic follows the PS5's language, or uses English if that language is not listed. Changes at once. |
| **Navigation sounds** | 0–100% | 70% | Sounds for moving around, selecting and going back. |
| **Notification sounds** | 0–100% | 80% | Sounds for calls, banners and other alerts. |
| **Reduce motion** | On, Off | Off | Fewer and shorter animations. |
| **Swap Cross and Circle** | On, Off | Off | Circle selects and Cross goes back, as on some PS5 setups. |

The languages other than Spanish, and the Spanish texts added since the first contribution, are machine translations that native speakers have not checked yet. Corrections are welcome, and [Translating Dcord](../help/translating.md) explains how to send them.

## Privacy

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Share game activity** | On, Off | On | Shows the PS5 or PS4 game, homebrew app or PS2 game (in the PS5SX2 emulator) you are playing on your Discord profile, with its cover and PlayStation above it. See [Homebrew metadata](../guides/homebrew-metadata.md). |
| **Game cover source** | Discord first, Patch sites first | Discord first | Chooses whether Dcord looks for your game's cover in Discord's game list or on the patch sites (prosperopatches.com, or orbispatches.com for PS4 games) first. If the first place has no cover, the others are asked, with the PlayStation Store last for PS5 games. The row shows while Share game activity is on. |
| **Data on this console** | Info | | Dcord keeps your sign-in (encrypted, per PS5 user), your settings and its logs in `/data/dcord`. Share only the logs folder when reporting a bug. |

## Appearance

| Setting | Choices | Default | What it does |
|---|---|---|---|
| **Theme** | 38 themes | Dcord | Colours the app, in-game overlay and, while Dcord is in front, the controller light bar. **Appearance** opens a full page, with a live preview of six screens above the themes. Themes show when highlighted; <kbd>Cross</kbd> keeps, <kbd>Circle</kbd> goes back. Each has its own painting (the standard theme has several); pieces stand in for servers, voice rooms and people without a picture. Real Discord avatars, icons, banners and the live badge don't change. Saved per PS5 user; your Discord account and other devices aren't affected. |

See [what every theme looks like](../themes/index.md).

The list has three groups: **Dcord**, **Solid** and **Colour blends**. The light themes are Daybreak and Pocket Green (Dcord), Light (Solid), and Sea Glass, Marmalade, Morning Mist, Tea Garden, Vineyard, Hydrangea, Boardwalk and Sandstone (Colour blends); all the others are dark.

## About

| Row | What it does |
|---|---|
| **Version** | The installed version. Include it in bug reports. |
| **Updates** | Checks Dcord's releases on GitHub. If Dcord is in `/data/homebrew`, an update downloads in the background and installs when you restart Dcord. See [Updating](../start/updating.md). |
| **System check** | Checks your console account, app files, date and time, network and storage. Choose **Check again** to repeat all the checks. It also tests the Go Live encoder if the encoder is not known to work yet. |
| **What's new** | Shows the What's new page again. See [First start](../start/first-start.md#after-an-update). |
| **Release notes** | Shows the smaller changes and fixes in this version. |
| **Getting started** | Opens the [Getting started](../start/first-start.md#getting-started) page again. |
| **Previous version** | Puts back the version you had before the last update. Shown until the next update. |
| **License**, **Source**, **Emoji** | AGPL-3.0; the source on GitHub; emoji artwork by Twemoji under CC-BY 4.0. |

## Overlay settings in a game

The overlay has its own short Settings, opened with <kbd>Options</kbd> while the overlay menu is
open. Its tabs (switch with <kbd>L1</kbd> / <kbd>R1</kbd>):

| Tab | Rows |
|---|---|
| **Voice** | Mic volume, Call volume, Headset volume, Chat audio to headphones, Input, Output |
| **Go Live** | Stream quality |
| **Overlay** | Overlay button, Record combo, Button hold time, Speaker card, Card position, Badge position |
| **Alerts** | DMs and mentions, Server messages, Alerts while gaming, Quiet hours |
| **Headset** | Call quality (the Bluetooth call mode) |

These are the same settings as in the app, with shorter names. A change in one shows in the
other. <kbd>Triangle</kbd> shows the help for the highlighted row.

## Settings in the Control Center menu

The Control Center menu has settings for Voice, Go Live, Overlay and Alerts. These are the same
settings as in the app, so a change in one shows in the other. Status is available separately in
the menu. It sets how others see you: Online, Idle, Do Not Disturb or Invisible. Your status
applies to your entire Discord account on every device. The menu tells you if Dcord can't save
your status. Learn more in [The Control Center menu](../guides/control-center.md).

The Voice page also has "Chat audio to headphones", "Input" (the microphone the call uses) and
"Output" (where you hear the call). The Input and Output lists show the devices that are connected,
such as Automatic, TV / Controller, a connected Bluetooth headset and USB audio devices. If you pick
a device and the menu has noticed that it is gone, the choice is not saved and the menu tells you
so. TV / Controller and "Chat audio to headphones" need the overlay to be loaded.
