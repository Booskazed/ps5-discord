# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org) as described in [ROADMAP.md](ROADMAP.md).

## [Unreleased]

### Added
- Settings, Voice & audio: opt-in **Controller audio**, saved per console user. Calls
  automatically capture the USB DualSense microphone and speaker while forwarding
  controller input to the console through a virtual controller (no Remote Play session);
  disabling it or ending the call releases USB. Press PS afterward. It shares the USB
  controller safely with Remote Play (legacy) Go Live through one owner lock and recovers the
  controller after a crash; the app shows who holds call audio (app, Bluetooth, controller,
  Remote Play).
- Settings lists scroll with focus (the Overlay page no longer overflows).
- Wireless Go Live: the picture from the console's own hardware encoder through a helper payload
  (`capture/`, GPL-3.0-only), the sound from the core's game-audio capture, shared with the
  Bluetooth headset (`src/bt/game_audio.cpp`). The controller is left alone. Settings, Go Live,
  Capture method: Hardware encoder (default) or Remote Play (legacy, needs USB + pairing).
- Go Live has its own settings page (quality, bitrate, capture, pairing). Bitrate: Recommended
  (4/6/6/8 Mbit/s for 720p30/720p60/1080p30/1080p60) or a custom value up to 10 (720p) or 20 Mbit/s
  (1080p).
- Lost video packets are resent (RTX, RFC 4588) when viewers ask; Discord's loss reports, resends
  and keyframe requests are logged every 5 s.
- In-game overlay: a live pill (live time, viewers, mic state) in its own corner, shown whenever
  Go Live is on, and a talking card that lists only who is talking (Always lists the call). Each
  has its own corner setting. The pill is drawn at 2x at run time from the values tuned on a 4K TV
  with the new standalone pill lab (`overlay/`, `make pill-lab`).

### Fixed
- In-game overlay: the core no longer takes the ShellUI voice worker for the overlay. The voice worker
  reports in its own `audio-status.bin`, and the core counts only the status of the overlay it loaded
  last (`attempt.bin`'s token), which is also the one it asks to stop. Before, a dead overlay looked
  alive (Settings said "running", nothing reloaded it), and after a home screen restart a stop went to
  the voice worker.
- In-game overlay: when the home screen restarts under it (a crash, a game launch), the core loads it
  again by itself, at most twice per stop; after two stops within 10 minutes of loading it stops trying
  and says so (Reload in Settings starts over). Load at start gives a launch 20 s before reloading the
  home screen. The core logs why it loads, stops or reloads the overlay.
- In-game overlay: the panel opens on **Hold Options only**; the L3+R3 chord is removed (it
  fired by accident in games, where L3 and R3 are the sticks).
- The ShellUI voice worker's playback resampler now carries its interpolation phase across
  grains, so a steady ~187 Hz crackle no longer appears while the call audio is continuous
  (many speakers, or someone speaking loudly); the drain rate is unchanged.
- Controller audio forwards the physical PS button so the console can open its
  control center while USB microphone and speaker capture stays active.
- Wireless Go Live keeps streaming through a game launch (each HDMI change recovers), attaches
  when Remote Play's code cannot be read, and paces video (80 Mbit/s bursts, no Nagle delay on the
  helper link) so keyframes no longer cause hitches. 1080p loss came from too high a bitrate.
- The capture helper's processes are named (discord-capture-supervisor.elf / -worker.elf).
- Wireless Go Live: loader upload and commands handle short writes, backpressure and cancellation;
  concurrent handshake candidates and media deadlines prevent a stalled helper holding the session.
- Go Live with a USB controller: a headset plugged into the DualSense jack is now used for the mic.
  The built-in mic is only forced when the controller reports no headset mic, so friends no longer
  hear the controller's mic (button clicks). The mute button still works. (#8)
