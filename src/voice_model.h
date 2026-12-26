// SPDX-License-Identifier: AGPL-3.0-or-later
// Takes noise out of the microphone with DPDFNet (large, 48 kHz), on a thread of its own.
#pragma once
#include <stdint.h>
enum { VOICE_MODEL_NOISE = 2 };
// All under the voice engine's lock. Opens a model the first time it is wanted. Returns those that work now: while there
// is one, give it the frames. Off and on again: a new chance. talking: 1 yes, 0 no, -1 nobody hears it now.
// A change waits a little for a moment without a voice, as the sound gets older or younger with it.
int voice_model_update(int want, int talking);
void voice_model_frame(int16_t pcm[960]); // one 20 ms frame, replaced by cleaned sound of 90 ms ago
const char *voice_model_state(int model); // any thread: "on", "paused", "off" (gave up for this call), "" before the first cleaned sound
void voice_model_reset(void); // nothing from before this call may come out again
