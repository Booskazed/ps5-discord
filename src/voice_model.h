// SPDX-License-Identifier: AGPL-3.0-or-later
// Cleans the microphone with two networks, each on its own thread: LocalVQE takes the call's echo out, then DPDFNet
// (large, 48 kHz) the noise.
#pragma once
#include <stdint.h>
enum { VOICE_MODEL_ECHO = 1, VOICE_MODEL_NOISE = 2 };
// All under the voice engine's lock. Opens a model the first time it is wanted. Returns those that work now: while there
// is one, give it the frames. Off and on again: a new chance. talking: 1 yes, 0 no, -1 nobody hears it now.
// A change waits a little for a moment without a voice, as the sound gets older or younger with it.
int voice_model_update(int want, int talking);
void voice_model_call(const int16_t *stereo); // the call as it goes to the speaker, every tick before the microphone
void voice_model_skip(int samples);           // microphone samples that were dropped and never get here
void voice_model_frame(int16_t pcm[960]); // one 20 ms frame, replaced by cleaned sound of 91 (echo), 110 (noise) or 141 ms ago
const char *voice_model_state(int model); // any thread: "on", "paused", "off" (gave up for this call), "" before the first cleaned sound
void voice_model_reset(void); // nothing from before this call may come out again
