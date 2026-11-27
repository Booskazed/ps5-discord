# Voice in game: SceShellUI audio relay (issue #11)

Handoff notes for this worktree. Status as of 2026-11-27: research done, 13.00 hardware probe
passed, feature not started. Everything here is uncommitted.

## Where things are

- Worktree: `/home/arl/Documents/code/ps5-discord-voice-ingame`, branch `feat/voice-in-game`.
  Based on `feat/usb-headset` at `e07f7e6`, because the feature plugs into that branch's audio routing.
- Contributor reference, read-only: `/home/arl/Documents/code/ps5-discord-booskazed`.
  It's a detached checkout of `Booskazed/lab/audio-out-probe` at `7984d21`, fetched through the
  `booskazed` remote. Their write-up is the 2026-11-23 comment on issue #11.
- Uncommitted changes, all under `overlay/`: `Makefile`, `README.md`, `src/core/protocol.hpp`,
  `src/core/parent.cpp`, `src/core/worker.cpp`, `tests/worker.cpp`. This file is new.

## The idea (from Booskazed, issue #11)

- When a game starts, the Discord app is killed, not suspended. The kernel log shows
  `KillApp() ... withSuspend=1`. The core keeps the call.
- Audio an ordinary app plays loses its output when a game takes the screen and sound. The
  system background-music sink (the one Spotify uses) has the same problem for us.
- Audio played from inside SceShellUI survives. The same holds for mic capture there.
- Their design:
  - The core opens a loopback "tap" socket (they used port 9044, authenticated with the control key).
  - The core streams stereo S16 48 kHz call audio to it and gets mono S16 48 kHz mic back.
  - A worker injected into SceShellUI through the overlay loader plays and captures.

Pitfalls they hit, worth keeping:
- Set `TCP_NODELAY` on the worker socket. Without it the mic arrives in 100 ms bursts.
- `MSG_NOSIGNAL` breaks `send()` on this firmware; use `SO_NOSIGPIPE` instead.
- `O_NONBLOCK` and `SO_RCVTIMEO` are unreliable; use `MSG_DONTWAIT` with `poll()`.
- Read one capture chunk and write one playback chunk per pass, or capture runs at about 30% speed.
- The console's audio clock runs 0.5-1.3% slow. Time-compress the queue above 8 KB; don't drop chunks.
- SceShellUI can't see `/data/homebrew`, so read the key from `/user/data/homebrew/<title>/control.key`.

## Why their branch can't be merged as is

- **It can't run next to the visual overlay.** Both share `parent.lock` and `worker.lock`.
  Whichever starts first locks out the other. Each relaunch maps another copy of the ELF into SceShellUI.
- **Every overlay mode now needs the audio functions.** They're placed before `RunningBigApp` in
  `protocol.hpp`, which makes them required. A missing one would break the stock overlay.
- **The key path is hardcoded** to `PPSA99073`, their side-by-side edition.
- **The tap always wins.** It takes app playback even with no game running, and skips call volume,
  headset volume and routing.
- **The relaunch loop** ignores settings and has no backoff.
- **The branch is mixed.** It carries many unrelated capture-lab and community commits. The voice
  commits are 90345e3..7984d21 plus eebbc1f (13.60 in the loader allow-list).
- **It won't apply to `feat/usb-headset`.** Its `voice_audio.c` changes assume the old
  `audio_clients` routing; this branch uses `output_owner` / `input_owner`.

## Chosen design (user decisions)

1. **The relay runs inside the overlay worker.** When the overlay is loaded, the Service worker
   also runs the voice relay, standing by until the user selects it. One injection, one thing for
   the core to supervise.
2. **New speaker/mic choice 5, "Console / in-game".** It goes in the call-screen picker and the overlay picker.
   - Automatic never picks it, so USB, Bluetooth and Remote Play keep priority.
   - If the relay drops, the existing fallback handling moves audio to Automatic.
