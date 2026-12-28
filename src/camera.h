// SPDX-License-Identifier: AGPL-3.0-or-later
// Watching friends' cameras in the call. Cameras come over the call's own connection: the sound engine sorts their
// packets out (vau_video) and a thread per open camera repairs, decrypts and hands whole pictures on. Nothing runs and
// nothing is kept while no camera is open. ponytail: CAMERAS at most; each costs a thread and some megabytes, and more
// need the measurement of what the console can decode.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CAMERAS 2 // open at once; each has a slot, 0 or 1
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

// One whole picture (Annex B) of the camera in `slot`, from that camera's thread, to be turned clockwise by `turn` quarters (0..3); returns 0
// to have the camera closed. p NULL, always the last call: closed, clear the picture now; key is 1 when it is because
// no picture came for too long, CAMERA_SEALED when they came and could not be opened.
// It must not call camera_watch or camera_stop, which wait for this thread.
#define CAMERA_SEALED 2
typedef int (*camera_sink)(int slot, const uint8_t *p, size_t n, uint32_t ts, int key, int turn);
// Opens a person's camera in `slot`; closes the one that was there. 0 when it is not on, is open in the other slot, or there
// is no memory.
int camera_watch(int slot, const char *user_id, camera_sink sink);
// Closes it. The sink's last call has been made when this returns.
void camera_stop(int slot);
// 1 once after a camera ended: it is time for camera_tidy.
int camera_ended(void);
// Gives back the memory of the cameras that ended by themselves, and the last one's thread. Leaves open ones alone.
void camera_tidy(void);
// Who is watched in `slot` now, and the picture's number; 0 when nobody.
uint32_t camera_watched(int slot, char user_id[32]);
// How large the watched picture is wished for: op 15's number for it. Discord's steps (its MediaSinkWantsLadder, budget
// 1280x720): 100 is 1280x720, 90 896x504, 80 672x378, 70 640x360, 60 512x288, 50 416x234, 30 320x180. Its own app asks for
// 100 only when one camera is shown large, and for less with more cameras or a smaller place. So do we: the largest for a
// camera that is alone, 640x360 beside another one or a stream. The sender only fills the largest because it hears how our
// line does (arrivals.h); on a bad line it takes a smaller one by itself.
#define CAMERA_LARGE 100
#define CAMERA_WISH 70
typedef struct { int wish; unsigned refused; int64_t since, steady; int tried; } camera_size;
// After each picture that came whole; opened 0: it could not be decrypted. 1 when a smaller one is to be asked for:
// three in a row over 2.5 s, which leaves the sender time for the step before. It goes up again only by camera_larger.
int camera_smaller(camera_size *s, int opened, int64_t now_ms);
// 1 after 5 s alone in which every picture opened: the largest is asked for. Not again once that one failed.
int camera_larger(camera_size *s, int64_t now_ms);
// 1 when the largest has brought no picture for 4 s (the last one was at seen_ms): back too, long before CAMERA_LOST_MS.
int camera_stuck(camera_size *s, int64_t seen_ms, int64_t now_ms);
// The largest is for one camera alone: 1 when something else opened and this one goes back, until it is alone again.
int camera_shared(camera_size *s);
typedef struct { uint32_t ssrc; int wish; } camera_want; // a watched picture's number and its wish, which belong together
// The watched pictures by their numbers, read in one go; returns how many.
_Static_assert(CAMERAS == 2, "camera_wanted sorts two");
int camera_wanted(camera_want out[CAMERAS]);
// A stream is watched (1) or not any more (0): cameras beside it are small.
void camera_beside_stream(int on);
// The app lost the thread of it: a whole picture, please.
void camera_ask(int slot);
