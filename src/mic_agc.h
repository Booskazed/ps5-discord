// SPDX-License-Identifier: AGPL-3.0-or-later
// Slow automatic level for the outgoing mic. Speech frames clearly above the noise
// steer a boost toward a normal speaking level, and only those frames get it: pauses,
// room noise and the hiss of a quiet mic go out as captured, so boosting the voice
// does not boost the hiss. The gain glides across each frame (no steps), and the peak
// guard keeps a frame under full scale. Zero-initialize; zero again when the mic
// source changes.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define MIC_AGC_TARGET 2500.0f // speech frame RMS (the DAC mic at gain 5 sits near it)
#define MIC_AGC_MIN_DB 0.0f   // never quieter than captured: a loud mic (WH-1000XM4) is left alone
#define MIC_AGC_MAX_DB 18.0f  // AirPods and the DAC mic settled at the old +12 cap (2026-11-24)
#define MIC_AGC_UP_DB 0.06f   // the settled boost, per 20 ms speech frame: 3 dB/s
#define MIC_AGC_DOWN_DB 0.2f  // per 20 ms speech frame: 10 dB/s
#define MIC_AGC_ATTACK_DB 9.0f  // the applied boost per frame as speech starts (2 frames to +18)
#define MIC_AGC_HOLD 8          // frames the boost stays after the last voiced one (gaps between words)
#define MIC_AGC_RELEASE_DB 1.0f // per frame back to unity in a pause (~0.35 s from +18)
#define MIC_AGC_PEAK 29000.0f // about -1 dBFS

typedef struct {
    float db;   // the boost this source has settled on for speech
    float cur;  // the boost applied now (db while speaking, 0 in pauses)
    int hold;   // frames left before a pause releases the boost
    float last; // linear gain at the end of the previous frame (0: none yet)
} mic_agc;

// Scales pcm in place. speech: the VAD's verdict for this frame. floor: frames at or
// below this RMS are not speech for the boost (pass a few times the VAD threshold, so
// an empty jack or the hiss that keeps the VAD open is left as captured). Returns the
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
    const int voiced = speech && rms > floor && rms > 1;
    if (voiced) {
        float step = 20.0f * log10f(MIC_AGC_TARGET / rms) - a->db;
        step = step > MIC_AGC_UP_DB ? MIC_AGC_UP_DB : step < -MIC_AGC_DOWN_DB ? -MIC_AGC_DOWN_DB : step;
        a->db += step;
        a->db = a->db > MIC_AGC_MAX_DB ? MIC_AGC_MAX_DB : a->db < MIC_AGC_MIN_DB ? MIC_AGC_MIN_DB : a->db;
    }
    const float want = voiced || a->hold > 0 ? a->db : 0.0f;
    if (voiced)
        a->hold = MIC_AGC_HOLD;
    else if (a->hold > 0)
        a->hold--; // MIC_AGC_HOLD pause frames keep the boost, the next one releases
    float move = want - a->cur;
    move = move > MIC_AGC_ATTACK_DB ? MIC_AGC_ATTACK_DB : move < -MIC_AGC_RELEASE_DB ? -MIC_AGC_RELEASE_DB : move;
    a->cur += move;
    float g = powf(10.0f, a->cur / 20.0f);
    if (peak * g > MIC_AGC_PEAK)
        g = MIC_AGC_PEAK / peak; // this frame only: the settled boost stays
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
