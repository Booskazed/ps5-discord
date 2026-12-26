// SPDX-License-Identifier: Apache-2.0
// The echo model for a call: 48 kHz, 960 samples in and out, the answer is ECHO48_LATE samples late.
// Down to 16 kHz, blocks of 256 through the model, back up. Above 7.4 kHz the model hears nothing: there the captured
// sound stays, lowered as much as the model lowers 3.5 to 7.4 kHz.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
struct aec;
extern "C" { aec *aec_open(const char *); void aec_reset(aec *); int aec_step(aec *, const float *, const float *, float *); void aec_close(aec *); }
// 320 samples come per frame and the model takes 256: 192 more must wait so that 320 can always go out.
enum { F = 960, B = 256, HALF = 72, TAPS = 2 * HALF + 1, HIGH = 2 * TAPS - 1, WAIT = 192, LATE = 2 * HALF + 3 * (WAIT + B), BAND = 33 };
struct echo48 {
    aec *a;
    float low[TAPS], up[TAPS], high[HIGH], band[BAND];
    float mic[LATE + HIGH + F], ref[TAPS + F];            // 48 kHz, newest last
    float m16[B + 320], r16[B + 320]; int have;           // waiting for a block
    float was[B + BAND], now[BAND + B];                   // the band's inputs: captured one block ago, the model's answer
    float before[B];                                      // captured block that belongs to the next answer
    float o16[HALF + WAIT + 2 * B + 320], g16[WAIT + 2 * B + 320]; int out; // 16 kHz answers and the gain for the top, waiting to go out
    float g;
};
static float dot(const float *a, const float *b, int n) { float s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i]; return s; }
static void sinc(float *h, int n, float cut) // low pass, cut as part of the sample rate, sum 1
{
    float sum = 0;
    for (int i = 0; i < n; i++) { const float x = i - (n - 1) / 2.f, w = .54f - .46f * cosf(2 * (float)M_PI * i / (n - 1)); h[i] = w * (x ? sinf(2 * (float)M_PI * cut * x) / ((float)M_PI * x) : 2 * cut); sum += h[i]; }
    for (int i = 0; i < n; i++) h[i] /= sum;
}
extern "C" int echo48_late(void) { return LATE; }
extern "C" void echo48_reset(echo48 *e)
{
    aec_reset(e->a);
    memset(e->mic, 0, sizeof *e - offsetof(echo48, mic));
    e->out = WAIT; e->g = 1;
}
extern "C" echo48 *echo48_open(const char *path)
{
    echo48 *e = new (std::nothrow) echo48;
    if (!e || !(e->a = aec_open(path))) { delete e; return nullptr; }
    sinc(e->low, TAPS, 7400.f / 48000);
    for (int i = 0; i < TAPS; i++) e->up[i] = 3 * e->low[i];
    for (int i = 0; i < HIGH; i++) { e->high[i] = i == HIGH / 2; for (int k = 0; k < TAPS; k++) if (i - k >= 0 && i - k < TAPS) e->high[i] -= e->low[k] * e->low[i - k]; }
    float t[BAND]; sinc(t, BAND, 3500.f / 16000); // high pass; the low pass at 7.4 kHz has been there already
    for (int i = 0; i < BAND; i++) e->band[i] = (i == BAND / 2) - t[i];
    echo48_reset(e); return e;
}
extern "C" void echo48_close(echo48 *e) { if (e) aec_close(e->a); delete e; }
extern "C" int echo48_step(echo48 *e, const int16_t *mic, const int16_t *ref, int16_t *out)
{
    memmove(e->mic, e->mic + F, sizeof e->mic - F * 4); memmove(e->ref, e->ref + F, sizeof e->ref - F * 4);
    float *m = e->mic + LATE + HIGH, *r = e->ref + TAPS;
    for (int i = 0; i < F; i++) m[i] = mic[i] / 32768.f, r[i] = ref[i] / 32768.f;
    for (int i = 0; i < F; i += 3, e->have++) e->m16[e->have] = dot(e->low, m + i - TAPS + 1, TAPS), e->r16[e->have] = dot(e->low, r + i - TAPS + 1, TAPS);
    float *o = e->o16 + HALF; int ok = 1;
    while (e->have >= B) {
        ok &= aec_step(e->a, e->m16, e->r16, o + e->out);
        memmove(e->was, e->was + B, BAND * 4); memcpy(e->was + BAND, e->before, B * 4);
        memmove(e->now, e->now + B, BAND * 4); memcpy(e->now + BAND, o + e->out, B * 4);
        float p = 1e-9f, q = 0;
        for (int i = 1; i <= B; i++) { const float x = dot(e->band, e->was + i, BAND), y = dot(e->band, e->now + i, BAND); p += x * x; q += y * y; }
        const float g = sqrtf(fminf(1, q / p));
        for (int i = 0; i < B; i++) e->g16[e->out + i] = i < 64 ? e->g + (g - e->g) * (i + 1) / 64 : g;
        e->g = g; e->out += B;
        memcpy(e->before, e->m16, B * 4);
        e->have -= B; memmove(e->m16, e->m16 + B, e->have * 4); memmove(e->r16, e->r16 + B, e->have * 4);
    }
    for (int i = 0; i < F; i++) {
        float y = 0; // up: only every third sample is there
        for (int k = i % 3, at = i / 3; k < TAPS; k += 3, at--) y += e->up[k] * o[at];
        y += e->g16[i / 3] * dot(e->high, m + i - LATE + HALF * 2 - HIGH + 1, HIGH);
        y *= 32768; out[i] = (int16_t)lrintf(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
    e->out -= 320; memmove(e->o16, e->o16 + 320, (HALF + e->out) * 4); memmove(e->g16, e->g16 + 320, e->out * 4);
    return ok;
}
