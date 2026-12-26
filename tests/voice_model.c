// SPDX-License-Identifier: AGPL-3.0-or-later
// By hand, needs AVX2 and the model files: voice-model-test DIR speech.raw [out.raw [MODELS]]
// (30 s, 48 kHz mono s16; MODELS 1 echo, 2 noise, 3 both, else 2), at the pace of a call.
// The recording: one person who talks nearly all the time, surely from 18 s to 24 s, with a pause for breath
// (0.2 s, RMS below 150) at least every three seconds. One failure on a busy PC proves nothing: run it again.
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
enum { F = 960, N = 600, M = 1500, PAUSE = 150, DELAY = 3 }; // the last two as in voice_model.c
static int models = VOICE_MODEL_NOISE, LAG;
static const char *dir;
const char *app_file(const char *name) { static _Thread_local char p[300]; snprintf(p, sizeof p, "%s/%s", dir, strrchr(name, '/') + 1); return p; }
static atomic_int refusals;
static int now_at, pause_at = -1000, pauses_seen; // by the log: also a pause that follows a failed return
void log_printf(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); if (strstr(f, "%u of %u frames late") && strstr(f, "UTC")) pause_at = now_at, pauses_seen++; refusals += !!strstr(f, "cannot open"); }
// voice_model.c is built with these in place of the models' own steps (see the Makefile).
#undef nn8_step
#undef echo48_step
static atomic_uint slow_us; // extra time per frame
static atomic_uint least_us; // every third frame takes the network that long
static atomic_int bad;      // the numbers go wrong
typedef struct echo48 echo48;
echo48 *echo48_open(const char *);
void echo48_close(echo48 *);
int echo48_step(echo48 *, const int16_t *, const int16_t *, int16_t *);
int aec_strays(void); // memory taken outside the echo model's own block
int nn8_open(const char *, const char *);
void nn8_reset(void);
int nn8_step(const int16_t *, int16_t *);
static int64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
int test_nn8_step(const int16_t *a, int16_t *b)
{
    static int half;
    static unsigned frame;
    static int64_t began;
    if (!half) began = us(), frame++;
    const int ok = nn8_step(a, b) && !bad;
    if ((half ^= 1) == 0 && slow_us) usleep(slow_us);
    const int64_t left = half || frame % 3 ? 0 : began + (int64_t)least_us - us();
    if (left > 0) usleep((unsigned)left);
    return ok;
}
int test_echo48_step(echo48 *e, const int16_t *a, const int16_t *call, int16_t *b)
{
    const int ok = echo48_step(e, a, call, b) && !(bad && models == VOICE_MODEL_ECHO);
    if (models == VOICE_MODEL_ECHO && slow_us) usleep(slow_us); // the last one only
    return ok;
}
static int64_t ms(void) { return us() / 1000; }
#ifdef STEP // both models under the address checker need -DSTEP=60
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
static const char *working(void) { return voice_model_state(models & VOICE_MODEL_NOISE ? VOICE_MODEL_NOISE : models); }
static void ready(void) { for (int i = 0; i < 200 && !(voice_model_update(models, -1) == models); i++) usleep(20000); assert((voice_model_update(models, -1) == models)); }

#ifndef NO_LIMITS
static void only(unsigned mb) // more memory for this process
{
    long pages = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f || fscanf(f, "%ld", &pages) != 1) _exit(2);
    fclose(f);
    const struct rlimit most = {(rlim_t)pages * 4096 + ((rlim_t)mb << 20), RLIM_INFINITY};
    if (setrlimit(RLIMIT_AS, &most)) _exit(3);
}
#endif
// Files that are not the right ones, and no memory: the microphone stays as it is. Each in its own process.
static void refused(void)
{
    char where[] = "/tmp/dcord-model-XXXXXX", p[400], q[400];
    assert(mkdtemp(where));
    static const char *const names[] = {"weights.d8.bin", "init.d8.bin", "echo.bin"};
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
            else only(6); // room for the threads only
#endif
            for (int i = 0; i < 100; i++, usleep(20000))
                if (voice_model_update(3, -1) || *voice_model_state(1) || *voice_model_state(2)) _exit(1);
            const int once = refusals;
            for (int i = 0; i < 2; i++, usleep(500000)) voice_model_update(i ? 3 : 0, -1); // the next call tries again
            _exit(once == 2 && refusals == 4 ? 0 : 4);
        }
        int status = 1;
        assert(child > 0 && waitpid(child, &status, 0) == child);
        printf("refused %d: %d\n", how, status);
        assert(!status);
    }
