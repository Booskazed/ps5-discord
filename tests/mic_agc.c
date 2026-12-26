// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/mic_agc.h"

#define N 960

static float frame_rms(const int16_t *p)
{
    double e = 0;
    for (int i = 0; i < N; i++)
        e += (double)p[i] * p[i];
    return (float)sqrt(e / N);
}

static void tone(int16_t *p, float amp)
{
    for (int i = 0; i < N; i++)
        p[i] = (int16_t)lrintf(amp * sinf(2 * 3.14159265f * 300 * i / 48000.0f));
}

int main(void)
{
    int16_t f[N];

    // Quiet speech (RMS ~250) rises toward the target, capped at MIC_AGC_MAX_DB.
    mic_agc a = {0};
    for (int i = 0; i < 1000; i++) { // 20 s
        tone(f, 177); // RMS 125: wants +26 dB
        mic_agc_apply(&a, f, N, 1, 100);
    }
    assert(fabsf(a.db - MIC_AGC_MAX_DB) < 0.01f);
    assert(frame_rms(f) > 940 && frame_rms(f) < 1050); // 125 at +18 dB

    // The hiss in the pauses is not boosted with the voice: frames under the floor
    // (even with the VAD open) go back to unity within ~0.35 s, the settled boost stays.
    // A short gap between words (under the hold) keeps the boost: no breathing.
    for (int i = 0; i < MIC_AGC_HOLD; i++) {
        tone(f, 80 * 1.41421356f); // RMS 80, under a floor of 100
        mic_agc_apply(&a, f, N, 1, 100);
        assert(fabsf(a.cur - MIC_AGC_MAX_DB) < 0.01f);
    }
    // A longer pause releases 1 dB per frame to unity.
    for (int i = 0; i < 18; i++) {
        tone(f, 80 * 1.41421356f);
        mic_agc_apply(&a, f, N, 1, 100);
        assert(fabsf(a.cur - (MIC_AGC_MAX_DB - (i + 1))) < 0.01f);
    }
    tone(f, 80 * 1.41421356f); // the next pause frame goes out as captured
    mic_agc_apply(&a, f, N, 1, 100);
    assert(frame_rms(f) > 78 && frame_rms(f) < 82);
    assert(fabsf(a.db - MIC_AGC_MAX_DB) < 0.01f && fabsf(a.cur) < 0.01f);
    // Speech again: 9 dB, then the full boost on the next frame.
    tone(f, 177);
    mic_agc_apply(&a, f, N, 1, 100);
    assert(fabsf(a.cur - 9) < 0.01f);
    tone(f, 177);
    mic_agc_apply(&a, f, N, 1, 100);
    assert(fabsf(a.cur - MIC_AGC_MAX_DB) < 0.01f);
    // A loud frame the VAD calls silence is not boosted (once the hold ran out).
    mic_agc q = {0};
    q.db = MIC_AGC_MAX_DB;
    tone(f, 3000);
    mic_agc_apply(&q, f, N, 0, 100);
    assert(fabsf(frame_rms(f) - 3000 / 1.41421356f) < 25);

    // It rises slowly: after 1 s no more than 3 dB.
    mic_agc b = {0};
    for (int i = 0; i < 50; i++) {
        tone(f, 354);
        mic_agc_apply(&b, f, N, 1, 100);
    }
    assert(b.db > 2.9f && b.db < 3.1f);

    // Silence or noise (not speech) never raises it.
    mic_agc c = {0};
    for (int i = 0; i < 500; i++) {
        tone(f, 50);
        mic_agc_apply(&c, f, N, 0, 100);
    }
    assert(c.db == 0);

    // Noise that keeps the VAD open (an empty mic jack, RMS ~230) but sits under the
    // floor (3x a 95 threshold) is not turned up.
    mic_agc z = {0};
    for (int i = 0; i < 500; i++) {
        tone(f, 230 * 1.41421356f);
        mic_agc_apply(&z, f, N, 1, 3 * 94.6f);
    }
    assert(z.db == 0);

    // No step between frames: a gain change glides, so the first sample of the next
    // frame is close to where the previous one ended.
    mic_agc gl = {0};
    gl.db = gl.cur = 9; // hold 0: a pause, release starts
    gl.last = powf(10, 9 / 20.0f);
    for (int i = 0; i < N; i++)
        f[i] = 1000;
    mic_agc_apply(&gl, f, N, 0, 100);
    assert(abs(f[0] - (int)lrintf(1000 * powf(10, 9 / 20.0f))) <= 2);

    // Normal speech near the target stays put; loud speech comes down to it.
    mic_agc d = {0};
    for (int i = 0; i < 500; i++) {
        tone(f, 2500 * 1.41421356f);
        mic_agc_apply(&d, f, N, 1, 100);
    }
    assert(fabsf(d.db) < 0.1f);
    mic_agc e = {0};
    for (int i = 0; i < 500; i++) {
        tone(f, 7000 * 1.41421356f);
        mic_agc_apply(&e, f, N, 1, 100);
    }
    assert(e.db == 0); // never turns a loud mic down

    // A shout after the gain went up is not clipped: the peak guard holds it under -1 dBFS.
    tone(f, 20000);
    const float applied = mic_agc_apply(&a, f, N, 1, 100); // a voiced shout at +18 dB
    int peak = 0;
    for (int i = 0; i < N; i++)
        peak = abs(f[i]) > peak ? abs(f[i]) : peak;
    assert(peak <= (int)MIC_AGC_PEAK + 1 && applied < a.db);

    printf("PASS: mic AGC rise/cap, hiss not boosted, slow rise, silence holds, never cuts, glide, peak guard\n");
    return 0;
}
