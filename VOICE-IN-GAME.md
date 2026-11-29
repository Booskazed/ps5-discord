# Voice in game: SceShellUI audio relay (issue #11)

Handoff notes for this worktree. Status as of 2026-11-27: 13.00 hardware probe passed; core/worker relay implemented
and host-tested. First integrated console test found the mic-sharing conflict recorded below; fixes await console retest.

## Where things are

- Worktree: `/home/arl/Documents/code/ps5-discord-voice-ingame`, branch `feat/voice-in-game`.
  Based on `feat/usb-headset` at `e07f7e6`, because the feature plugs into that branch's audio routing.
- Contributor reference, read-only: `/home/arl/Documents/code/ps5-discord-booskazed`.
  It's a detached checkout of `Booskazed/lab/audio-out-probe` at `7984d21`, fetched through the
  `booskazed` remote. Their write-up is the 2026-11-23 comment on issue #11.
- Task 1 implements the core and Service worker transport. App and overlay picker UI changes
  remain task 2. The lab probe and its hardware evidence are preserved below.

## The idea (from Booskazed, issue #11)

- When a game starts, the Discord app is suspended; its PCM socket stays connected. The kernel log shows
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

## Chosen design

1. Choice 1 is **TV / Controller**, the existing `ROUTE_APP` owner with two transports.
   Output uses the authenticated relay whenever connected, otherwise the app PCM socket.
   Input uses the app while live: its socket is connected, plus either mic bytes arrived within
   500 ms or capture became wanted less than 1000 ms ago. Capture is wanted while attached, unmuted
   and not deafened; each transition to wanted renews the first-byte grace. Otherwise input uses
   a connected relay with an available mic, falling back to the app socket if none is available.
   Both read and discarded app bytes refresh liveness, so resumed app capture takes input back
   through the existing switch/stale-discard path. Relay control keeps mic=0 while app input wins.
   Playback goes to one transport only. `call_volume` applies; `headset_volume` does not,
   because PS5 system volume controls this output.
2. Automatic retains its existing priority. Its last fallback, `ROUTE_APP`, therefore uses
   the relay too when connected. Relay loss falls back to the app without changing saved picks.
3. The relay runs in one thread inside the existing Service worker, after pad-hook installation.
   It never calls Mono. Standby keeps AudioOut and AudioIn closed; directional control opens
   only what the core wants during a call. Missing optional functions disable only the relay.
4. Picking choice 1 while the overlay needs loading uses a **core-owned pending pick**.
   `POST /api/voice/relay_pick` with `{"dir":"output"}` or `{"dir":"input"}` enables the
   overlay and calls `overlay_reload()`, the same home-screen restart as the app's load card.
   Only a relay connection commits `speaker=1` or `microphone=1`. Refusal, terminal overlay
   failure, or a 90 s timeout leaves the direction preference untouched and restores the previous
   overlay preference. A second pending pick is rejected. An already connected relay commits
   immediately. `/api/voice.overlay` reports `relay` and the latest `pick` (`seq`, `dir`, `result`);
   `pick` is absent before the first request since core start.
5. No separate route number or relay-only overlay mode. Picker labels/dialogs remain task 2.

## Integration map

**Core: `src/voice_audio.c`, `src/voice_audio.h`, `src/voice_relay.h`**
- Port 9046 is accepted alongside app 9042 and controller 9045, loopback-only. All use the
  same 64-byte control key and `core_key_ok()`. The relay gets `OK`, like the controller;
  a second relay is rejected. Its framed parser and bounded partial-write queue are separate
  from `pcm_clients` raw byte alignment.
- `route_client_dir()` selects choice 1's transport per direction. Existing owner/fd changes
  reset playback and mic buffers. Unselected app capture is drained as before; stale relay
  capture is drained as frames, including partial old mic frames.
- `relay_controls()` sends desired output/input flags after admission and whenever they change.
  Controls also close audio outside calls and while that direction is deafened/muted.
- Kernel logs record connections, every sent C and received S, and active five-second byte totals.
- Pending picks serialize under the engine mutex; the engine checks their deadline and overlay
  state even outside a call. Preferences save through `prefs_set()`.

**API and preferences: `src/web.c`, `src/prefs.c`**
- Relay pick uses existing `/api` native-app, key and local access protection.
- `/api/voice` adds `overlay.relay` and optional `overlay.pick` without changing route names.
- Microphone choice 1 survives preference loading again; route bounds stay 0..4.

