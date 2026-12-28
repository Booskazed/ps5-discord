// SPDX-License-Identifier: AGPL-3.0-or-later
// Watching one person's Go Live stream (stream.h is the sending side). Asks the gateway for the stream,
// opens the stream's own voice connection, repairs and decrypts its video, and hands whole frames to the app.
// Its sound goes into the call's mix (voice_audio.h). One stream at a time, never while we are live, no reconnect: whatever goes wrong ends it.
#pragma once
#include <cJSON.h>
#include <stddef.h>
#include <stdint.h>
#include "camera.h" // CAMERAS

// The app's link, 127.0.0.1 only. The app sends the 64-byte core key, then reads messages for as long as it likes:
//   'W' 'V', codec (0 H.264, 1 H.265), flags, then little-endian u32: payload bytes, RTP time (90 kHz), frame number.
//   The payload is one whole frame, Annex B, at most WATCH_FRAME_MAX. Without a payload: flags WATCH_END, the stream is
//   over and its last picture must go.
// The flags' bits 2-3 (WATCH_TURN_SHIFT) say how far a camera's picture is to be turned clockwise: 0, 90, 180 or 270
// degrees. 0 for a stream and with WATCH_END.
// The app may send single bytes 'K': its decoder needs a keyframe; or 0x80 + n: the sound is to wait n times 20 ms for
// the picture (vau_show_delay). A gap in the frame numbers means that frames were
// dropped on the way; the next frame sent is then a keyframe.
#define WATCH_PORT 9043
#define WATCH_CAMERA_PORT 9044 // the same for the camera in slot 0; no 0x80 + n there: its sound is the person's voice
#define WATCH_CAMERA2_PORT 9047 // and for slot 1 (9045 and 9046 are taken, voice_audio.h)
#define WATCH_HEAD 16
#define WATCH_FRAME_MAX (1u << 20)
enum { WATCH_KEY = 1, WATCH_END = 2 };
#define WATCH_TURN_SHIFT 2

int watch_init(void); // opens the link and starts its thread. 0 on success
// The stream of `owner` in the connected call. 0 when asked, else -1 with *why.
int watch_start(const char *owner, const char **why);
// The camera of `owner` (camera.h): CAMERAS at most, each person's once, beside a stream or alone, and never while we are live.
// Returns its slot, else -1 with *why.
int watch_camera(const char *owner, const char **why);
void watch_stop_stream(const char *whose); // NULL: whoever it is; else only this person's
void watch_stop_camera(const char *whose); // NULL: all; closed when this returns
void watch_stop(void);        // all
cJSON *watch_json(int which); // {"state" ("off", "starting", "live", "error"), "user", "error"}: 0 the stream, 1.. the camera in slot which - 1; asked for last
int watch_wait_stopped(int timeout_ms); // for all
// Gateway thread, as stream.h: ops 20 and 19.
cJSON *watch_take_gateway(void); // then exactly one of the next two
void watch_sent_gateway(void);
void watch_return_gateway(cJSON *op); // takes op
int watch_gateway_pending(void);
void watch_forget_gateway(void);
void watch_on_dispatch(const char *type, cJSON *d); // STREAM_*; ignores every key but its own