- Voice: the start of a sentence after a pause is no longer delayed by up to 500 ms; the voice thread
  now waits 20 ms instead of 500 ms before sending SPEAKING. (#9)
- Capture setup observes Stop and disconnected cores between stages; the 120 Hz guard also runs
  during streaming, while other display transitions preserve the existing recovery path.
- Capture SPS timing matches the requested 30/60 fps, validated against saved console recordings.
  An unreadable handle after OpenVideo reports uncertain cleanup ownership.
- Clean builds and app packaging build and require the capture helper and its license; root host
  CI runs helper lifecycle and SPS sanitizer tests alongside socket fault tests.
- Injector restoration: the supervisor owns tracing and completes whole worker requests, so a
  worker crash preserves its private recovery journal. Detach requires verified restoration of
  owned state; failed recovery retains the tracer and retries. Scratch cleanup restores only
  written ranges. Restoration pins the actual LWP, preserves AVX state, and requeues asynchronous
  signals before detach; target exit and credential rollback failures have explicit paths.
- Recovery deadlines also bound immediately-ready stops. Clean detach avoids syscall-boundary
  checks, transient signal-info failures can recover, and AIO/kernel signal payloads retain metadata.

These changes have not been deployed and do not complete wireless capture's hardware acceptance.
The original injector WIP remains preserved on `wip/capture-inject-restore`.

### Community fork
Changes of the community fork (`Booskazed/ps5-discord`, branch `community`), on top of upstream's
`develop`. See "Fork notes" in [README.md](README.md).
- Full-package builds on GitHub Actions (`.github/workflows/build.yml`): core with libdave,
  FFmpeg's AAC decoder, capture helper, overlay and app, as `PPSA99072.zip` with a SHA256SUMS;
  a tag `v<VERSION>` publishes a prerelease. The build fails if the core is built without libdave
  or FFmpeg, or if the package lacks the overlay or the capture helper.
- Community builds are versioned `<upstream version>.community.<n>` (`0.6.0-alpha.2.community.1`),
  never `-dev`; `tests/update.c` asserts they order above their upstream base and below every later
  upstream release.
- `make overlay` builds the in-game overlay; `make all` includes it, `make release` requires it, so
  the app's Overlay page is no longer "Not in this build.".
- `app/tools/fetch-opengl-sdk.sh` downloads the ps5-opengl SDK from `JVK3R/ps5-opengl`
  (`blackbearreloaded/ps5-opengl` answers 404); the pinned SHA-256 values are unchanged.
- Side-by-side edition: the title (`src/app_paths.h`, `APP_TITLE_ID`) and the data folder
  (`APP_DATA_DIR`) are build-time settings (`make EDITION_TITLE_ID=... EDITION_DATA_DIR=...`) instead
  of constants spread over the core, the capture helper, the overlay and the controller audio worker.
  The `build` workflow now also builds `PPSA99073` with data in `/data/ps5-discord-community`, which
  installs next to the stock app without touching its files and has no updater; the stock build is
  unchanged.
- `make test` links the host tests with `-lm` when libdave is absent (the no-DAVE stub build the `test`
  workflow runs failed with "undefined reference to `sin'"; upstream `develop`'s `test` workflow was
  red since 45c8b78 for that reason).
- Settings > About > Source shows `github.com/Booskazed/ps5-discord`.
- In-game overlay: `overlay/src/core/parent.cpp` allows firmware 13.60 next to 13.00 (an explicit list;
  every other refusal and the Mono signature checks are unchanged). The injection into SceShellUI
  itself works on 13.60, and carries the audio worker below.
- In-game overlay on 13.60: the hook on `Application.Update` refused (`REFUSED Update alignment,
  permissions or relocatable prologue`), so the app reported an error and "Not loaded". That
  ShellUI had another homebrew's hook on the method: a 14-byte `jmp [rip+0]` plus its handler's
  address (`ff2500000000 fb42446202000000 75f0`; the plain prologue, seen on a fresh ShellUI, is
  `55488bec4883ec604c896de84c8975f0`), which the prologue decoder cannot relocate.
  `overlay/src/core/hook.hpp` now recognises such a jump and chains in front of it by swapping its
  address (the original is the other hook's handler, so no trampoline is needed); every other target
  goes through the decoder as before. `worker.log` shows the bytes found for `Update` and
  `GamePad.GetData`, refused or not, and where such a jump leads. `overlay/tests/safety.cpp` covers
  it, and the `test` workflow now runs the overlay's safety and worker suites. On the console
  (2026-11-24, 13.60, fresh ShellUI, plain prologue) the overlay loads: both hooks installed, the
  scene added, Update running. Chaining behind another hook is covered by the host test only.
  Colours, button bits, fonts and labels are still unchecked on 13.60.
- Overlay on 13.60: with the panel open, the game, the Discord app or the home menu behind it still
  got the buttons (`sceLncUtilSetControllerFocus` and the impose flag answered 0 with no effect). The
  panel now also takes the controller the way ShellUI does: its `ProcessFocusController`
  (`LayerManager.s_processFocusController`) `.SetControllerFocus(ShellUI)`, given back with
  `LayerManager.ForceUpdateControllerFocus()`; and PUI's `Application.SuspendInputEvents()` /
  `ResumeInputEvents()` for ShellUI's own scenes. `focus-mode.bin` (8 bytes, bit 0 controller focus,
  bit 1 input events, both by default) selects them without a rebuild. The button that closes the
  panel no longer reaches what is behind it: the controller goes back once no button is held (at most
  1.5 s). `worker.log` shows ShellUI's focus state (`FOCUSSTATE`) at each hold and release, and
  `focus-test.bin` runs a hold without a controller. Checked on the console (13.60, 2026-11-24):
  with the panel open over a game, the Discord app and the home menu, only the panel reacts.
- The visual overlay and the audio worker (below) no longer share their locks. The audio worker
  holds its lock for hours, so the overlay's worker exited without a word; and the overlay's loader
  holds `parent.lock` while the overlay runs, so the core could not relaunch the audio worker after
  a system UI restart. The audio worker now takes `audio.lock` and its loader `audio-parent.lock`;
  `inject.lock` keeps two loaders from injecting into SceShellUI or writing `request.bin` at once.
- Voice while a game is in front, over a wireless controller (side-by-side `PPSA99073` build only;
  measured on firmware 13.60). The console ends the app when a game starts (`[SceLncService]
  KillApp()` in the kernel log; it does not suspend it) while the core keeps the call, and the sound
  an ordinary app plays is removed when another title takes AV focus (`[AvControl] AudioOut:
  shared`). Sound played and a microphone captured from inside SceShellUI survive both.
  - The core listens on a third loopback port, `127.0.0.1:9044` (the "tap"), authenticated with the
    control key like the other two. It streams the mixed call to its client as stereo S16 48 kHz PCM
    (20 ms frames) and takes the client's microphone back as mono S16 48 kHz on the same socket. While
    a tap client is connected the app is no longer sent the playback (no doubled sound); the tap
    microphone counts only while the app delivers none, and the core creates
    `/data/discord-overlay-poc/tap-mic` while the worker may capture. Mic gain, Call volume, Mute and
    Deafen stay in the core and apply to this path too.
  - The audio worker (`overlay/src/core/worker.cpp`, mode AudioRelay, `overlay-audiorelay.elf`) is a
    thread injected into SceShellUI. It plays the tap with its own `sceAudioOutOpen` and captures the
    foreground user's microphone with `sceAudioIn` (type 0, 48 kHz, grains of 256 samples). It does
    not touch the Mono runtime or the overlay hook, so it is exempt from the one-attempt-per-ShellUI
    guard. SceShellUI sees `/user/data` but not `/data/homebrew`, so it reads the key from
    `/user/data/homebrew/<title>/control.key`.
  - The core starts it (`voice_shell_keeper` in `src/overlay.c`: 15 seconds after start, then whenever
    the worker's `audio-alive` heartbeat is older than 15 seconds; a live worker is never started
    twice, as each launch maps another copy of the ELF into SceShellUI). Control files in
    `/data/discord-overlay-poc/`: `stop-audio` ends the worker, `no-mic` stops its capture.
  - Found while measuring it, all fixed: the capture is read in step with the playback (one grain of
    each per pass), as playing every queued grain first read the mic at 30% of real time; the
    console's audio clock runs 0.5 to 1.3% slower than the core's 20 ms mix, so the playback queue
    is time-compressed by 1.6% above 8 KB instead of dropping grains (2 to 3 clicks a second); and
    the tap socket sets `TCP_NODELAY`: with Nagle on, the mic reached the core in 100 ms bursts
    whenever nobody was talking, which its 80 ms lag guard cut to 40% and replayed at double speed.
  - Output port: the worker plays the call on the foreground user's PERSONAL port, so with "Output to
    headphones: chat audio" the voices go to the headset and the game stays on the TV, in a game and in
    the app (checked on the console, 13.60). It used the system MAIN port, which the console takes for
    game audio (with "chat audio" the voices went to the TV); MAIN stays the fallback. The user's VOICE
    port also reaches the headset but is silent as soon as an app is in front. An empty file
    `audio-port-main` or `audio-port-voice` next to `worker.log` picks that port instead.
  - Not covered: other firmware versions, other consoles, the stock `PPSA99072` build (it does not
    ship the worker), sessions of several hours.
- Go Live: the default capture method is Remote Play (legacy) on every firmware but 13.00 and 13.60, where the
  wireless hardware encoder works (13.60: see below; a viewer saw the picture live on one console). A saved
  choice wins.
- Wireless Go Live on 13.60: a Go Live ended by itself (`ReadVideo failed: 0x81950002`, then `helper done rc=1`)
  80 ms after a keyframe request, with the output mode unchanged and the 13.60 opening below in place.
  0x81950002 is Avcap2's "nothing to read yet" (the game-audio reads get it too and take it as no data), so the
  helper now reads again, as for an empty read; only if nothing but 0x81950002 comes for the whole no-picture
  window does it open a fresh session, under the usual limit of four a minute. The opening and start on 13.60
  are unchanged. `capture.log` says when it happens. Covered by the helper tests; not yet seen on the console.
- Wireless Go Live: the capture watchdog killed a healthy stream (`watchdog requesting graceful cleanup` and
  `watchdog killing ONLY the owned worker` in the same millisecond, 19 minutes in, 60 fps 9 s before). It read the
  clock before the worker's heartbeat; a beat landing in between a millisecond later made the idle time wrap to a
  huge value. The heartbeat is read first now, and a newer one counts as no idle time (`idle_ms`, helper tests).
- Wireless Go Live diagnostic (`capture/src/diag_native.c`): when the encoder answers `0x81950008`, the
  helper reads (only reads) SceRemotePlay's code, finds where it calls `sceAvcap2Initialize`,
  `sceAvcap2EnableScanInEncode`, `sceAvcap2OpenVideo` and the resource arbitrator, and writes the code
  leading to each call to `capture.log`, to compare the sequence and the parameter block with 13.00's.
- Wireless Go Live: while `sceAvcap2OpenVideo` answers `0x81950008` the helper asks again for up to 4 s,
  as SceRemotePlay's own code does. On firmware 13.60 (upstream issue #11) the 13.00 parameter block was
  refused with that answer whatever the resource arbitrator id (this helper's `12`, or the five
  SceRemotePlay registers), the process id given to ChangeState, the block's size field (`0x2e0` or
  `0x2e8`) or `sceAvcap2EnableScanInEncode`; and registering SceRemotePlay's own ids over and over hung a
  call inside SceRemotePlay (so that is no longer tried). The helper now reads, as SceRemotePlay does, the
  encoder service's status and the two buffer descriptors it hands out (two `libSceAvcap2` 13.60 entry
  points; logged), then tries once each, without and then with `sceAvcap2EnableScanInEncode`, the 13.60
  parameter block SceRemotePlay's own code builds (with the descriptors, then without) and 13.00's block;
  the first the encoder accepts is used (`probe:` lines in `capture.log`). On the console the 13.60 block
  with the service's descriptors opened the encoder at the first try (community.7). 13.00 keeps its
  validated sequence. If none works, the diagnostic writes the images of SceRemotePlay, `libSceAvcap2`
  and `libSceResourceArbitrator` to the data folder once (read-only toward the target, never published).