#ifndef NO_LIMITS
    // However much there is, the echo model opens or it does not; it never ends the program.
    int opened = 0;
    for (unsigned mb = 1; mb <= 24; mb++) {
        const pid_t child = fork();
        if (!child) {
            only(mb);
            snprintf(p, sizeof p, "%s/echo.bin", dir);
            _exit(echo48_open(p) ? 10 : 11);
        }
        int status = 1;
        assert(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && (WEXITSTATUS(status) == 10 || WEXITSTATUS(status) == 11));
        opened += WEXITSTATUS(status) == 10;
    }
    // No memory for the echo model alone: the call goes on with the noise model.
    const pid_t child = fork();
    if (!child) {
        for (int i = 0; i < 200 && voice_model_update(VOICE_MODEL_NOISE, -1) != VOICE_MODEL_NOISE; i++) usleep(20000);
        only(4);
        for (int i = 0; i < 100 && !refusals; i++) voice_model_update(3, -1), usleep(20000);
        for (int i = 0; i < 100; i++) {
            int16_t sound[F] = {0};
            voice_model_frame(sound);
            usleep(20000);
        }
        _exit(refusals == 1 && voice_model_update(3, -1) == VOICE_MODEL_NOISE && !strcmp(voice_model_state(VOICE_MODEL_NOISE), "on")
              && !*voice_model_state(VOICE_MODEL_ECHO) ? 0 : 1);
    }
    int alone = 1;
    assert(child > 0 && waitpid(child, &alone, 0) == child && !alone);
    printf("little memory: the echo model opened %d of 24 times\n", opened);
    assert(opened >= 8 && opened < 20);
#endif
    for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) snprintf(q, sizeof q, "%s/%s", where, names[i]), assert(!unlink(q));
    assert(!rmdir(where));
}

