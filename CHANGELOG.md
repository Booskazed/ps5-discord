# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org) as described in [ROADMAP.md](ROADMAP.md).

## [Unreleased]

## [0.9.2] - 2026-12-29

Dcord is unofficial and is not affiliated with Discord or Sony.

### How to get it

- On 0.8.2-alpha.1 or later in `/data/homebrew`, open **Settings → About → Updates → Check**. If
  0.8.2 or 0.8.3 says **Could not reach GitHub**, press **Check** again.
- On 0.6 or earlier, install 0.9.2 by hand once. 0.5 and 0.6 say so: **v0.9.2 must be installed by
  hand**. Use one of the installers (recommended): `dcord-installer.elf` with the zip on a USB
  drive, `dcord-installer-online.elf` with internet, or `dcord-installer-offline.elf` without
  internet. Use FTP if you can't use an installer. New users do the same. Get it from the [release
  page](https://github.com/abhi245y/dcord/releases/tag/v0.9.2). Your sign-in and settings stay.
- If Dcord is on USB or extended storage, update by FTP there.
- If you sign in with 0.9.2 and later go back to 0.9.1, you may have to sign in again. If you only
  update and go back without signing in again, this does not affect you.

### Added

- **QR sign-in**: If Discord asks for a captcha after you approve the login on your phone,
  Dcord now shows it in a window over the app. Before, you had to use **Browser login**.
  You complete the check yourself. Sometimes it passes without a puzzle. Dcord does not
  solve or skip captchas. Tested with a real captcha on one PS5 with firmware 14.42 so far.
- **Game cover source**: In **Settings → Privacy** you can now choose whether Dcord looks for your
  game's cover in Discord's list or on the patch sites first. A change also applies to the game
  you're playing. Thanks to [Saanicc](https://github.com/Saanicc) (#169).
- **Homebrew and PS2 games in your status**: **Share game activity** now finds covers for homebrew
  apps, and shows the name and cover of a PS2 game running in PS5SX2. If no other source knows an
  app, Dcord downloads a public homebrew list from GitHub, at most once a day. Turning off **Share
  game activity** stops all of this. Thanks to [Saanicc](https://github.com/Saanicc) (#182).

### Changed

- **Browser login**: It opens the PS5's web browser on Discord's website, where you sign in and then
  close the browser yourself. Dcord now gets its own sign-in from Discord instead of using the
  browser's. Before it is saved, Dcord asks **Is this your account?**
  If you signed in with the browser before 0.9.2 and Dcord keeps signing you out, sign out once in
  Dcord and sign in again. The browser then asks for your password again.
- **New sign-ins**: Dcord now uses the same browser name as the PS5's own browser from start to
  finish when it talks to Discord. Before, Dcord used a sign-in from the PS5's browser under a
  different browser name, and Discord could end it. Dcord leaves saved sign-ins that still work
  alone. Thanks to [skrimming](https://github.com/skrimming) for finding this and sending a change
  for it (#185).
- **New sign-in page**: When you're signed out, the sign-in page now shows two large choices,
  **Browser login** and **Scan a QR code**.
- **Quit on the sign-in pages**: You could not quit Dcord while you were signed out. Every sign-in
  page now shows **Quit**: press Triangle and confirm.
- **Two internet connections**: If Discord refuses a browser login because your network uses two
  internet connections at once, Dcord now sends the PS5's browser back to Discord for a new sign-in
  code up to twice without you having to type anything again. If it still fails, Dcord explains what
  may have gone wrong and suggests **Scan a QR code**.
- **Sign-in notices**: Dcord now tells you when Discord ended your saved sign-in, when Discord refuses
  everything Dcord asks for, and when the PS5's clock is off by more than five minutes.
- **Blocked networks**: If a network blocks Discord, Dcord now tries a second way to connect, but only
  after the usual one failed. For this it asks Cloudflare or Google for Discord's address, and keeps
  doing so for up to ten minutes if it works. This does not change the PS5's own web browser.
- Update libdave to 1.2.2.

### Fixed

- **Frozen home screen**: Very rarely, adding Dcord's menu and overlay went wrong shortly after
  Dcord started, and the home screen stood still until you restarted the PS5. Dcord now copes with
  the most likely cause. If the home screen could still be stuck, Dcord closes it and the PS5 opens
  it again by itself.
- **Browser closing during sign-in**: Shortly after starting, Dcord sometimes reloaded the PS5's
  home screen to load or update its overlay or Control Center menu. This closed the browser in the
  middle of a sign-in. Dcord now leaves the home screen alone while you're signed out. If a reload
  is needed after the sign-in, it waits until any game or call has ended.
- **Empty chats**: If Discord has ended your saved sign-in, Dcord now shows the sign-in page instead
  of opening with empty chats. If you're in a call or using Go Live, Dcord waits until you're done.
- **Unfinished sign-ins**: If you quit at **Is this your account?**, Dcord first ends that sign-in
  at Discord. If a sign-in finishes just as another PS5 user takes over, Dcord does not save it.
- **Refused new sign-ins**: If Discord refuses a sign-in you just made, Dcord now waits a few seconds
  and tries once more, and the sign-in page tells you if it is refused again. Dcord's log now also says
  when and why you have to sign in again.
- **Signed out stays signed out**: After you signed out, Dcord could sign in again with an old 0.6
  sign-in that the update could not move. Now you stay signed out, and another PS5 user's sign-in
  is not touched.
- **Account switch while sending**: If you switched Discord accounts just as you sent, edited,
  deleted or reacted to a message in the app or the Control Center menu, it could happen from the
  other account. Dcord now does not send it in that case (calls, your status and signing out are not
  part of this fix).
- **Missing game icons**: Games that Discord lists without an icon, such as GTA VI, show their
  icon again in your status (#177).
- **Icon search retries**: If the search for a game's icon fails because of the connection, Dcord
  now tries again a few times during the next half hour. Before, the icon stayed missing until you
  restarted Dcord.
- **Late picture on your stream**: When the first person started watching your Go Live, the picture
  could sometimes arrive about 3 seconds after the sound. Dcord now asks for the first picture at
  the right moment, and asks again after half a second if none has come.
- **Second viewer in Go Live**: When another person joined a stream that already had a viewer, they
  could wait up to 3 seconds for the first picture. Dcord now asks for a new picture for them right
  away, and again after half a second if none has gone out. This was tested on a computer only, not
  with two people watching at the same time.
- **USB installer**: If an earlier install was cut short, the USB installer stopped with **previous
  backup needs attention**. Now it sorts that out by itself, like the online and offline installers.
- **Open chats are marked as read**: Messages that arrive while their chat is open are now marked as
  read, as long as Dcord is in front, the newest message is visible and nothing covers the chat. This
  does not happen if no button has been pressed for five minutes.
- **Muted chats and the Messages number**: Muted direct chats no longer add to the red number at
  **Messages** in the Control Center menu.
- **"Voice lost" after a failed join**: Closing the "Couldn't join" card now also removes "Voice
  lost" from the top of the screen. Before, it stayed until you joined another room, pressed Leave
  or quit Dcord, even though you had never been in a call.
- **Empty frame on Home**: When the last online friend went offline while a friend was selected, an
  empty selection frame stayed on the friends row. The selection now moves to the tabs at the top.
- **Calls in group chats without a title**: In a call in a group chat without a title, Dcord named
  only one person of the group. It now names everybody in it.
- **Styled letters in the Control Center menu**: Names of channels, servers, categories and games,
  and message text, showed empty boxes when they used styled letters, such as bold or fancy Unicode
  letters. They now show in normal letters.
- **Cross button symbol on message actions**: In the app, the Cross button symbol always stood
  beside "Reply", even when another action was selected. It now stands beside the selected action.

## [0.9.1] - 2026-12-27

Dcord 0.9.1 is the first normal release of the 0.9 line, and for people who come from 0.8.3-alpha
or earlier, everything under 0.9.0-rc.1 below belongs to it.

### How to get it

- On 0.8.2-alpha.1, 0.8.3-alpha or 0.9.0-rc.1 in `/data/homebrew`, open
  **Settings → About → Updates → Check**. If 0.8.2 or 0.8.3 says **Could not reach GitHub**,
  press **Check** again.
- On 0.6 or earlier, install 0.9.1 by hand. 0.5 and 0.6 say so: **v0.9.1 must be installed by
  hand**. Use the USB installer (`dcord-installer.elf`, recommended), or FTP if you can't use it.
  New users do the same.
  Get it from the [release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.1).
  Your sign-in and settings stay.
- If Dcord is on USB or extended storage, update by FTP there.
- If Dcord won't open or something looks wrong after updating, reinstall the same version
  with `dcord-installer.elf` (recommended) or copy it again by FTP.

### Added

- **PlayStation on your profile**: Your Discord profile now says you are playing on PlayStation,
  above the game's name, for PS5 and PS4 games. It is part of **Share game activity**. Switch that
  off and nothing is shared. Thanks to [Saanicc](https://github.com/Saanicc) (#166) for the idea
  and the first code.

### Fixed

- **Noise and echo removal notice**: The one-time notice that both are on could be used up without you seeing it, if the PS5 home screen came up at that moment. Now it comes again if it was hardly on screen.
- **Message when removal switches off**: If noise or echo removal switched itself off in a call, Dcord always blamed a busy PS5, even when that wasn't the reason. Now it only says that it isn't running and how to try again.
- **Echo removal memory**: Echo removal now needs half as much memory to start. If there is too little, it stays off and your call goes on.

## [0.9.0-rc.1] - 2026-12-27

Dcord 0.9.0-rc.1 is the release candidate for the next big version of Dcord.

- **Go Live on all firmwares**, with the PS5's own encoder, or Remote Play as the fallback with a
  walkthrough in the app.
- **Control Center menu**: join calls, read messages and start Go Live without leaving your game.
- **H.265** for sharper streams at the same bitrate.
- **Volume for each person**, from 0 to 200%.
- **Chat audio to headphones** on the controller while the game stays on the TV.
- **Noise removal (experimental)** cuts fan noise, room noise and button clicks from your
  microphone.
- **Echo removal (experimental)** for playing without a headset, so friends don't hear themselves
  from your TV.
- **38 colour themes**.
- **Menus in nine languages**.
- **New ways to catch up** on messages and mentions.

Dcord is unofficial and is not affiliated with Discord or Sony.

### How to get it

- This release candidate was installed by hand from its [release page](https://github.com/abhi245y/dcord/releases/tag/v0.9.0-rc.1),
  with the USB installer (recommended) or by FTP. For the current release, see 0.9.1 above.

The installer always installs in `/data/homebrew`. After a successful install, it tries to sign
the PS5 browser out of Discord for the user on screen.

### Added

- **More firmware versions**: Added Go Live support for 4.03 and 14.xx, including starting Dcord and the installer on 14.23, 14.40 and 14.42. On 14.xx this also covers loading the overlay, detecting games and streaming. The encoder settings for all supported firmwares come with the app, H.265 included, so no download is needed. Dcord can download newer encoder settings without an app update.
- **Go Live through Remote Play**: With **Capture method** set to **Automatic**, Dcord tries the console's encoder first. If the PS5 refuses it, Go Live can switch to Remote Play, even while a stream is starting. You can also choose Remote Play yourself.
- **Set up Remote Play**: After the first refusal, open the guide from **System check** or **Settings → Go Live**. It takes you through creating a second local PS5 user named `dcord-live-dummy`, activating it without a PSN sign-in, restarting once and pairing. You keep your game, controller and Discord account. Once set up, Dcord keeps using Remote Play after an encoder refusal until **Check again** succeeds or new encoder settings arrive for your firmware.
- **Control Center menu**: A new Dcord icon in the PS5 Control Center opens a menu for your call, rooms, messages, streaming and settings without leaving your game. It is on by default. The icon shows whether you're in a call, muted or deafened, with a badge for your Discord status or a red one while you're live.
- **H.265**: A video format that the Discord desktop app and some phones can play. **H.265 (Remote Play)** is on by default. **H.265 (encoder, experimental)** is off by default. Turning it on tests it for a few seconds. If the test fails, Dcord tells you why and keeps using H.264. If the console's encoder has already failed on this PS5, turning it on only saves your choice and no test starts. It remembers a successful test on that firmware.
- **Per-person volume and mute**: Press Up on the call screen, choose a person and open **Volume**, or select them in the overlay's **Call** tab. Set their volume from 0 to 200% or choose **Mute for me**. Dcord remembers both for each PS5 user. Nobody else in the call is affected.
- **Chat audio to headphones**: Hear your friends through a headset plugged into the controller while game sound stays on the TV. Set Dcord's **Output** to **TV / Controller** and the PS5's **Output to Headphones** to **Chat Audio**. The overlay must be loaded. Unplug the headset and voices move to the TV. Plug it back in and they move back.
- **Noise removal (experimental)**: Cuts fan noise, room noise and button clicks from your microphone before others hear you. It works best while you talk. Faint sounds can come through when you're quiet. It is on by default, also for people who update. Turn it off in **Settings → Voice**. Your voice reaches others about 0.1 seconds later. When the PS5 is very busy, it can pause. The call screen shows when it works.
- **Echo removal (experimental)**: For playing without a headset. It takes the voices of your call that come out of the TV out of your microphone, so others don't hear themselves. It doesn't remove game sound. Some echo may remain, and you may sound a bit softer while others talk. It rests while a Bluetooth or USB headset plays the call. It is on by default, also for people who update. Turn it off in **Settings → Voice**. Your voice reaches others about 0.1 seconds later. When the PS5 is very busy, it can pause. The call screen shows when it works.
- **Themes**: 38 colour themes under **Settings → Appearance**, with a live preview of six screens. Your choice applies to the app, the overlay and the controller's light bar while Dcord is in front. It is saved for your PS5 user and leaves your Discord account's theme alone.
  - Servers, voice rooms and people without a picture of their own get stock pictures made from one large abstract painting for each theme. The default Dcord theme keeps its painted scenes and gets eight new ones.
  - The theme also colours buttons, switches, sliders and names in chat in Dcord's Control Center menu. The menu keeps the PS5's own dark background and, with the default theme, its usual blue.
- **Languages**: Dcord's menus, in-game overlay and Control Center menu can now be shown in English, Spanish, French, German, Italian, Brazilian Portuguese, Polish, Russian and Turkish. Dcord follows the PS5's language by default, or uses English if that language isn't one of these. Change **Language** at any time in **Settings → Sounds and controls**.
- **Latest messages**: A column on the right of the server page is always visible. Your newest unread mention is at the top, with a small stack when there are more. Below it are up to 50 messages Dcord already has from that server, newest first. Press Cross on a message or mention to open its channel at that message. New messages come in at the top without moving the list while you're reading older ones.
- **Mentions**: The new **Mentions** layout on Home shows the list on the left and the selected mention on the right. You can see its picture, the message it answers and the messages around it when that chat is already loaded. Unread mentions stand out in a different colour. Press Cross to open the chat at that message.
- **First start**: New users get a Welcome page, a system check, sign-in, a theme choice and **Choose your menus**, with a switch for the Control Center menu and the overlay menu.
- **System check**: Before sign-in, Dcord checks your console account, the app's files, the date and time, the network and storage. It lists problems first and tells you what to do. If only QR sign-in is blocked, you can still sign in with the browser. Problems with call audio, sound in Dcord, the overlay or a headset show as warnings and don't block sign-in.
- **What's new**: Shows once after an update, after the system check. Both pages open again from **Settings → About**.
- **Release notes**: Lists the smaller changes and fixes in this version. Open it from **What's new** or **Settings → About**.
- **Getting started**: An optional page of up to six cards for setting up headsets, Go Live, notifications, the speaker card, chat audio and game activity. Each card shows your current choice and opens its setting. Also in **Settings → About**.
- **Discord status**: The status you pick in the Control Center menu is saved to your Discord account, so it applies on your other devices too. Dcord follows changes you make there. If Discord doesn't confirm a change, the menu tells you and shows your actual status again.
- **Overlay menu**: Turn the panel over the game on or off. The speaker card, live badge and call audio still work without it. It is off for new users and stays on for people who update.
- **Rooms in the overlay**: Join a voice room without leaving your game. Rooms with people in them come first, followed by other rooms you can join. Before switching calls, Dcord shows both rooms and their servers and asks you to confirm.
- **Group chats and calls**: Group chats stay in **Recent**, unread first, with their names and the people in them. Press Square to join a call. Running group calls also appear at the start of **Live rooms**. Joining from there never starts a new call or rings anyone.
- **Audio devices in the Control Center menu**: The **Voice** page now has **Chat audio to headphones**, **Input** and **Output**. Pick your microphone and where you hear the call. **Automatic** shows the device in use.
- **Speaker card**: Choose **Full**, **Compact** or **Avatar only** and set the background from fully opaque to none, in the app or the Control Center menu. The card can now sit in the middle of any side as well as in the corners. At the top and bottom middle it shows only avatars, side by side in one row. Move it back and your chosen style returns.
- **Go Live encoder check**: Choose **Check again** in **Settings → About → System check** to repeat all the checks. It also tests the PS5's video encoder if the encoder is not known to work yet. The test takes a few seconds, streams nothing and records no sound. It never starts by itself. Joining a call or starting Go Live cancels the test. Dcord remembers a working encoder across updates on the same firmware.
- **Server page**: A low banner shows the server's icon, name and member count, and a card with friends in a voice room and a **Join** button. Voice rooms are in one row on the left that scrolls sideways. Text channels are below it in two columns. Server pictures on Home show the faces of people in the busiest voice room.
- **More scripts in chat and names**: Messages in many more languages now show as text instead of empty boxes, with fonts that come with Dcord. The overlay's chat and mentions and the Control Center menu can now show all the languages in the groups below. In the app, Hindi through Malayalam in this list already worked, and the languages after Malayalam are new or complete now. South Asian: Hindi, Marathi, Nepali, Bengali, Assamese, Tamil, Telugu, Kannada, Malayalam, Gujarati, Punjabi (Gurmukhi), Odia, Sinhala, Urdu and Dhivehi. Middle Eastern: Arabic, Persian and Hebrew. Caucasus and East Africa: Armenian, Georgian, Amharic and Tigrinya. Southeast Asian: Khmer, Lao and Burmese. Japanese, Chinese, Korean and Thai are shown with the PS5's own fonts, and languages in Latin, Cyrillic and Greek letters as before. Names in these scripts now do too in the overlay's call title, **Call** and **Rooms** tabs, call switch question and speaker card. In the app, right-to-left messages start at the right side.
- **Menu logs**: `menu-loader.log` and `menu-worker.log` are next to the overlay's logs.

Thanks to [tepaseointenso](https://github.com/tepaseointenso) (Eric Trasancos Palmeiro) for the Spanish translation and for building the way texts are looked up (#108), and to [Booskazed](https://github.com/Booskazed) for suggesting rooms in the overlay and chat audio through controller headphones.

### Changed

- The **Overlay** page in **Settings** is now called **Overlay and menus**.
- **Live badge**: When a stream starts or resumes, a small dark notch grows out of the screen edge and says "You're live". After about five seconds it shrinks to a red light that stays while you stream. The badge no longer shows the time, viewer count or microphone state. Its position is now **Top middle** or **Bottom middle**, with **Bottom middle** the default.
- **Go Live bitrate**: **Auto** is the new default. It uses about 4 Mbit/s without Nitro and 6 to 9 Mbit/s with Nitro, depending on stream quality. Remote Play now follows your bitrate choice and sends pictures more evenly.
- **Go Live sound**: Game sound from the console's encoder is now sent in 20 ms pieces at 128 kbit/s, up from 96 kbit/s in 10 ms pieces. The log gets a new line every five seconds during a call to help find breaks in the sound. It contains no names, messages or recordings.
- **Call audio in games**: **Settings** now tells you whether the overlay can carry call audio. If it hasn't loaded, the call warns you after 10 seconds instead of 90, and waits while it starts or reloads. If you turn the overlay off yourself, Home no longer warns you about it.
- **Notifications while streaming**: Off now also hides the message cards inside Dcord, not just PS5 notifications about messages and incoming calls. Viewers can still see chats open in Dcord or its overlay, and, while Dcord is open, recent conversations on Home and caller names.
- **Keeping your settings**: When you delete the Dcord icon from the PS5 home screen and add it again, Dcord keeps **Navigation sounds**, **Notification sounds**, **Reduce motion**, **Swap Cross and Circle** and your chat text size. Your recently used emoji are still cleared.
- Cards, buttons and message bubbles now have soft shadows in every theme. Grey and coloured text in the overlay is a bit brighter and easier to read, in the default look too.
- **USB installer**: After a successful install, it tries to sign the PS5 browser out of Discord for the user who was on screen when the installer started. If that fails, the install is still fine. Your Dcord sign-in, settings and other websites are left alone.

### Fixed

- **Breaking voices**: Dcord now puts late pieces of each friend's voice back in order, repairs lost ones when the sender includes a copy, and fills short gaps. It allows more time on a bad connection and less when it improves. Dcord sends copies too, so friends' apps can repair losses. Call sound now runs steadily between words and catches up during pauses. A moment of silence no longer makes Dcord mistake one speaker for another.
- **Delayed voice after pauses**: In a quiet room, your voice could be sent with a growing delay after short pauses. Fixed.
- **Connecting**: If a call or stream server accepts the connection but sends no reply, Dcord closes the connection after 15 seconds instead of staying on "Connecting". If the connection drops while you join, mute, leave or start Go Live, Dcord tries again when it reconnects.
- **Joining and leaving calls**: A dropped connection or a late reply from Discord is less likely to leave a call stuck, silent or in the wrong room. **Answer** only joins a call that's still running, and "Joining" closes after about a second and a half if the caller has just hung up. Leaving closes the microphone at once, and you stay out even if you quickly rejoin and leave again. A late request to leave no longer ends a call you've joined on your phone. Quick presses of **Mute** and **Deafen** no longer get in each other's way.
- **Microphones and headsets**: The mic meter follows your volume, and Dcord warns you if the mic keeps failing to open. You can select a Bluetooth headset's mic as often as you need in the same call. A game with no sound no longer interrupts the call or mutes the TV. Unreadable letters in a Bluetooth device's name now show as question marks instead of making the call and settings disappear.
- **Audio devices in the overlay**: Choosing an output while Dcord saves your USB microphone no longer cancels the microphone choice.
- **Go Live**: Fixed streams stuck on "Starting" after a call ended, streams that kept sending a picture after Discord stopped them, and trouble restarting Remote Play soon after stopping it. If the connection drops while you stop and restart Go Live, the end of the old stream can no longer stop the new one. Stopping a stream while it connects no longer shows "Lost Discord's stream server." A busy encoder no longer turns H.265 off.
- **Chats**: Open chats refresh after Discord reconnects. If a chat fails to reload after a break in the connection or a return from a game, Dcord tells you to switch channels to try again. Incoming DMs and unsent messages are less likely to disappear, even if you sent the same text twice. Older messages load again even with an unsent message at the top, and a send with no reply is marked "not sent" after a minute. Opening a chat no longer moves its server to the end of the list or changes the chat you're reading in the overlay. Long messages with many brackets now display faster.
- **Read messages**: Opening a channel now marks it as read even if its newest message was deleted. In the Control Center menu, the channel is marked as read when you reach the end of the chat.
- **Drafts and the keyboard**: The PS5 keyboard opens with your draft and keeps spaces at the end until you send it. If you clear the draft and confirm, it stays empty. If the whole draft won't fit, Dcord opens its own keyboard with all your text. Editing a picture without a caption no longer puts your draft into it.
- **Editing and deleting**: Edits keep links, mentions and formatting. Opening another chat cancels the edit and brings back your draft. Link previews no longer blank a message or mark it as edited. Messages deleted together disappear together in the app and overlay. A reaction no longer lands on the next message when yours disappears.
- **Mentions**: Edits and removed pictures now show at once on the server page and in the **Mentions** tab. The overlay's list also follows edits and deletions.
- **Switching accounts**: Dcord clears old drafts, delayed notifications and waiting requests when the account changes, even if the overlay stayed open through a restart. The app and Control Center menu no longer save settings for the wrong PS5 user.
- **Controls**: A quick double press when reopening Dcord no longer confirms **Quit** and ends your call. A call arriving over "Quit Dcord?" no longer takes the press meant for **Quit**. Pressing **Restart** twice no longer cancels the restart. Fixed a loop between calls and **Settings** when pressing Circle, incorrect hints after changing **Swap Cross and Circle**, and movement behind the PS menu. Changing **Swap Cross and Circle** no longer takes you back a page.
- **Overlay settings**: Pressing Down and Cross together now moves to the next row without opening the wrong choices or crashing the PS5's interface.
- **Overlay and Control Center menu**: Both come back on their own after a home screen restart. A notification tells you the menu is coming back. After a Dcord update, an older menu is replaced by reloading the home screen once. If the home screen restarts within a minute of loading the overlay twice in a row, Dcord stops loading it by itself and tells you how to load it again.
- **Other overlays**: Dcord's overlay and Control Center menu now work with nexHEN 1.10 loaded before or after Dcord.
- **Updates**: If GitHub cuts off the release list, Dcord checks again at once and, if needed, after 15 seconds, 1 minute and 5 minutes. Automatic retries stop when an update is waiting for a restart or a download has failed. A failed download stays visible until you check again. A new check or update offer no longer hides a warning that Dcord couldn't restore the previous version.
- **Display and help**: **Microphone volume** help no longer asks players already in a call to join one. **System check** says when Go Live hasn't been tested yet.

### Known limits

- **If you use OnionHEN, load it before opening Dcord.** Loading OnionHEN 0.9 beta after Dcord can freeze the PS5 and may require forcing it off.
- **Watching H.265** needs the Discord desktop app or a phone that can play it. Discord's website may show an error instead of the stream, even in a browser that can play H.265. Other viewers may see a stream that never loads. Turn H.265 off for your capture method and start the stream again.
- **Control Center menu**: **Rooms** lists up to 300 rooms, those with people first. While a chat is open, edits and deletions update only the newest 30 messages. Reopen the chat to refresh older ones.
- **Overlay**: If you switch accounts immediately after sending a message or changing a setting in the overlay, it can still go to the new account.
- **Languages**: Chat messages aren't translated, and PS5 notifications from Dcord stay in English. Some chat titles, channel names, hints and notifications can still show empty boxes. Emoji in messages drawn with Dcord's extra fonts have one colour.

### Good to know

- After closing a big game such as GTA VI, wait a little before opening Dcord. If the PS5 says "Can't start the game or app" (CE-100016-8), press **OK** and open Dcord again. The second press works.

## [0.8.3-alpha] - 2026-12-10

A test build installed by hand.

- **Added**: The first USB installer.
- **Changed**: Go Live opens the console's encoder from Dcord's own helper, leaving the system's Remote Play process alone.
- **Fixed**: Sign-in when Dcord is installed outside `/data/homebrew`.

## [0.8.2-alpha.1] - 2026-12-06

### Added

- **In-game overlay**: call controls, who is talking, the Go Live status, chat with a
  keyboard, mentions and settings, on top of any game. Opens by holding Options, or with a
  button combo you record in the overlay. Mentions expand for reading; a chat picker with
  **Auto**, a chat position cue and R2 to jump to the latest message help you find your place.
- **Voice while you play**: the **TV / Controller** audio option keeps the call going in
  games, with the controller on USB or Bluetooth.
- **Bluetooth headsets** through a USB Bluetooth adapter, with mic and volume control.
- **USB headsets and DACs**, including mic-only devices and separate Input and Output.
- **Go Live through the console's encoder**, with game sound and quality and bitrate settings.
- Mic sensitivity, headphone volume and game-audio mixing settings.
- A **Quitting Dcord** toast while the app closes, and a one-time reminder that closing
  the app with the PS button leaves Dcord running for alerts.

### Changed

- The app is now called Dcord; the repository moved to [github.com/abhi245y/dcord](https://github.com/abhi245y/dcord).
  After updating, the app asks once to delete it from the home screen so ShadowMount adds it
  back under the new name. Sign-in and settings are kept.
- All app data lives in `/data/dcord`, and core, overlay and Go Live logs live in
  `/data/dcord/logs`, ready to share. The overlay no longer writes a log copy to USB.
  The one-time rollback snapshot in `/data/ps5-discord` also keeps private data, such as
  sign-in tokens and Bluetooth bonds.
- Go Live picks the encoder setup at runtime, and the overlay no longer assumes firmware
  13.00, including FW 13.60 support (#21). Only 13.00 is tested here; other 13.xx
  firmwares are expected to work. Reports from testers are welcome.
- Game status uses the game's icon from Discord's own game list first, then prosperopatches
  (or orbispatches for PS4), then Sony's store. Sony hosts are often blocked on jailbroken
  consoles.
- The overlay is on by default.
- Calls start muted. The app's Mute, the controller's mute button and the PS menu's mic
  toggle stay in sync, and leaving a call unmutes the console.
- The audio pickers show devices by name, and **Automatic** shows the device in use.
- Game sound follows the headset you pick, and the TV can mute while a headset plays it.
- Settings lists scroll with the focus.
- Settings are regrouped and renamed: Account, Voice, Headsets, Go Live, Overlay,
  Notifications, Sounds and controls, Privacy and About. Rows show only their value; a help
  pane explains the highlighted setting, and choices open as dropdowns. In the overlay,
  Triangle shows help, and shorter one-line labels and values fit the panel.

### Fixed

- Opening the app could occasionally freeze the console's home screen until a reboot.
- Quitting and reopening the app within a few seconds no longer shows Reconnecting.
- In-app message banners show again on consoles whose clock has drifted from Discord's.
- Go Live keeps running through the screen change when a game starts, and no longer stops
  on a brief encoder error or a watchdog timing bug. A second Go Live can start without a
  restart. It pauses while the display is in a mode it cannot capture and resumes after.
  Slow encoder calls no longer end the stream.
- The headset mic on the DualSense jack is used when present (#8), and the start of a
  sentence is no longer cut off after a pause (#9).
- Calls recover when a member's encryption key never arrives, instead of leaving that
  person silent until you rejoin (#42).
- Game status is shared even with a linked PlayStation account (#53).
- Call voices never play from the controller's speaker, which caused echo.
- No more short dropouts in TV / Controller audio.
- Bluetooth and USB headsets reconnect and play more reliably. The mic meter follows
  the selected Input.
- Overlay messages go to the chat shown on screen.
- Switching PS5 users clears overlay typing and drafts, and actions from the old account
  cannot run on the new one. Signing out forgets the correct account's saved sign-in.
- Dcord starts even if its data folder could not be prepared. It tries to recover saved
  sign-ins, settings and pairings from `/data/ps5-discord` without replacing current files.
- The rename reminder also appears after the data folder moves. An unreadable update record
  no longer deletes the previous version's backup.
- Slow update downloads can continue past ten minutes while data is still arriving. Busy
  DNS lookups no longer fail at once, and a stalled lookup no longer holds up reconnects.
- Quit still works during a failed sign-out, and sign-out errors say what failed (#14).
- Go Live cleans up when stopped during startup, avoids repeated encryption recovery loops
  that could stall viewers, and survives brief gaps in detecting the active PS5 user.
- The overlay avoids a possible home-screen crash on firmwares other than 13.00.
- Logs no longer contain the login QR code or Discord's responses, and the overlay's logs
  no longer grow without limit.

### Removed

- Remote Play Go Live and USB controller audio. Go Live uses the console's encoder, and
  TV / Controller replaces USB controller audio.

Thanks to [Booskazed](https://github.com/Booskazed) for the headset mic on the DualSense
jack and voice start after a pause (#8, #9, #10), the in-game voice idea (#11), Go Live
fixes, the missing-key diagnosis (#42) and linked-account game status (#53); and to
[ousset123465-create](https://github.com/ousset123465-create) for FW 13.60 support (#21).

## [0.6.0-alpha.2] - 2026-10-31

### Fixed

- After an update, Home no longer shows for a moment on the old core and then drops to
  "Reconnecting": the app swaps in its own core first, under "Updating…".
- Signing out says "Signing out…", not "Starting…".

## [0.6.0-alpha.1] - 2026-10-31

### Added

- Guides: [VOICE_AND_GO_LIVE.md](VOICE_AND_GO_LIVE.md) (calls and Go Live, step by step) and
  [TROUBLESHOOTING.md](TROUBLESHOOTING.md); screenshots in the README; the roadmap as it went.

### Changed

- The update offer says only which version is new, not which one you have.

## [0.5.0-alpha.1] - 2026-10-31

Voice, Go Live, notifications and updates in the app.

### Added

- Voice: join server voice channels and DM calls (DAVE end-to-end encryption), mute and
  deafen, two-way audio with the app on screen; the call stays up while a game runs.
- Go Live: the voice room's Go Live button streams the game into the call (720p30 H.264 and
  game sound over a loopback Remote Play session, vendored chiaki-ng). The DualSense on USB
  plays the game through the session and is the call's headset meanwhile.
- tools/ds5-usb-bridge: a payload runtime that owns a USB DualSense (buttons, mic, speaker,
  headphones, mute button).
- Settings (Options on Home): sign out (ends the session with Discord too), quit, Go Live
  pairing per console user without typing a PIN, Go Live quality (720p or 1080p, 30 or 60
  fps), mic gain, notification choices, interface sounds and motion.
- Notifications: banners stack in the app; while it is not in front (home screen, a game,
  the PS menu) the PS5's own notifications show messages, rings and Go Live stopping, with
  the sender's avatar. Discord's own mutes and per-server levels are followed; quiet hours;
  hidden during Go Live unless allowed.
- Updates in the app: a new release shows its notes and installs on request (signed releases
  from GitHub only); Settings > Previous version rolls back to the version before it.
- "Playing" on Discord: the game in front on the PS5 (PS5 and PS4 titles) shows on your
  profile with its cover (looked up on prosperopatches.com / orbispatches.com) and time
  played; your online, idle or do-not-disturb status stays. Off in Settings, Privacy, and
  skipped when a linked PlayStation account already shows the game.
- A Discord sign-in per console user: the core runs the account of the user on screen and
  switches when another user comes on screen.
- Chat: View image in a message's menu shows its pictures full screen.
- Emoji in colour, as Discord draws them (Twemoji, baked in; skin tones and newer ones from
  the network), in messages, reactions, the keyboard and the message bar. A message of
  emoji alone shows them large.
- Emoji picker (L3 in a chat, R1 or the Emoji key in the keyboard): recently used, the
  servers' own emoji and Unicode's groups; emoji are added to the text and the picker stays
  open for more. Without Nitro, other servers' emoji sit at the bottom, marked as needing it.
- Reactions: React, or More at the end of the quick reactions, opens the picker (server emoji
  too); a message's menu lists each of its reactions to add or remove.
- Stickers: shown in messages (Discord's animated Lottie ones through ThorVG, GIF and PNG
  ones too) and sent from the picker's Stickers tab (Square), Discord's packs and the
  servers' own.
- Settings, Voice & audio: Call volume sets how loud the call plays.
- Go Live quality: choosing more than 720p · 30 fps first says it is for Nitro or boosted
  servers and recommends 720p · 30 fps.
- Go Live: the controller's lightbar turns teal (a colour the console never gives a pad)
  with player 1's light while Go Live holds it; before going live again with a controller
  Go Live already used, the app asks to unplug and replug it first (else a PS press during
  Go Live gives the console a second pad with no user, and choosing one ends the stream).
- One VERSION file names the core and the app (Settings, About shows it; the core's
  /api/state reports it); `make release` builds both in release mode into dist/ with
  SHA256SUMS.

### Changed

- Chat: what you write waits in the message bar; the keyboard's R2 is Done, R2 in the chat
  sends it. Triangle edits it again; a reply shows above the bar meanwhile. The quick replies
  are gone, and the bar's plus (it did nothing) is an emoji face for L3.
- Pictures (avatars, emoji, stickers) download four at a time.
- Button hints: L1, R1, L2 and R2 are plain bordered keys, all four alike, as the
  framework draws them; the message bar's hints sit between dividers.
- Server chat: the channel list stays at the left as a card (server icon and name, unread
  counts), with the call's dock under it while in voice (who is in it, Mute, Deafen,
  Leave); the channel chips are gone. Left or Options moves into the list, Right or Circle
  back to the chat. A read-only channel focuses its newest message.
- The core keeps running when the app is closed with the PS button (for notifications and
  calls); Quit (Circle on Home) stops it.
- License: ps5-discord's own code is now AGPL-3.0-or-later (was GPL-3.0-or-later), so
  Remote Play code from chiaki-ng can ship in it. Files from the ps5-homebrew-ui kit keep
  GPL-3.0-or-later. The status page links to the source.
- Lighter on big accounts: /api/state carries the QR code only while signing in and the
  log only in development builds; /api/chat answers "not modified" while nothing changed, the
  app refreshes it at most once a second after events, and the core keeps only the people
  the app shows (friends, DMs, voice, calls). Core API version 4.
- Controller audio without Go Live (parked) is left out of the build unless
  `CONTROLLER_VOICE=1`; the never-built console keyboard reader is removed.
- Build: `-Wextra` everywhere, our sources build with `-Werror` in the tests, stack
  protection and format checks in the core and the app; CI runs `make test` on every push.
  `make deploy` checks that the console then runs the new core.
- Tests: the gateway's identify or resume on HELLO, invalid sessions and the heartbeat
  timeout run over a fake WebSocket; the core key is checked as a header and on disk.
- Not yet (carried to the next pass): the app still copies its whole snapshot on each
  change (audit M26, deferred: changes are now rarer); a host test of Go Live teardown
  (it needs the console's Remote Play and USB, checked there).

### Fixed

- Chats: after a long game (events missed) or a core restart the chats reload; a channel
  reopened keeps what arrived meanwhile; a send with no answer in time waits for its echo
  instead of showing twice; a message that never reached Discord can be deleted; focus stays
  on its message when the list changes; mention counts include @everyone and roles, and
  every DM message; a DM is listed once and group DMs appear when created.
- Pictures: a failed one is retried after 10 s, and the app keeps them within 256 MB (the
  least recently shown go first); the sticker picker frees its previews when it closes.
- Voice: calls of up to 99 people; a new DAVE epoch takes effect when Discord executes it;
  a join is never left hanging with the app closed.
- Go Live: stopping and starting again at once keeps the new stream; the sound no longer
  drifts from the picture over a long stream; one failed USB transfer no longer ends it, and
  the controller is re-enumerated (or you are told to replug it) whenever it was detached.
- Calls survive a network drop: a short one resumes, and the call's audio socket (which the
  console aborts with the network) is replaced, so sound comes back both ways; a long one
  rejoins the call once Discord is back. Losing the network no longer counts against the
  voice server's retries (up to 10 minutes). A call Discord still lists after a drop can be
  joined again.
- Reconnecting: one card over the screen that was up (No internet connection, Can't reach
  Discord, Restarting the core), the attempt, Retry now and Settings. The launch keeps its
  own Starting / Connecting card.
- The core reopens its control port when the console aborts it (Wi-Fi off): the app no
  longer starts a second core beside a running one.
- Nothing goes out on a new gateway connection before Discord resumes it (a call's rejoin
  was lost with a 4003 close).
- Network calls give up in time: 10 s to connect, 15 s for a stalled read or write; the
  control API answers busy past 16 requests instead of stalling.
- The app replaces a running core of another version after an update (not during a call);
  it restarts the core only after three missed checks, and clears another account's data.
- A channel switch Discord refuses keeps the current call; a failed call is not rejoined in a
  loop; two quick Go Live presses start one session; the controller is handed back if the
  core crashes or its USB stop hangs; Quit sends the leave before exiting.
- A join started while a chat is loading no longer reports a failure.
- GIF stickers are capped by frame count before decoding; a big account's chat list is
  allowed up to 256 MiB (pictures stay at 16 MiB).
- Pictures in messages showed their stand-in: Discord's media proxy sends WebP unless asked,
  and the app reads PNG and JPEG; it now asks for those.
- A call opens its screen only once connected, with a spinner meanwhile (Circle cancels);
  Leave goes back only once the call is over. A failed join says why.
- The app crashed on every start while one of your servers was unavailable at Discord.
- TLS on several threads at once (pictures loading while a message is sent) could fail or
  crash: mbedTLS is now built thread-safe.
- A session Discord ends for good (signed out elsewhere) gives the USB controller back
  first, and other fatal closes say why instead of spinning.
- The gateway no longer reconnects every second when Discord closes right after HELLO.
- Go Live that ends by itself also stops the stream in the call (no frozen picture).
- The message menu no longer reads past the list when its message is deleted elsewhere.
- A core started before anyone signs in to the console waits for them, instead of filing
  the sign-in under no user.
- `make release` stops when libdave is missing (voice would fail with 4017).
- Quit waits for Go Live to give the USB controller back before the core exits (up to 30 s,
  was 10 s), and Go Live stopped while Remote Play is connecting no longer takes it.
- Editing a message with server emoji showed them as raw <:name:id>.
- Chat: a DM bubble's reply quote, reactions and "(edited)" ran past the bubble and off the
  screen.
- Voice: our voice reached others with seconds of delay after pauses (the RTP clock stood
  still while we were silent).

### Security

- The app and core share a key made at each core start in
  `/data/homebrew/PPSA99072/control.key` (mode `0644`): every control request and the
  call's audio link carry it, so the console's browser (which cannot read `/data`) and
  web pages cannot read chats, speak or listen in the call, or knock the app off it.
  Other unsandboxed homebrew on the console can read this key; `make stop` reads it
  over FTP. The control API is version 5.
- Voice: the account joining voice on another device (a phone) ends the call here instead
  of being taken for a join of this console's.
- The core trusts one pinned set of root certificates (curl's extract of Mozilla's,
  2026-10-20), the same on every build machine.
- A sign-in file cut short or holding junk is refused instead of read as an old plain one.
- The Discord sign-in is stored encrypted to the console (AES-256-GCM, key from the
  console's OpenPSID, the file name authenticated): a copy of the file is no use elsewhere.
  A sign-in saved in the clear by an older build is encrypted on first start.
- The core answers only the app on the console: the LAN status page is gone, and nothing
  on the network can reach port 9041 (development builds can open it with `CORE_LAN=1`).
- Hostile sizes are refused: WebSocket messages and REST replies over 16 MiB, pictures over
  4096 px a side, GIF stickers over 512x512, Lottie stickers over 1 MiB. The image proxy
  matches Discord's hosts by suffix and refuses CR, LF or spaces in a URL.
- During a DAVE group reset nothing is sent until the new group is ready (was: audio
  without end-to-end encryption for a moment).

## [0.2.0-alpha.1] - 2026-10-20

First alpha of the native app. Text chat works; voice does not exist yet.

### Added

- Native PS5 app (title PPSA99072) on the ps5-homebrew-ui kit, talking to the core over
  loopback: QR sign-in, Home (friends online, live rooms, recent conversations), Friends,
  Servers and Mentions tabs, server chat and DMs.
- App: real avatars (Discord's default for accounts without one), server icons and banners,
  image attachment previews, through the core's image route.
- App: replies, reactions, edit and delete of your own messages, DMs opened from a friend.
- App: on-screen keyboard (Triangle) with an emoji row, held keys repeating, the 2000-character
  limit and a draft per channel; quick replies stay a Cross away.
- App: a page for each server (banner, voice rooms with who is in them, text channels by
  activity); Join is marked "soon" until voice lands. Channel list on Options, history pages
  load ahead of the focus, a marker at the start of a channel.
- App: the core ships inside the app and starts through elfldr when it is not running; test
  builds of the core quit 30 s after the app goes quiet (`make CORE_FOLLOWS_APP=0` for release).
- App: the PS5 system keyboard on Triangle, found through the core's local `/api/dlsym`; the
  app's own keyboard remains the fallback.
- App: colour emoji in reactions (server emoji and Twemoji), wrapping onto more lines; role
  and channel names in mentions; markdown links, headings and escapes read as Discord shows them.
- App: server emoji inside message text drawn as pictures; button hints with the coloured
  rings of the console's face buttons.
- App: toast and chime for a live DM or mention; text size on R3 (Small, Medium, Large).
- App: Malayalam, Devanagari, Tamil, Kannada, Telugu and Bengali fonts; the console's own
  Japanese, Chinese, Korean, Arabic and Thai fonts.
- Core: live account tree (users, presence, voice, read state), channel permissions from READY,
  servers and channels created or removed while running, reactions and forwards in events.
- Core: `/api/mentions`, `/api/image`, `/api/ack`, `/api/react`, `/api/dm`, `/api/edit`,
  `/api/delete`; replies on `/api/send`; long-poll `/api/events?wait=`; `api_version` 1.
- Core: text chat API for the native app, served to local callers only: guild, channel and DM
  lists (`/api/chat`), live message events (`/api/events`), message history
  (`/api/messages`) and sending (`/api/send`).
- Core: guild subscription (gateway op 37) when a guild is opened.

### Changed

- Core: each web connection is served on its own thread; rate-limited REST calls retry once.
- App: messages arrive by long poll; images load on their own thread; text fitting and
  wrapping are cached; message lists are shared copy-on-write.

### Fixed

- App: a message taller than the screen no longer jitters when focused; Up/Down read through it.
- App: server members in chat show their own picture, not placeholder art.
- Core: heartbeats could be starved while the gateway delivered a steady stream of events.
- App: SIGPIPE crash when the core closed a connection; abort in the JSON parser (the runtime
  libc reported an empty decimal point; decimals parsed short).
- Core: the TLS random generator was shared between threads without a lock.

### Security

- Core: chat routes refuse callers off the console; message and channel IDs are validated
  before they reach Discord's API.

### Known issues

- No voice: rooms and who is in them show, Join says "soon".
- No uploads, threads, or notifications outside the app.
- The session token is stored unencrypted on the console: use a throwaway account.
- A USB keyboard plugged into the console does not type (its library freezes a payload on 13.00).

## [0.1.0] - 2026-10-19

### Added

- Core payload with QR login (Discord remote auth v2); the session token is saved for later
  runs.
- Gateway session over TLS with zlib-stream compression, heartbeat, resume and backoff.
- Status web UI on port 9041: session state, login QR, account, live log and stop.

### Known issues

- The session token is stored unencrypted on the console.
- The status web UI has no authentication on the local network.

[Unreleased]: https://github.com/abhi245y/dcord/compare/v0.9.2...HEAD
[0.9.2]: https://github.com/abhi245y/dcord/compare/v0.9.1...v0.9.2
[0.9.1]: https://github.com/abhi245y/dcord/compare/v0.9.0-rc.1...v0.9.1
[0.9.0-rc.1]: https://github.com/abhi245y/dcord/compare/v0.8.3-alpha...v0.9.0-rc.1
[0.8.3-alpha]: https://github.com/abhi245y/dcord/compare/v0.8.2-alpha.1...v0.8.3-alpha
[0.8.2-alpha.1]: https://github.com/abhi245y/dcord/compare/v0.6.0-alpha.2...v0.8.2-alpha.1
[0.6.0-alpha.2]: https://github.com/abhi245y/dcord/compare/v0.6.0-alpha.1...v0.6.0-alpha.2
[0.6.0-alpha.1]: https://github.com/abhi245y/dcord/compare/v0.5.0-alpha.1...v0.6.0-alpha.1
[0.5.0-alpha.1]: https://github.com/abhi245y/dcord/compare/v0.2.0-alpha.1...v0.5.0-alpha.1
[0.2.0-alpha.1]: https://github.com/abhi245y/dcord/releases/tag/v0.2.0-alpha.1
[0.1.0]: https://github.com/abhi245y/dcord/releases/tag/v0.1.0