3. **Picking it while the overlay is off just turns the overlay on.** Then reload, using the
   existing "Load the in-game overlay?" card. That restarts the home screen.
   - A separate `overlay_voice` setting (relay without visuals) was considered and deferred.
4. **No relay-only mode yet.** It's only needed where the overlay hook is refused (13.60), and
   it's the riskiest part.

## Integration map on this branch (line numbers at e07f7e6)

**Overlay worker**
- `overlay/src/core/worker.cpp` `run()`, around lines 820-895. In Service mode, start the relay
  after `install_pad_hook()` and before the 200 ms `for(;;)` loop. Stop it right after the loop.
- Every existing stop path ends that loop: `stop.bin`, a stale keepalive, a SceShellUI kill.
- The relay must not call Mono.
- The worker has never called `pthread_create`. If that import fails to resolve, the loader
  refuses the whole overlay (visibly, at `parent.cpp:118`). Simpler option: drive relay passes
  from the worker loop itself, checking stop and keepalive between chunks.

**Overlay protocol and loader**
- `overlay/src/core/protocol.hpp`: audio functions are appended at the end, which keeps them
  optional. This is already done in the probe.
- `overlay/src/core/parent.cpp`: the probe resolves audio functions per module, for the probe
  mode only. Service mode will need the same resolution.

**Core routing, `src/voice_audio.c`**
- Choices are mapped in `picked_owner()` (around line 1362). Automatic is decided in
  `automatic_owner()` (around 1355); leave it alone.
- `pcm_clients` currently has two roles: app on 9042, controller on 9045. Add a relay role on a
  new port, authenticated with `core_key_ok`.
- Playback in `play()`: apply call volume (already applied upstream) and `headset_volume` the same way.
- Mic in `read_mic()`: use the relay's mic only when `input_owner` is the relay.

**Prefs**
- `src/prefs.c:28-29`: `speaker` and `microphone`, max 4. Raise to 5.

**App pickers**
- Choice list: `app/src/discord/audio_devices.hpp`.
- Picker: `app/src/screens/voice.cpp:236-282` and `553-600`.
- Clamps: `app/src/client.cpp` around 1426-1432 and 1477-1478.

**Overlay picker**
- Core side: `overlay_audio_field()` in `src/overlay.c:165-213`.
- Overlay side: `overlay/src/app/discord_app.inc` around 315-361. `audio_number(...,4,...)` caps the choice at 4.

**Load prompt**
- Card: `app/src/screens/app.cpp:593-604` and `650-654`.
- Reload: `overlay_reload()` in `src/overlay.c` (around 1191). It refuses unless the overlay
  setting is on. Picking choice 5 should send `set_pref overlay 1`, then `overlay_reload`.

**Mic hand-over with the app**
- Untested. The contributor captured from SceShellUI only after the app's mic had been silent
  for 300 ms.
- With an explicit route choice, only the selected route's mic is used. Whether both processes
  can hold the mic at once is unknown.

## What was built here: lab-only `audioprobe` overlay mode

Purpose: answer on 13.00 whether audio from inside SceShellUI survives a game, and whether the
mic can be captured there. It is not the feature.

**`protocol.hpp`**
- Appends optional `sceAudioOut{Init,Open,Output,Close}`, `sceAudioIn{Open,Input,Close}` and
  `sceUserServiceGetForegroundUser`.
- Adds `Mode::AudioProbe=6` and bumps the protocol version to 12.
- `valid()` lets the probe have zero Mono entries and a deadline of up to 150 s.

**`parent.cpp`**
- Mode 6 skips Mono resolution and the one-attempt guard (`attempt.bin`).
- It resolves the audio functions from their own modules and logs every address.
- It refuses clearly if `worker.lock` or `parent.lock` is busy, which means the visual overlay is on.
- It uses a 150 s deadline. Every other mode resolves and refuses exactly as before.

