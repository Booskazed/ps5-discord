# USB audio probe and descriptor tests

Keep this folder: root `make test` compiles `uac_desc_test.c` and includes
`uac_desc.h`. Those checks cover the descriptors used by the production USB
headset driver in `src/usb_headset.cpp` and `src/uac_desc.h`.
The standalone hardware probe is optional.

## Standalone probe

The probe is independent of the DualSense bridge. It selects the first
non-Sony (`VID != 054c`) `/dev/ugen*.*` device with AudioStreaming interfaces in
its current configuration. Dumps the entire configuration to the log. Supports
UAC1 Type I PCM at 48 kHz and UAC2 PCM with runtime clock `GET_RANGE`/`GET_CUR`
verification. Prefers stereo S16 playback and mono S16 capture; accepts mono
playback, stereo capture (downmixed), and wider PCM (converted to/from S16).

Plays 1 kHz at -12 dBFS for four seconds, then records six seconds while sending
silence. Playback-only and capture-only devices run their available direction.
Writes `/data/ps5-discord/usb-audio-probe.log` and, when samples were received,
`/data/ps5-discord/usb-audio-probe.wav` (48 kHz mono S16). Logs also use the same
payload-loader stderr channel. Previous outputs are
replaced. Short recordings contain received samples only; errors/short captures
produce a failure result and preserve any partial WAV.

Build and host test from this folder (no deployment):

```sh
make test
make PS5_PAYLOAD_SDK=../../.deps/ps5-payload-sdk
```

Run manually with an already-running payload loader:

```sh
nc --send-only <ps5> 9021 < usb-audio-probe.elf
```

Only audio control/streaming interfaces are queried for attached drivers and
detached. HID interfaces receive no requests or detach calls. Cleanup stops and
closes FS transfers before selecting audio alt 0: upstream
[`ugen_set_interface`](https://github.com/freebsd/freebsd-src/blob/releng/11.0/sys/dev/usb/usb_generic.c)
implicitly uninitializes FS. If any driver was detached, `USB_DEVICEENUMERATE`
requests handback; this resets the whole device and can briefly reconnect its
HID interface. Driver reattachment is not verified. Without a detach (normally
the rejected UAC2 DAC), cleanup leaves alt 0 without a reset.

Timing assumptions follow upstream FreeBSD 11
[`usb_transfer.c`](https://github.com/freebsd/freebsd-src/blob/releng/11.0/sys/dev/usb/usb_transfer.c)
and SDK `usb_ioctl.h`: no `USB_FS_MAX_FRAMES_PRE_SCALE`; each FS frame entry is
one service interval. HS `bInterval=1` means 125 us, six 48 kHz samples, 24 bytes
for stereo S16; full-speed `bInterval=1` means 1 ms, 48 samples, 192 bytes.
HS intervals 1..4 and full-speed interval 1 are accepted; larger HS intervals
are rejected because upstream caps `fps_shift` at 3. Actual `USB_FS_OPEN`
`max_frames`, `max_packet_length`, and buffer size are logged and checked.
**PS5 HS scheduling remains unverified on hardware.**

Synchronous/adaptive output uses fixed packets. Async output is attempted with
fixed packets too; feedback endpoint is logged but not read, so drift is
expected. Clock selectors choose the first resolvable source and verify/select
its pin; non-unity clock multipliers are logged and rejected. UAC2 range replies
are bounded to 64 subranges. No feature-unit mute/volume controls are changed.
The watchdog sends TERM at 13 s and KILL at 15 s. A forced stop can prevent
cleanup/handback; unplug/replug the audio device if that happens.
