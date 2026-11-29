# Overlay engine and audio relay

The engine loads the app's overlay into SceShellUI. It owns process identity,
symbol resolution, hooks, scenes, file channels, input capture and teardown.
The [UI layer](../app/README.md) owns layout and call controls.

## Engine map

- `parent.cpp`: loader modes, SceShellUI targeting, symbol resolution and supervision.
- `protocol.hpp`: request/status formats, build identity, modes and symbol tables.
- `hook.hpp`: atomic 16-byte patches, trampolines and page protection.
- `worker.cpp`: Update/pad hooks, scene lifecycle, Builder methods and file polling.
- `relay_worker.inc`: the Service worker's audio thread and connection lifecycle.
- `relay_audio.hpp`: bounded playback queue, priming and drift correction.
- `log_rotation.hpp`: 1 MiB rotation with one previous log.
- `../../vendor/shellui-loader/`: pinned loader sources and provenance.

The worker creates its own overlay scene and runs UI callbacks on the UI thread.
It polls `text.bin` and `chat.bin`, writes actions to `cmd.bin`, and writes
messages to `send.bin`. A core heartbeat keeps the service active.
The UI becomes inert when the core stops. Worker logging serializes writers
before rotation so concurrent hooks and relay activity cannot replace a backup twice.

## TV / Controller relay

The relay is part of the Service worker, not a separate injection.
Booskazed proposed and investigated SceShellUI audio that survives game foregrounding
in [issue #11](https://github.com/abhi245y/ps5-discord/issues/11).

The core owns routing and Discord audio. The relay only plays stereo PCM and
captures mono PCM. It does not call Mono. Missing optional audio/socket functions
disable the relay without making them required for every visual diagnostic mode.

### Connection and framing

The core accepts the relay on loopback TCP port 9046, alongside app PCM on 9042
and the parked controller transport on 9045. The relay authenticates with the
same 64-byte control key and waits for `OK`. A second relay is rejected.

SceShellUI reads the key from
`/user/data/homebrew/PPSA99072/control.key`. Reconnect attempts are one second apart.
Use `TCP_NODELAY`, `SO_NOSIGPIPE`, `MSG_DONTWAIT` and `poll`.
Do not use `MSG_NOSIGNAL`; it breaks sends on the tested firmware.

Each frame has a four-byte header: type u8, flags u8, payload length u16
little-endian. Payloads are at most 4,096 bytes.

| Direction | Type | Payload and flags |
| --- | --- | --- |
| Core to relay | `C` | No payload. Bit 0 requests playback; bit 1 requests microphone capture. |
| Core to relay | `P` | Stereo S16LE, 48 kHz; length divisible by four. |
| Relay to core | `M` | Mono S16LE, 48 kHz; even length. |
| Relay to core | `S` | No payload. Bits 0/1 report AudioOut/AudioIn open; bit 2 reports mic unavailable. |

Unknown frame types are consumed and skipped. Invalid sizes disconnect.
Partial headers, payloads and writes preserve framing. A full transmit queue
disconnects rather than dropping part of a frame.
The wire contract is in `../../../src/voice_relay.h`.

### Routing and microphone liveness

TV / Controller is picker choice 1, using the existing `ROUTE_APP` owner.
Each direction chooses its transport independently:

- Output uses the connected relay, otherwise the app PCM socket.
- Input prefers the connected app if mic bytes arrived within 500 ms, or capture
  became wanted less than 1,000 ms ago. Capture is wanted only during a call,
  while unmuted and not deafened. Each transition to wanted renews that grace.
- Otherwise Input uses the relay if connected and its mic is available.
  If not, it falls back to the app socket.
- Both used and discarded app mic bytes refresh liveness. A resumed app can
  take input back even though its socket stayed connected during suspension.

Automatic keeps normal device priority. Its app fallback uses these same relay rules.
A lost relay does not rewrite saved picks. Transport changes clear stale playback
and microphone buffers. Playback goes to one transport only.
The core applies Call volume. PS5 system volume controls this output;
Headphone volume does not apply.

**Playback opens the MAIN port** with
`sceAudioOutOpen(0xff, 0, 0, 256, 48000, 1)`.
PERSONAL is not used because it could play other people's voices through the
controller speaker. TV / Controller does not take USB ownership and works
with a controller connected by Bluetooth or USB.

The core sends directional control changes. Standby closes AudioOut and AudioIn.
Mute and deafen close the directions they disable. The relay keeps its mic closed
while app input wins. Mic failure is latched unavailable for that connection.

### Loading and pending picks

If the overlay isn't loaded during a call that uses TV / Controller, the core shows one
**Overlay not loaded** notification. Picking TV / Controller while the overlay is off asks
to load it, and uses a core-owned pending pick:
`POST /api/voice/relay_pick` with `{"dir":"output"}` or `{"dir":"input"}`.
It enables the overlay and requests its normal reload. Only an authenticated
relay connection commits the direction preference. Refusal, terminal failure
or a 90-second timeout leaves that direction unchanged and restores the previous
overlay preference. A second pending pick is rejected.
`/api/voice.overlay` reports `relay` and the latest optional `pick`.

### Playback queue and teardown

Each pass handles at most one 256-frame playback grain and one 256-sample
capture grain. The queue holds at most 9,600 stereo frames (200 ms).
It primes at 2,560 frames, about 53 ms, before playback starts or restarts.
Empty priming outputs silence. Running dry mid-grain counts as an underrun.

Above the 3,584-frame target, smoothed Q16 interpolation consumes extra source
frames to follow the slower console audio clock. Phase survives between grains.
Below target, playback consumes 1:1. The queue cap drops oldest complete frames.

Teardown sets an atomic stop flag and waits up to two seconds before joining
a completed relay thread. A blocked AudioIn call cannot be interrupted.
Its static context and mapping remain valid until SceShellUI restarts.
Never free them while that thread can still run.

## Host coverage and hardware limits

`overlay/tests/relay.cpp` covers framing, queue bounds, priming and drift.
`overlay/tests/worker.cpp` covers standby, directional audio and optional functions.
`tests/pcm_engine.c` covers app/relay handover, stale mic drain, partial writes,
mic failure, pending picks and overlay availability.

Host tests cannot prove console audibility, mic sharing, hook safety or long-session
stability. Check app/game transitions, reconnects, mic failures and queue telemetry
on supported hardware before a release.