**Overlay: `overlay/src/core/protocol.hpp`, `parent.cpp`, `worker.cpp`, `relay_worker.inc`, `relay_audio.hpp`**
- Protocol version 13 appends optional pthread and socket/error functions. Audio resolution
  covers Service and AudioProbe; system, audio/user-service, and libkernel entries have explicit
  dispatch categories. Libkernel resolution tries names then NIDs on handles 0x1 and 0x2001.
  No strong pthread/socket/error or new math imports are added to the worker.
- One Service relay thread uses static context. Teardown sets an atomic stop flag and polls
  completion for at most two seconds before joining. A blocked capture is left alive with its
  context retained until SceShellUI restarts, and logged.
- Key path: `/user/data/homebrew/PPSA99072/control.key`. Reconnect interval: one second.
  Socket uses TCP_NODELAY, SO_NOSIGPIPE, MSG_DONTWAIT and poll; never MSG_NOSIGNAL.
- Each pass writes at most one 256-frame stereo grain and reads at most one 256-sample mono
  grain. Empty playback produces silence. Audio open/close results, controls, and five-second
  playback/underrun/queue/ratio/mic/error counters go to worker.log. Mic failure latches
  unavailable for that connection, preventing rapid open/fallback loops.
- Stereo queue caps at 9600 frames (200 ms), dropping oldest at the cap. Start/clear and a fully
  empty queue wait for 1536 frames (32 ms) before playback; idle priming outputs silence.
  Only a primed stream running out mid-grain counts as an underrun; `primes` counts playback
  restarts in each five-second log interval. Above 2048 frames,
  smoothed Q16 linear interpolation consumes about 1.005..1.013 source frames per output frame
  (output/input ratio about 0.995..0.987). Below target it consumes 1:1; fractional phase survives
  grains. No floating-point drift processing or new libm functions.

**Wire protocol (both directions, after key/OK)**
- Header: u8 type, u8 flags, u16 payload length, little-endian; length at most 4096.
- Core to relay: `C`, length 0, bit 0 play wanted, bit 1 mic wanted; `P`, stereo S16LE 48 kHz,
  length divisible by 4. Call volume is already applied.
- Relay to core: `M`, mono S16LE 48 kHz, even length; `S`, length 0, bit 0 AudioOut open,
  bit 1 AudioIn open, bit 2 mic unavailable (open/read failed).
- Unknown frame types consume and skip their payload. Invalid sizes disconnect. Partial headers,
  payloads and writes preserve framing. A full outgoing queue disconnects rather than dropping
  part of a wire frame.

**Host checks**
- `overlay/tests/relay.cpp`: fragmented/unknown/oversize frames, 1:1 below target, drift above
  target, phase continuity, bounded queue and underruns.
- `overlay/tests/worker.cpp`: relay standby, directional opens/closes, unavailable latch and
  optional-function refusal alongside existing fake-Mono checks.
- `tests/pcm_engine.c`: relay/app handover without duplicate output, fragmented mic, partial
  playback writes, mic-unavailable split transport, Automatic fallback, stale mic drain,
  second-relay rejection, and pending-pick success/timeout/reload-refusal/terminal-failure paths.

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

## First integrated console test: mic sharing (2026-11-27, firmware 13.00)

SceShellUI AudioIn was intermittent while the app held its mic: RMS stayed 0.0 for stretches
of 5–10 seconds, but speech came through at other times. Capture worked alone.
The app opens its mic whenever in a call and unmuted, regardless of Input choice
(`app/src/main.cpp:530`). A game suspends the app (`KillApp() ... withSuspend=1`) without
closing its 9042 socket; mic bytes stop. ROUTE_APP input therefore uses the live-app rule above,
with a 500 ms byte timeout and 1000 ms unmute grace. The new rule is host-tested; console retest pending.

## Still open

1. Integrated relay alongside visual hooks needs hardware validation, including game foreground,
   reconnects, mic failure, queue occupancy and drift logs. The lab result below proves audio
   APIs survive a game, not the integrated service.
2. 13.60 support remains out of scope; the visual hook refuses there.
3. A blocked AudioIn call can outlive worker teardown. Its static context and mapping remain
   valid; the next SceShellUI restart clears it.