**`worker.cpp`** (`run_audio_probe()`)
- No Mono and no hooks.
- Plays a 440 Hz tone at -20 dBFS and captures the mic, one 256-frame chunk of each per pass.
- Logs once a second: chunk count, output errors, mic peak and RMS, foreground user, and the app in front.
- Stops at the deadline or when `stop-probe` exists, then closes the mic and output.
- It doesn't write the Observing state, so the core never thinks the visual overlay is running.

**`Makefile`**
- Separate `audioprobe` target. Not in `all`, and never packaged: `app/tools/build.sh` copies only the service and restart ELFs.

**`README.md`**: how to run it, and its limits.

**Build and test**
- Built on the laptop because arlp-pc was booted into Windows; it takes about 3 s and 160 MB of RAM:
  ```
  cd overlay && PS5_PAYLOAD_SDK=/home/arl/Documents/code/ps5-discord/.deps/ps5-payload-sdk make -j2 audioprobe
  ```
- Host tests pass with `make test CXX=clang++`. The default g++ rejects `-fno-sanitize=function`.
- The worker's imports changed by exactly `sin` and `log10`. They come from the same library as
  the existing `pow`. They are in the shared worker blob, so they also reach the service overlay.

**Reviews**
- Codex review, advisor check, plus manual checks:
  - mic buffer 256 mono samples, matching the app's `int16_t grain[256]` with format value 1;
  - the core's `feed()` never launches or reloads with the overlay off.
- Accepted lab limits:
  - A blocked `sceAudioInInput` can't be interrupted.
  - Each run leaves a 2 MB thread stack and an ELF mapping in SceShellUI until it restarts.

## Hardware result, 13.00, 2026-11-27

Setup:
- Console at 192.168.1.22.
- Bluetooth DualSense, no cable, wired headset in its jack.
- Discord app open, overlay off.

Run:
- Sent with `nc --send-only 192.168.1.22 9021 < overlay/build/overlay-audioprobe.elf`.
- Logs pulled over FTP from `/user/data/discord-overlay-poc/worker.log` and `/data/discord-overlay-poc/loader.log`.
- Build id `954a79de55ee6030`.

Results:
- All 8 audio functions resolved. Injected with `unresolved=0`.
- `sceAudioOutOpen(0xff,0,0,256,48000,1)` returned a handle. Output had 0 errors over 150 s
  (about 188 chunks a second).
- The user heard the tone in the app, in a game, after going back to the app, and on the home screen.
- `sceAudioInOpen(foreground user,0,0,256,48000,1)` opened while the Discord app was open. It read
  at real time (about 48,000 samples a second) the whole run, including with the game in front
  (36-84 s), with no read errors.
- Mic levels followed music the user played near the mic.
- Clean exit: mic close rc 0, output close rc 0, final state 3, loader status 0.
- `sceSystemServiceGetAppIdOfRunningBigApp` returns the app id as its return value, not through
  its output argument: `0x6018` was the app, `0x8018` the game, `0xa018` the reopened app.
  The probe's `app=` field stayed -1 because it read the output argument; the id is in `app_rc`.

After the probe, turn the overlay on and press Reload overlay. That restarts the home screen and
clears the probe's leftover mapping.

## Still open

1. The relay and the overlay hook in the same worker: not tested.
2. The app and SceShellUI holding the mic during a call at the same time: not tested. The app
   probably wasn't in a call during the probe.
3. Clock-drift handling and socket details: reuse the contributor's measured fixes, listed above.
4. 13.60 support: out of scope here. The overlay hook refuses there.

## Suggested order

1. Commit the probe on `feat/voice-in-game`, or drop it. It's lab-only and not packaged.
2. Core: add the relay route and choice 5 (`voice_audio.c`, `pcm_clients`, `prefs.c`, `web.c`/`overlay.c` fields).
3. Overlay worker: add the relay in Service mode, with optional audio functions resolved for Service mode.
4. Pickers in the app and the overlay, plus the turn-on-and-reload flow.
5. Build, preview the overlay picker on the PC, get the advisor check, then a console test.
   Test with the overlay on, during a call, with a game in front.