- Wireless Go Live on 13.60: `sceAvcap2Start` answered `0x80c78000` after the 13.00 bitrate call. SceRemotePlay
  never calls `sceAvcap2SetVideoBitrate` (the bitrate is in the block) and, when Start is refused, closes the
  encoder, waits and opens it again until its time budget is spent. The helper now does the same: the first
  tries start without the bitrate call, the later ones with it, closing and reopening (the same block)
  between tries; every try is logged (`start try`). That alone did not change the answer: between OpenVideo
  and Start, SceRemotePlay also asks `libSceAvcap2` (13.60, +0x1dc0, a getter on the handle) for the address
  and size of the encoder's stream buffer and fills the whole buffer with `0x80`; the helper does the same
  (`stream buffer` line in `capture.log`) before each Start. Start was still refused (`0x80c78000`).
- Capture helper lab mode (console only): started by hand through elfldr with the file `lab` in the data
  folder, the helper runs no session for a core; on a fixed profile it opens, starts and reads the encoder
  under each combination that could change what it encodes (arbitrator id, `sceAvcap2EnableScanInEncode`,
  the block's encoder variant) and logs each answer and the size of the pictures it gets (`lab:` lines).
  It also has SceRemotePlay's own code (its Glint constructor and block builder, by their offsets in its image) build
  the block on a new object in its heap, and logs every word where this helper's block differs.
  A second marker, `lab-scan`, makes it read (only) SceRemotePlay's heap while a Go Live of the Remote Play (legacy)
  method is running, find the parameter block of that live session and log it, the session's fields and the encoder's
  status against the block this helper builds for the same profile.
  Lab mode on the console showed 13.60's block built by SceRemotePlay's own code differs from this helper's in one word
  of 188 (offset `0xdc`: `0x23`, not the `0xffbf5f14` its read-only data suggested); with its block the encoder opens,
  **Start is accepted**, and the picture headers and H.264 pictures come out. The helper's block now has `0x23`.
  The file is removed at start, so the next start is a normal one.
  (The helper looked for that file and for the module images with `access()`, which checks the real
  user's rights and fails in the root-only data folder; it uses `stat()` now.)
- Wireless Go Live on 13.60: with the encoder started, the picture was flat for the whole Go Live (a 218-byte
  key frame and 41-byte pictures: viewers saw a black screen). Lab mode, the kernel log and a read of the block of a
  running Remote Play session showed the capture service sets the same scan-in for this helper's encoder as for
  SceRemotePlay's, and that the two blocks differ in six words, among them two floats at offsets `0x238` and
  `0x23c` (`0.0` in the running session, `1.0` in the default SceRemotePlay's builder leaves in the 0x88-byte
  sub-block that starts at `0x230`). `sceAvcap2EnableScanInEncode`, the arbitrator id (`12`, `0xb4`, `0xb6`,
  `0xaf`, `0xb1`), the encoder variant and SceRemotePlay's way of taking its id (a request for `RUNNING`, then
  `ChangeState` with the id's type) changed nothing. This helper's block now has `0.0` there; with it the first
  key frame is 16 KB on the console. At the end of a 13.60 session the helper also sends `ChangeState(id, "STOP")`,
  as SceRemotePlay does, before it clears its callback: until now the resource arbitrator kept the helper's id
  `RUNNING` (with a video codec budget and a scan-in slot) until the console restarted, which could starve a Remote
  Play session or the system's own capture started afterwards.
- Capture helper picture dump (console and tests): with the file `dump-video` in the data folder when a Go Live starts
  (removed at once, so it affects that Go Live only), the helper asks the encoder for a key frame every 2 s, up to 60
  times, and keeps each one with the picture headers in `video-dump.h264`. Every picture decodes by itself, so the file
  can be turned into images off the console to check what a viewer sees without needing a viewer (the core sends
  nothing while `0 watching`). The core gets the same stream as without the dump, plus the extra key frames.
## [0.6.0-alpha.2] - 2026-10-31

### Fixed
- After an update, Home no longer shows for a moment on the old core and then drops to
  "Reconnecting": the app swaps in its own core first, under "Updating…".
- Signing out says "Signing out…", not "Starting…".

## [0.6.0-alpha.1] - 2026-10-31

### Changed
- The update offer says only which version is new, not which one you have.

### Added
- Guides: [VOICE_AND_GO_LIVE.md](VOICE_AND_GO_LIVE.md) (calls and Go Live, step by step) and
  [TROUBLESHOOTING.md](TROUBLESHOOTING.md); screenshots in the README; the roadmap as it went.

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

### Security
- The app and core share a key made at each core start (the app reads it from its own
  install folder, which other homebrew and the console's browser do not see): every control
  request and the call's audio link carry it, so another payload or a web page cannot read
  chats, speak or listen in the call, or knock the app off it. `make stop` reads the key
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

### Fixed
- App: a message taller than the screen no longer jitters when focused; Up/Down read through it.
- App: server members in chat show their own picture, not placeholder art.
- Core: heartbeats could be starved while the gateway delivered a steady stream of events.
- App: SIGPIPE crash when the core closed a connection; abort in the JSON parser (the runtime
  libc reported an empty decimal point; decimals parsed short).
- Core: the TLS random generator was shared between threads without a lock.

### Changed
- Core: each web connection is served on its own thread; rate-limited REST calls retry once.
- App: messages arrive by long poll; images load on their own thread; text fitting and
  wrapping are cached; message lists are shared copy-on-write.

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

[Unreleased]: https://github.com/abhi245y/ps5-discord/compare/v0.6.0-alpha.2...HEAD
[0.6.0-alpha.2]: https://github.com/abhi245y/ps5-discord/compare/v0.6.0-alpha.1...v0.6.0-alpha.2
[0.6.0-alpha.1]: https://github.com/abhi245y/ps5-discord/compare/v0.5.0-alpha.1...v0.6.0-alpha.1
[0.5.0-alpha.1]: https://github.com/abhi245y/ps5-discord/compare/v0.2.0-alpha.1...v0.5.0-alpha.1
[0.2.0-alpha.1]: https://github.com/abhi245y/ps5-discord/releases/tag/v0.2.0-alpha.1
[0.1.0]: https://github.com/abhi245y/ps5-discord/releases/tag/v0.1.0
