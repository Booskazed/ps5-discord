# DualSense USB runtime

This folder provides the USB runtime, ownership lock and PCM framing used by
the core and controller-audio helper. Direct USB controller audio and Remote Play
Go Live are parked. Their code still links this runtime.
Current TV / Controller audio uses the overlay's SceShellUI relay instead.

Keep this folder. Root builds compile its sources and root tests exercise them.
App packaging builds the virtual-pad service in
[`../vpad-probe/`](../vpad-probe/README.md), which also links this runtime.

Historical USB results do not establish broader firmware support.

## Files

- `ds5_usb.c`, `ds5_usb.h`: single-owner USB runtime and callbacks; API version 1.
- `ds5_usb_owner.c`, `ds5_usb_owner.h`: cross-process ownership and recovery.
- `ds5_usb_format.h`: descriptor validation and interface-index discovery.
- `ds5_usb_pcm.h`: controller decoding, route reports and PCM mapping.
- `pcm_stream.c`, `pcm_stream.h`: bounded nonblocking core audio adapter.
- `bridge_main.c`: legacy standalone wrapper with PCM/UDP IPC and watchdog.
- `test_usb.c`: portable runtime and framing tests.
- `MANIFEST.json`: hashes of current tracked source inputs. It is not a release
  artifact manifest or a claim of hardware validation.

## Build and tests

From this folder, with an installed SDK:

```sh
make PS5_PAYLOAD_SDK=../../.deps/ps5-payload-sdk
make test HOST_CC=clang
make analyze PS5_PAYLOAD_SDK=../../.deps/ps5-payload-sdk
```

The standalone target is `ds5-usb-bridge.elf`.
Root `make test` also runs bridge and ownership checks.
These build and test commands do not deploy to a console.

## Embedded API

Run `ds5_usb_run` on a dedicated thread. All callbacks run on that USB thread.
Copy borrowed buffers into bounded queues and return promptly.

| Callback | Contract |
| --- | --- |
| `controller` | Decoded buttons, axes and triggers, plus a borrowed 64-byte report. |
| `microphone` | Mono S16 PCM, zeroed while physically muted. Frames are not bytes. |
| `playback` | Fill stereo S16 PCM and return frames supplied. Missing frames become silence. |
| `route` | A route/mute report completed, including initial state. |
| `service` | Bounded IPC/control work: 0 continues, 1 stops, -1 fails and cleans up. |
| `log` | Borrowed diagnostic text. |

Initialize with `ds5_usb_default_config`. For a lifecycle-controlled call,
set `duration_ms = 0`. Request stop with `ds5_usb_request_stop` and join
before destroying queues. The library does not fork; the outer caller must
supervise USB ioctls. A finite duration may be set up to one hour.

Only one runtime may run per process. Concurrent attempts return `DS5_USB_BUSY`.
Cross-process callers must also use the ownership API. Keep the owner lock
through verified handback and recovery.

The core contract is 48 kHz mono capture and stereo playback, signed 16-bit
little-endian. Opus uses 960-sample, 20 ms mic frames.
USB microphone grains vary: packets can contain 47, 48 or 49 samples, and one
callback can contain up to 784 frames. Accumulate complete voice frames.
Do not assume fixed callback lengths.

Decoded button masks differ from Chiaki's masks. Convert fields explicitly.
The raw report retains motion/touch data, but the decoded structure covers
buttons, sticks, triggers and touchpad click.

## USB formats and routing

Descriptor-selected UAC1 uses stereo S16LE microphone data and four-channel
S16LE output at 48 kHz. Interface indices come from descriptor order, not USB
interface numbers. The tested controller used mic endpoint 0x82, output 0x01,
HID IN 0x84 and HID OUT 0x03.

One thread completes and resubmits six USB_FS slots. Reset requested lengths
on resubmission and use actual microphone lengths. Output carries 384 PCM
bytes per millisecond; the endpoint's maximum packet size is 392 bytes.

Output channels 0/1 carry audio; haptic channels 2/3 stay zero.
Headphones receive stereo. Speaker output downmixes to the right audio channel.
Q15 gains saturate at signed 16-bit limits. Route changes are debounced for 100 ms.
Headset detection selects the jack microphone when reported; the internal mic
is forced only when no headset microphone is detected (#8, Booskazed's PR #10).
Physical mute zeros microphone PCM without stopping incoming call playback.

Cleanup closes transfers, restores the audio configuration and verifies physical
handback. Recovery code handles an interrupted owner. A forced kill cannot
guarantee restoration. A released lock alone is not proof of successful cleanup.

## Legacy standalone wrapper

The wrapper connects to `127.0.0.1:9042/TCP` before taking USB.
It sends mono mic bytes and receives stereo playback bytes.
It forwards raw reports to `127.0.0.1:9043/UDP`, one 64-byte report per datagram.
The current core has no UDP controller receiver. The wrapper alone therefore
does not preserve game control while owning USB.
It is not the app's authenticated controller service on port 9045.

Playback primes 60 ms and bounds the queue at 200 ms. Partial stereo frames
survive TCP fragmentation. Microphone backpressure drops new grains without
blocking or discarding a partly sent sample. EOF releases the device.
The wrapper does not reconnect.

Default duration is five minutes. The watchdog requests termination at duration
plus 13 seconds and kills at plus 15 seconds. `DURATION_MS` changes that limit.
The wrapper does not sign in, start a call or read Discord credentials.

## Historical validation and limits

The original 2026-10-27 tests on DualSense 054c:0ce6 established controller input,
audible mic capture, speaker music playback and headphone handoff.
A 60-second duplex run recorded 2,879,208 input frames, 2,879,232 output frames,
29,919 HID reports and four handoffs, without reported ring underruns or overruns.

The extracted standalone bridge passed cross-compilation, ASan/UBSan checks and
Clang static analysis at that time. That snapshot did not validate the packaged
wrapper in a Discord call. Its louder speaker-loopback profile was not retested.
Later controller-service tests are described in the vpad guide.
The runtime has no acoustic echo cancellation. Do not treat historical
measurements as current release acceptance.

## License and references

New code is [AGPL-3.0-or-later](../../LICENSE).
USB takeover follows the Ghostcontrol-derived approach.
HID fields are documented in
[Linux hid-playstation](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)
and [dualsensectl](https://github.com/nowrep/dualsensectl/blob/main/main.c).
USB_FS behavior follows the SDK's FreeBSD USB API and
[FreeBSD usb_generic.c](https://github.com/freebsd/freebsd-src/blob/releng/11.4/sys/dev/usb/usb_generic.c).