int main(int argc, char **argv)
{
    assert(argc >= 3);
    dir = argv[1];
    assert(!voice_model_update(0, -1));
    refused();
    if (argc > 4 && (models = atoi(argv[4])) != VOICE_MODEL_ECHO && models != (VOICE_MODEL_ECHO | VOICE_MODEL_NOISE)) models = VOICE_MODEL_NOISE;
    LAG = (models & VOICE_MODEL_ECHO ? 1488 : 0) + (models & VOICE_MODEL_NOISE ? 2400 : 0);
    static int16_t in[M * F], want[N * F], f[F], call[F], stereo[2 * F];
    FILE *a = fopen(argv[2], "rb");
    assert(a && fread(in, sizeof *in, M * F, a) == M * F);
    // the reference: the network without the thread, before the thread opens it
    char w[300], s[300];
    snprintf(w, sizeof w, "%s", app_file("x/weights.d8.bin"));
    snprintf(s, sizeof s, "%s", app_file("x/init.d8.bin"));
    assert(nn8_open(w, s));
    _mm_setcsr(_mm_getcsr() | 0x8040);
    nn8_reset();
    echo48 *e = echo48_open(app_file("x/echo.bin"));
    assert(e);
    memcpy(want, in, sizeof want);
    for (int i = 0; i < N; i++) { // the call plays the same speech backwards; it reaches the model two frames late
        for (int j = 0; j < F; j++) call[j] = i < 2 ? 0 : in[M * F - 1 - ((i - 2) * F + j)];
        if (models & VOICE_MODEL_ECHO) memcpy(f, want + i * F, sizeof f), echo48_step(e, f, call, want + i * F);
        if (models & VOICE_MODEL_NOISE) for (int j = 0; j < F; j += F / 2) memcpy(f, want + i * F + j, F), nn8_step(f, want + i * F + j);
    }
    // A number that is none is seen, not only silence: in the sound for the one, in what is kept for the other.
    ((float *)((char *)e + sizeof(void *)))[0] = NAN;
    assert(!echo48_step(e, in, in, f));
    echo48_close(e);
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
    { // a short or damaged file does not open
        char damaged[] = "/tmp/dcord-echo-XXXXXX";
        const int fd = mkstemp(damaged);
        assert(fd >= 0);
        FILE *g = fopen(app_file("x/echo.bin"), "rb"), *d = fdopen(fd, "wb");
        assert(g && d);
        for (int c, at = 0; (c = fgetc(g)) != EOF; at++) fputc(at == 4 ? c ^ 1 : c, d); // one bit of the first size
        fclose(g), fclose(d);
        assert(!echo48_open(damaged));
        assert(!truncate(damaged, 1000) && !echo48_open(damaged) && !unlink(damaged));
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
        for (int j = 0; j < F; j++) stereo[2 * j] = stereo[2 * j + 1] = in[M * F - 1 - (i * F + j)];
        voice_model_call(stereo);
        voice_model_frame(f);
        assert(ms() - t < 15); // never waits
        if (i < DELAY) { for (int j = 0; j < F; j++) assert(!f[j]); continue; }
        same2 += !memcmp(f, want + (i - DELAY) * F, sizeof f);
    }
    printf("%d of %d frames cleaned in time\n", same2, N - DELAY);
    assert(same2 >= N - DELAY - 200); // each late frame costs BACK more; the checkers slow the network

    voice_model_reset(); // nothing older comes out
    for (int i = 0; i < DELAY; i++) { memcpy(f, in + 100 * F, sizeof f); voice_model_frame(f); for (int j = 0; j < F; j++) assert(!f[j]); pace(); }

#ifndef NO_LIMITS // the checkers are slower than a PS5
    // As a PS5 brings them: frames a tick from a call, the call's sound once a tick, and some frames take the network longer.
    voice_model_update(0, -1);
    ready();
    voice_model_reset();
    least_us = 22000;
    next = ms();
    int same = 0;
    for (int i = 0, tick = 0; i < N; tick++) {
        pace();
        for (int j = 0; j < F; j++) stereo[2 * j] = stereo[2 * j + 1] = in[M * F - 1 - (tick * F + j)];
        voice_model_call(stereo);
        for (int n = "11210121012011210120"[tick % 20] - '0'; n && i < N; n--, i++) {
            memcpy(f, in + i * F, sizeof f);
            voice_model_frame(f);
            same += i >= DELAY && !memcmp(f, want + (i - DELAY) * F, sizeof f);
        }
    }
    least_us = 0;
    printf("two at a time: %d of %d frames cleaned in time\n", same, N - DELAY);
    assert(same >= N - DELAY - 200); // some are late by the computer's own doing; with two frames of delay nearly all were
#endif

    // Falls behind: one hiccup at 2 s, too slow from 6 s until it pauses, then well again. The paused sound is the captured one, just as old.
    voice_model_update(0, -1);
    ready();
    FILE *o = argc > 3 ? fopen(argv[3], "wb") : NULL;
    next = ms();
    pause_at = -1000;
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
            for (int j = 0; j < F; j++) assert(f[j] == in[(i - DELAY) * F + j - LAG]);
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
        for (int j = 0; j < F; j++) raw &= f[j] == in[(i - DELAY) * F + j - LAG];
        if (i >= 330 && i < 800) assert(raw);
        if (i >= 900 && models & VOICE_MODEL_NOISE) assert(!raw); // without a call the echo model changes nothing
        changes += raw != was_raw;
        was_raw = raw;
    }
    printf("10 s busy: %d pauses, %d changes\n", pauses_seen, changes);
    assert(pauses_seen >= 2 && pauses_seen <= 4 && (changes == 2 || !(models & VOICE_MODEL_NOISE)) && !strcmp(working(), "on"));
    if (o) fclose(o);
    voice_model_reset(); // a hole in the microphone's sound: nothing is cleaned until the next good frames
    assert(!*working());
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
        if (n > 4 && i % M > 7) for (int j = 0; j < F; j++) assert(f[j] == in[(i % M - DELAY) * F + j - LAG]);
    }
    slow_us = 0;
    // Off and on while speaking: the first waits, so nothing changes, and still it is a new try.
    assert((voice_model_update(0, 1) == models) && !strcmp(working(), "off"));
    assert((voice_model_update(models, 1) == models) && !*working());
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
        if (i >= 210) for (int j = 0; j < F; j++) assert(f[j] == in[(i - DELAY) * F + j - LAG]);
        if (i == 199 || i >= 210) assert(!strcmp(working(), i < 200 ? "on" : "off"));
    }
    bad = 0;
    assert(!voice_model_update(0, -1));
    ready(); // the next call
    assert(!*working()); // nothing cleaned has gone out yet
    // Another output in the middle of the call: with and without the echo model, on without a hole or a click.
    if (models == (VOICE_MODEL_ECHO | VOICE_MODEL_NOISE)) {
        prev = 0;
        next = ms();
        int age = LAG, now = models, changed = 0, changes_seen = 0, cleaned_again = 0, heard_clean = 0;
        for (i = 0; i < 1450; i++) {
            pace();
            if (i && i % 200 == 0) now ^= VOICE_MODEL_ECHO; // every four seconds, in the middle of the speech
            const int was = age, works = voice_model_update(now, 0);
            age = works == models ? LAG : 2400;
            if (age != was) { // at once in a pause, otherwise after five seconds; what is cut out or doubled is quiet
                double e = 0;
                for (int j = 0; j < LAG; j++) e += (double)in[i * F - 1 - j] * in[i * F - 1 - j];
                printf("changed at %.2f s, waited %d, level %.0f\n", i * .02, i % 200, sqrt(e / LAG));
                assert(sqrt(e / LAG) < 150);
                changed = i;
                changes_seen++;
                assert(!*voice_model_state(VOICE_MODEL_ECHO) && !strcmp(voice_model_state(VOICE_MODEL_NOISE), "on"));
            }
            for (int j = 0; j < F; j++) stereo[2 * j] = stereo[2 * j + 1] = in[M * F - 1 - (i * F + j)];
            voice_model_call(stereo);
            memcpy(f, in + i * F, sizeof f);
            voice_model_frame(f);
            int inside = 200, raw = 1;
            for (int j = 1; j < F; j++) { const int d = abs(f[j] - f[j - 1]); if (d > inside) inside = d; }
            assert(i < 10 || abs(f[0] - prev) <= 2 * inside);
            prev = f[F - 1];
            for (int j = 0; j < F && i > 7; j++) raw &= f[j] == in[(i - DELAY) * F + j - age];
            if (changed && i - changed >= 5 && i - changed < 11) assert(raw); // what was said goes on, as captured
            cleaned_again += changed && i - changed == 60;
            if (changed && i - changed >= 40 && i - changed < 60) heard_clean |= !raw;
            if (changed && i - changed == 60) assert(!strcmp(voice_model_state(VOICE_MODEL_ECHO), works == models ? "on" : ""));
        }
        printf("changed %d times, cleaned again %d times\n", changes_seen, cleaned_again);
        assert(changes_seen >= 5 && cleaned_again >= 5 && heard_clean);
        // Nobody stops talking: after five seconds it changes anyway.
        int waits = 0;
        voice_model_update(age == LAG ? models : VOICE_MODEL_NOISE, 0); // no change wanted: the wait starts anew
        now = age == LAG ? VOICE_MODEL_NOISE : models;
        while (voice_model_update(now, 1) != now) waits++;
        printf("waited %d frames for somebody who talks\n", waits);
        assert(waits == 250);
    }
    usleep(300000); // the threads finish what they have: g++ frees the echo model's buffers at the end
    assert(!aec_strays());
    puts("voice model: ok");
    return 0;
}
