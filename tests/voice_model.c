// SPDX-License-Identifier: AGPL-3.0-or-later
// By hand, needs AVX2 and the model files: voice-model-test DIR speech.raw [out.raw]
// (30 s, 48 kHz mono s16), at the pace of a call.
#include "../src/voice_model.h"
#include "../src/app_path.h"
#include <assert.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>
enum { F = 960, N = 600, M = 1500, PAUSE = 150 };
static int models = VOICE_MODEL_NOISE, LAG;
static const char *dir;
const char *app_file(const char *name) { static _Thread_local char p[300]; snprintf(p, sizeof p, "%s/%s", dir, strrchr(name, '/') + 1); return p; }
static atomic_int refusals;
static int now_at, pause_at = -1000, pauses_seen; // by the log: also a pause that follows a failed return
void log_printf(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); if (strstr(f, "%u of %u frames late") && strstr(f, "UTC")) pause_at = now_at, pauses_seen++; refusals += !!strstr(f, "cannot open"); }
// voice_model.c is built with these in place of the models' own steps (see the Makefile).
#undef nn8_step
static atomic_uint slow_us; // extra time per frame
static atomic_int bad;      // the numbers go wrong
int nn8_open(const char *, const char *);
void nn8_reset(void);
int nn8_step(const int16_t *, int16_t *);
int test_nn8_step(const int16_t *a, int16_t *b)
{
    static int half;
    const int ok = nn8_step(a, b) && !bad;
    if ((half ^= 1) == 0 && slow_us) usleep(slow_us);
    return ok;
}
static int64_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
#ifdef STEP
#elif defined(__SANITIZE_THREAD__)
#define STEP 40
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define STEP 40 // the thread checker makes the network too slow for the pace of a call
#endif
#endif
#ifndef STEP
#define STEP 20
#endif
static int64_t next;
static void pace(void) { next += STEP; const int64_t w = next - ms(); if (w > 0) usleep((unsigned)w * 1000); }
static const char *working(void) { return voice_model_state(models); }
static void ready(void) { for (int i = 0; i < 200 && !voice_model_update(models, -1); i++) usleep(20000); assert(voice_model_update(models, -1)); }

// Files that are not the right ones, and no memory: the microphone stays as it is. Each in its own process.
static void refused(void)
{
    char where[] = "/tmp/dcord-model-XXXXXX", p[400], q[400];
    assert(mkdtemp(where));
    static const char *const names[] = {"weights.d8.bin", "init.d8.bin"};
    for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) {
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        snprintf(q, sizeof q, "%s/%s", where, names[i]);
        FILE *a = fopen(p, "rb"), *b = fopen(q, "wb");
        assert(a && b);
        for (int c, at = 0; (c = fgetc(a)) != EOF; at++) fputc(at == 300000 ? c ^ 1 : c, b); // one bit
        fclose(a), fclose(b);
    }
    for (int how = 0; how < 3; how++) { // damaged, not there, no memory
        const pid_t child = fork();
        if (!child) {
            if (how < 2) dir = how ? "/nowhere" : where;
#ifdef NO_LIMITS // the checkers need all the memory there is
            else _exit(0);
#else
            else {
                long pages = 0;
                FILE *f = fopen("/proc/self/statm", "r");
                if (!f || fscanf(f, "%ld", &pages) != 1) _exit(2);
                const struct rlimit most = {(rlim_t)pages * 4096 + (6 << 20), RLIM_INFINITY}; // room for the threads only
                if (setrlimit(RLIMIT_AS, &most)) _exit(3);
            }
#endif
            for (int i = 0; i < 100; i++, usleep(20000))
                if (voice_model_update(2, -1) || *voice_model_state(2)) _exit(1);
            const int once = refusals;
            for (int i = 0; i < 2; i++, usleep(500000)) voice_model_update(i ? 2 : 0, -1); // the next call tries again
            _exit(once == 1 && refusals == 2 ? 0 : 4);
        }
        int status = 1;
        assert(child > 0 && waitpid(child, &status, 0) == child);
        printf("refused %d: %d\n", how, status);
        assert(!status);
    }
    for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) snprintf(q, sizeof q, "%s/%s", where, names[i]), assert(!unlink(q));
    assert(!rmdir(where));
}

