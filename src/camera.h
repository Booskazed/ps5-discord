// SPDX-License-Identifier: AGPL-3.0-or-later
// Watching a friend's camera in the call. Cameras come over the call's own connection: the sound engine sorts their
// packets out (vau_video) and a thread of its own repairs, decrypts and hands whole pictures on. Nothing runs and nothing
// is kept while no camera is open. ponytail: one camera at a time; more need a thread's worth of state each and the
// measurement of what the console can decode.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CAMERA_FRAME_MAX (1u << 20)
#ifndef CAMERA_LOST_MS // a test takes less
#define CAMERA_LOST_MS 15000 // so long without a picture: the camera is closed
#endif

// Voice thread. The numbers of a person's camera (op 12); ssrc 0: it is off. A camera that is being watched and goes off
// is closed, and stays closed when it comes back: the user opens it again.
void camera_numbers(const char *user_id, uint32_t ssrc, uint32_t rtx_ssrc);
// The call's connection begins anew or ended: nobody has a camera until op 12 says so.
void camera_forget_all(void);
// 1 when this person's camera can be opened.
int camera_on(const char *user_id);

// One whole picture (Annex B), from the camera's thread, to be turned clockwise by `turn` quarters (0..3); returns 0
// to have the camera closed. p NULL, always the last call: closed, clear the picture now; key is 1 when it is because
// no picture came for too long, CAMERA_SEALED when they came and could not be opened.
// It must not call camera_watch or camera_stop, which wait for this thread.
#define CAMERA_SEALED 2
typedef int (*camera_sink)(const uint8_t *p, size_t n, uint32_t ts, int key, int turn);
// Opens a person's camera; closes the one before. 0 when it is not on, or there is no memory.
int camera_watch(const char *user_id, camera_sink sink);
// Closes it. The sink's last call has been made when this returns.
void camera_stop(void);
// Gives back the memory of a camera that ended by itself. Leaves an open one alone.
void camera_tidy(void);
// Who is watched now, and the picture's number; 0 when nobody.
uint32_t camera_watched(char user_id[32]);
// How large the watched picture is wished for: op 15's number for it. Discord's steps (its MediaSinkWantsLadder, budget
// 1280x720): 100 is 1280x720, 90 896x504, 80 672x378, 70 640x360, 60 512x288, 50 416x234, 30 320x180. Its own app asks for
// 100 only when one camera is shown large, and for less with more cameras or a smaller place.
// ponytail: we begin at 640x360: larger ones did not always open. More once that is understood.
#define CAMERA_WISH 70
typedef struct { int wish; unsigned refused; int64_t since, steady; int tried; } camera_size;
// After each picture that came whole; opened 0: it could not be decrypted. 1 when a smaller one is to be asked for:
// three in a row over 2.5 s, which leaves the sender time for the step before. It goes up again only by camera_larger.
int camera_smaller(camera_size *s, int opened, int64_t now_ms);
// 1 once, after 20 s in which every picture opened: the largest is asked for (100), and camera_smaller goes back from it.
int camera_larger(camera_size *s, int64_t now_ms);
// 1 when the largest has brought no picture for 4 s (the last one was at seen_ms): back too, long before CAMERA_LOST_MS.
int camera_stuck(camera_size *s, int64_t seen_ms, int64_t now_ms);
uint32_t camera_wanted(int *wish); // the watched picture's number and its wish, which belong together; 0 when nobody is watched
// The app lost the thread of it: a whole picture, please.
void camera_ask(void);
