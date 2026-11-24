// SPDX-License-Identifier: AGPL-3.0-or-later
// Slow automatic level for the outgoing mic. Speech frames clearly above the noise
// steer the gain toward a normal speaking level; silence, noise and the VAD's
// hangover never raise it. The gain glides across each frame (no steps), and the
// peak guard keeps a frame under full scale. Zero-initialize; zero again when the
// mic source changes.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define MIC_AGC_TARGET 2500.0f // speech frame RMS (the DAC mic at gain 5 sits near it)
#define MIC_AGC_MIN_DB 0.0f   // never quieter than captured: a loud mic (WH-1000XM4) is left alone
#define MIC_AGC_MAX_DB 18.0f  // AirPods and the DAC mic settled at the old +12 cap (2026-11-24)
#define MIC_AGC_UP_DB 0.06f   // per 20 ms speech frame: 3 dB/s
#define MIC_AGC_DOWN_DB 0.2f  // per 20 ms speech frame: 10 dB/s
#define MIC_AGC_PEAK 29000.0f // about -1 dBFS

typedef struct {
    float db;   // the gain this source has settled on
    float last; // linear gain at the end of the previous frame (0: none yet)
} mic_agc;

// Scales pcm in place. speech: the VAD's verdict for this frame. floor: frames at or
// below this RMS never move the gain (pass a few times the VAD threshold, so an
// empty jack or room noise that keeps the VAD open is not turned up). Returns the
// gain at the end of this frame in dB.
static inline float mic_agc_apply(mic_agc *a, int16_t *pcm, size_t n, int speech, float floor)
{
    double energy = 0;
    float peak = 0;
    for (size_t i = 0; i < n; i++) {
        float v = pcm[i];
        energy += (double)v * v;
        if (fabsf(v) > peak)
            peak = fabsf(v);
    }
    const float rms = n ? (float)sqrt(energy / (double)n) : 0;
    if (speech && rms > floor && rms > 1) {
        float step = 20.0f * log10f(MIC_AGC_TARGET / rms) - a->db;
        step = step > MIC_AGC_UP_DB ? MIC_AGC_UP_DB : step < -MIC_AGC_DOWN_DB ? -MIC_AGC_DOWN_DB : step;
        a->db += step;
        a->db = a->db > MIC_AGC_MAX_DB ? MIC_AGC_MAX_DB : a->db < MIC_AGC_MIN_DB ? MIC_AGC_MIN_DB : a->db;
    }
    float g = powf(10.0f, a->db / 20.0f);
    if (peak * g > MIC_AGC_PEAK)
        g = MIC_AGC_PEAK / peak; // this frame only: the settled gain stays
    float g0 = a->last > 0 ? a->last : g;
    if (peak * g0 > MIC_AGC_PEAK)
        g0 = MIC_AGC_PEAK / peak; // a loud start: an edge beats clipping
    for (size_t i = 0; i < n; i++) {
        const float gi = g0 + (g - g0) * (float)(i + 1) / (float)n; // glide, no edge between frames
        long v = lrintf(pcm[i] * gi);
        pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    a->last = g;
    return 20.0f * log10f(g);
}
