// SPDX-License-Identifier: AGPL-3.0-or-later
// Zero-initialize one state per sink. The first block starts at the saved volume.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    float gain;
    int started;
} headset_volume;

// 0 = mute; 1..10 = (step - 10) * 4 dB. Attenuation only.
static inline float headset_volume_gain(int step)
{
    if (step <= 0) return 0;
    if (step >= 10) return 1;
    return powf(10.0f, (step - 10) * 0.2f);
}

static inline float headset_volume_begin(headset_volume *v, float target)
{
    float previous = v->started ? v->gain : target;
    v->gain = target;
    v->started = 1;
    return previous;
}

// One linked-channel linear ramp per block; the last frame reaches target exactly.
static inline float headset_volume_frame(float previous, float target, size_t i, size_t frames)
{
    return i + 1 == frames ? target : previous + (target - previous) * ((float)(i + 1) / frames);
}

static inline void headset_volume_apply(headset_volume *v, int16_t *pcm, size_t frames, int channels, int step)
{
    if (!frames || channels <= 0) return;
    const float target = headset_volume_gain(step);
    const float previous = headset_volume_begin(v, target);
    if (previous == 1 && target == 1) return; // exact unity, including INT16_MIN
    for (size_t i = 0; i < frames; i++) {
        const float gain = headset_volume_frame(previous, target, i, frames);
        for (int ch = 0; ch < channels; ch++)
            pcm[i * (size_t)channels + ch] = (int16_t)(pcm[i * (size_t)channels + ch] * gain);
    }
}

// Native float sinks keep their precision (USB also supports 24/32-bit PCM).
static inline void headset_volume_apply_float(headset_volume *v, float *pcm, size_t frames, int channels, int step)
{
    if (!frames || channels <= 0) return;
    const float target = headset_volume_gain(step);
    const float previous = headset_volume_begin(v, target);
    if (previous == 1 && target == 1) return;
    for (size_t i = 0; i < frames; i++) {
        const float gain = headset_volume_frame(previous, target, i, frames);
        for (int ch = 0; ch < channels; ch++)
            pcm[i * (size_t)channels + ch] *= gain;
    }
}