int main(int argc, char **argv)
{
    assert(argc >= 3);
    dir = argv[1];
    assert(!voice_model_update(0, -1));
    refused();
    LAG = 2400;
    static int16_t in[M * F], want[N * F], f[F];
    FILE *a = fopen(argv[2], "rb");
    assert(a && fread(in, sizeof *in, M * F, a) == M * F);
    // the reference: the network without the thread, before the thread opens it
    char w[300], s[300];
    snprintf(w, sizeof w, "%s", app_file("x/weights.d8.bin"));
    snprintf(s, sizeof s, "%s", app_file("x/init.d8.bin"));
    assert(nn8_open(w, s));
    _mm_setcsr(_mm_getcsr() | 0x8040);
    nn8_reset();
    memcpy(want, in, sizeof want);
    for (int i = 0; i < N; i++)
        for (int j = 0; j < F; j += F / 2) memcpy(f, want + i * F + j, F), nn8_step(f, want + i * F + j);
    // A number that is none is seen, not only silence.
    {
        char poisoned[] = "/tmp/dcord-start-XXXXXX";
        const int fd = mkstemp(poisoned);
        static float start[360912 / 4];
        FILE *g = fopen(s, "rb");
        assert(fd >= 0 && g && fread(start, 1, sizeof start, g) == sizeof start && !fclose(g));
        for (int i = 0; i < 360912 / 4; i++) start[i] = NAN; // a single one can be lost on the way, which does no harm
        assert(write(fd, start, sizeof start) == (ssize_t)sizeof start && !close(fd) && nn8_open(w, poisoned) && !unlink(poisoned));
        nn8_reset();
        int ok = 1;
        for (int i = 0; i < 4; i++) ok &= nn8_step(in, f);
        assert(!ok);
    }
    double top = -1e30; int lag = 0; // how far the network is behind
    for (int d = 0; d < 7200; d += 24) { double c = 0; for (int i = 7200; i < N * F; i += 3) c += (double)want[i] * in[i - d]; if (c > top) top = c, lag = d; }
    printf("network behind by %d samples\n", lag);
    assert(abs(lag - LAG) <= 40);
    ready();
    voice_model_reset();
    next = ms();
    int same2 = 0;
    for (int i = 0; i < N; i++) {
        pace();
        memcpy(f, in + i * F, sizeof f);
        const int64_t t = ms();
        // now and then two frames come at once, after a tick with none
        if (i % 7 == 3) next += STEP;
        if (i % 7 == 4) next -= STEP;
        voice_model_frame(f);
        assert(ms() - t < 15); // never waits
        if (i < 2) { for (int j = 0; j < F; j++) assert(!f[j]); continue; }
        same2 += !memcmp(f, want + (i - 2) * F, sizeof f);
    }
    printf("%d of %d frames cleaned in time\n", same2, N - 2);
    assert(same2 >= N - 2 - 200); // each late frame costs BACK more; the checkers slow the network

    voice_model_reset(); // nothing older comes out
    for (int i = 0; i < 2; i++) { memcpy(f, in + 100 * F, sizeof f); voice_model_frame(f); for (int j = 0; j < F; j++) assert(!f[j]); pace(); }

    // Falls behind: one hiccup at 2 s, too slow from 6 s until it pauses, then well again. The paused sound is the captured one, 90 ms old.
    voice_model_update(0, -1);
    ready();
    FILE *o = argc > 3 ? fopen(argv[3], "wb") : NULL;
    next = ms();
    int paused = 0, back = 0, prev = 0;
    for (int i = 0; i < M; i++) {
        now_at = i;
        if (i > pause_at + PAUSE - 10) pace(); else next = ms(); // no work in a pause: no need to wait
        slow_us = i == 100 ? 120000 : i >= 300 && !paused ? (STEP + 25) * 1000 : 0;
        memcpy(f, in + i * F, sizeof f);
        voice_model_frame(f);
        if (o) fwrite(f, sizeof f, 1, o);
        int inside = 200; // no click where two frames meet: no larger step than the sound itself has nearby
        for (int j = 1; j < F; j++) { const int d = abs(f[j] - f[j - 1]); if (d > inside) inside = d; }
        if (i > 10 && abs(f[0] - prev) > 2 * inside) printf("step %d at frame %d, inside %d\n", abs(f[0] - prev), i, inside), assert(0);
        prev = f[F - 1];
        const int off = !strcmp(working(), "paused");
        if (off && !paused) printf("paused at %.2f s\n", i * .02), paused = i;
        if (paused && !back && off && i > paused + 5)
            for (int j = 0; j < F; j++) assert(f[j] == in[(i - 2) * F + j - LAG]);
        if (paused && !back && !off) printf("back at %.2f s\n", i * .02), back = i;
    }
    // Busy for 10 s, like the start of a large game: several pauses, but one change to the captured sound and one back.
    voice_model_update(0, -1);
    ready();
    pause_at = -1000;
    pauses_seen = 0;
    next = ms();
    int changes = 0, was_raw = 0;
    for (int i = 0; i < M; i++) {
        now_at = i;
        if (i > pause_at + PAUSE - 10) pace(); else next = ms();
        slow_us = i >= 300 && i < 800 ? (STEP + 25) * 1000 : 0;
        memcpy(f, in + i * F, sizeof f);
        voice_model_frame(f);
        if (o) fwrite(f, sizeof f, 1, o);
        if (i < 290 || i > 1200) continue; // the sample has sound there, so captured and cleaned differ
        int raw = 1;
        for (int j = 0; j < F; j++) raw &= f[j] == in[(i - 2) * F + j - LAG];
        if (i >= 330 && i < 800) assert(raw);
        if (i >= 900) assert(!raw);
        changes += raw != was_raw;
        was_raw = raw;
    }
    printf("10 s busy: %d pauses, %d changes\n", pauses_seen, changes);
    assert(pauses_seen >= 2 && pauses_seen <= 4 && changes == 2 && !strcmp(working(), "on"));
    if (o) fclose(o);
    // Mute and unmute during a pause and during the return: silence first, and the state does not stay on "paused".
    slow_us = (STEP + 25) * 1000;
    pause_at = -1000;
    int cuts = 0;
    for (int i = 0; i < 700 || strcmp(working(), "on"); i++) {
        assert(i < 800);
        now_at = i;
        if (i > pause_at + PAUSE - 10) pace(); else next = ms();
        if (pause_at >= 0) slow_us = 0;
        const int cut = pause_at >= 0 && (i == pause_at + 100 || i == pause_at + PAUSE + 7);
        if (cut) { cuts++; assert(!strcmp(working(), "paused")); voice_model_reset(); }
        memcpy(f, in + i * F, sizeof f);
        voice_model_frame(f);
        if (cut) for (int j = 0; j < F; j++) assert(!f[j]);
    }
    assert(cuts == 2);
    assert(paused > 300 && paused < 360 && back >= paused + PAUSE && back < paused + PAUSE + 40);

    // Too slow for good: gives up after ten pauses, the sound goes on with the same delay; a new switch-on is a new chance.
    voice_model_update(0, -1); // no pauses from before
    ready();
    pause_at = -1000;
    pauses_seen = 0;
    slow_us = (STEP + 25) * 1000;
    next = ms();
    int i = 0;
    for (; i < 6000 && strcmp(working(), "off"); i++) {
        now_at = i;
        if (i > pause_at + PAUSE - 10) pace(); else next = ms();
        memcpy(f, in + i % M * F, sizeof f);
        voice_model_frame(f);
    }
    printf("gave up after %.0f s\n", i * .02);
    assert(pauses_seen == 10 && i > 1500 && i < 2500);
    assert((voice_model_update(models, -1) == models));
    for (int n = 0; n < 20; n++, i++) {
        memcpy(f, in + i % M * F, sizeof f);
        voice_model_frame(f);
        if (n > 4 && i % M > 4) for (int j = 0; j < F; j++) assert(f[j] == in[(i % M - 2) * F + j - LAG]);
    }
    slow_us = 0;
    assert(!voice_model_update(0, -1) && (voice_model_update(models, -1) == models) && !*working());
    // Numbers that are none: the captured sound of the same age at once, without a click, and no way back in this call.
    prev = 0;
    next = ms();
    for (i = 0; i < 400; i++) {
        pace();
        bad = i >= 200;
        memcpy(f, in + i * F, sizeof f);
        voice_model_frame(f);
        int inside = 200;
        for (int j = 1; j < F; j++) { const int d = abs(f[j] - f[j - 1]); if (d > inside) inside = d; }
        assert(i < 10 || abs(f[0] - prev) <= 2 * inside);
        prev = f[F - 1];
        if (i >= 210) for (int j = 0; j < F; j++) assert(f[j] == in[(i - 2) * F + j - LAG]);
        if (i == 199 || i >= 210) assert(!strcmp(working(), i < 200 ? "on" : "off"));
    }
    bad = 0;
    assert(!voice_model_update(0, -1));
    ready(); // the next call
    assert(!*working()); // nothing cleaned has gone out yet
    usleep(300000); // the thread finishes what it has
    puts("voice model: ok");
    return 0;
}
