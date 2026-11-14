// SPDX-License-Identifier: AGPL-3.0-or-later
// Linked-channel peak limiter for normalized PCM. Zero-initialize one state per stream.
#pragma once

#include <math.h>
#include <stddef.h>

#define AUDIO_CEILING 0.89125094f // -1 dBFS

typedef struct {
    float gain;
} audio_limiter;

static inline void audio_limit(audio_limiter *l, float *pcm, size_t frames, int channels, int rate)
{
    float peak = 0;
    for (size_t i = 0; i < frames * (size_t)channels; i++) {
        float v = fabsf(pcm[i]);
        if (v > peak)
            peak = v;
    }
    const float target = peak > AUDIO_CEILING ? AUDIO_CEILING / peak : 1;
    const float release = 1 - expf(-1.0f / (0.150f * rate));
    if (l->gain <= 0)
        l->gain = 1;
    if (target < l->gain)
        l->gain = target; // attack before the block, without flattening its peaks
    for (size_t i = 0; i < frames; i++) {
        l->gain += (target - l->gain) * release;
        for (int ch = 0; ch < channels; ch++)
            pcm[i * (size_t)channels + ch] *= l->gain;
    }
}
