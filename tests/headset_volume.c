// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/headset_volume.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void levels(void)
{
    static int16_t pcm[65536], original[65536];
    for (int i = 0; i < 65536; i++)
        original[i] = (int16_t)(i - 32768);
    memcpy(pcm, original, sizeof pcm);
    headset_volume v = {0};
    headset_volume_apply(&v, pcm, 32768, 2, 10);
    assert(headset_volume_gain(10) == 1 && memcmp(pcm, original, sizeof pcm) == 0);
    v = (headset_volume){0};
    headset_volume_apply(&v, pcm, 32768, 2, 0);
    for (int i = 0; i < 65536; i++) assert(pcm[i] == 0);
    int16_t tone[] = {30000, -30000};
    v = (headset_volume){0};
    headset_volume_apply(&v, tone, 1, 2, 5);
    assert(fabs(20 * log10(headset_volume_gain(5)) + 20) < 0.01);
    assert(fabs(20 * log10(tone[0] / 30000.0) + 20) < 0.01);
    assert(tone[1] == -tone[0]);
    assert(headset_volume_gain(-1) == 0 && headset_volume_gain(11) == 1);

    // Every int16 value at every step must retain sign and never grow or wrap.
    for (int step = 0; step <= 10; step++) {
        v = (headset_volume){0};
        memcpy(pcm, original, sizeof pcm);
        headset_volume_apply(&v, pcm, 32768, 2, step);
        for (int i = 0; i < 65536; i++)
            assert(original[i] < 0 ? pcm[i] >= original[i] && pcm[i] <= 0
                                   : pcm[i] <= original[i] && pcm[i] >= 0);
    }
}

static void ramps(void)
{
    enum { FRAMES = 97 };
    int16_t pcm[FRAMES * 2];
    // All transitions, including mute, with opposite full-scale channel values.
    for (int from = 0; from <= 10; from++)
        for (int to = 0; to <= 10; to++) {
            const float old = headset_volume_gain(from), target = headset_volume_gain(to);
            headset_volume v = {old, 1};
            for (int i = 0; i < FRAMES; i++) {
                pcm[2*i] = INT16_MAX;
                pcm[2*i+1] = INT16_MIN;
            }
            headset_volume_apply(&v, pcm, FRAMES, 2, to);
            int last_left = (int16_t)(INT16_MAX * old), last_right = (int16_t)(INT16_MIN * old);
            for (int i = 0; i < FRAMES; i++) {
                float gain = headset_volume_frame(old, target, (size_t)i, FRAMES);
                assert(gain >= fminf(old, target) && gain <= fmaxf(old, target));
                assert(pcm[2*i] == (int16_t)(INT16_MAX * gain));
                assert(pcm[2*i+1] == (int16_t)(INT16_MIN * gain));
                assert(to >= from ? pcm[2*i] >= last_left && pcm[2*i+1] <= last_right
                                  : pcm[2*i] <= last_left && pcm[2*i+1] >= last_right);
                last_left = pcm[2*i]; last_right = pcm[2*i+1];
            }
            assert(v.gain == target);
            assert(pcm[2*(FRAMES-1)] == (int16_t)(INT16_MAX * target));
            assert(pcm[2*(FRAMES-1)+1] == (int16_t)(INT16_MIN * target));
            int16_t one[] = {INT16_MIN, INT16_MAX};
            headset_volume_apply(&v, one, 1, 2, from);
            assert(one[0] == (int16_t)(INT16_MIN * old) && one[1] == (int16_t)(INT16_MAX * old));
        }
}

static void float_sink(void)
{
    float pcm[] = {0.12345678f, -0.9876543f, 1, -1};
    float original[4];
    memcpy(original, pcm, sizeof pcm);
    headset_volume v = {0};
    headset_volume_apply_float(&v, pcm, 2, 2, 10);
    assert(memcmp(pcm, original, sizeof pcm) == 0);
    headset_volume_apply_float(&v, pcm, 2, 2, 0);
    assert(pcm[0] == original[0] * 0.5f && pcm[1] == original[1] * 0.5f);
    assert(pcm[2] == 0 && pcm[3] == 0 && v.gain == 0);
    headset_volume_apply_float(&v, pcm, 0, 2, 10);
    assert(v.gain == 0); // Empty blocks do not consume a ramp.
    memcpy(pcm, original, sizeof pcm);
    headset_volume_apply_float(&v, pcm, 2, 2, 0);
    for (int i = 0; i < 4; i++) assert(pcm[i] == 0);
}

int main(void)
{
    levels();
    ramps();
    float_sink();
    puts("headset volume: unity, mute, dB mapping, ramps and int16 bounds passed");
    return 0;
}
