// SPDX-License-Identifier: AGPL-3.0-or-later
#include "voice_model.h"
#include "app_path.h"
#include "log.h"
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>

// Up to two models, one after the other, each on its own thread: ECHO takes the call's sound out, NOISE the rest.
// A result is due DELAY frames after its sound was given (60 ms), and the models themselves are lag() samples behind
// (31 and 50 ms). Both together need about 16 ms for a frame, but on the PS5 the microphone's frames often come two at a
// time after a tick with none, and the second one then has 20 ms less. A late frame goes out as captured, just as old, so
// nothing is skipped or heard twice; the cleaned sound is back after BACK frames in time, one after the other. Each
// change is a fade of FADE frames, without a jump.
// More than MAX_LATE late within CHECK frames (1 s): a pause of PAUSE frames (3 s) without work for the model.
// PAUSES of them within SPAN frames (2 minutes), or numbers that are none: off until the next call or switch. The sound
// keeps its age all the while. Another set of models in the middle of a call (LocalVQE rests while a headset plays the
// call) changes the age by a fade of one frame, and captured sound fills the time until the new set has something.
// Such a change, and the first start, wait for a moment without a voice, WAIT frames (5 s) at most.
// PRIORITY: 700 is the PS5's normal, larger gives way to the game and to the voice engine.
enum { F = 960, SLOTS = 16, DELAY = 3, WINDOW = 250, PRIORITY = 740 };
enum { BACK = 10, FADE = 5, CHECK = 50, MAX_LATE = 10, PAUSE = 150, PAUSES = 10, SPAN = 6000, WAIT = 250 };
enum { ECHO = VOICE_MODEL_ECHO, NOISE = VOICE_MODEL_NOISE };
enum { LOUD = 150, SILENT = 15 }; // RMS, for the line at the end of a call
// The call's sound waits GUARD samples, as ticks bring none to three microphone frames; FAR samples of it are kept.
enum { GUARD = 2 * F, FAR = 1 << 15, LOOK = 50 };
typedef struct echo48 echo48;
echo48 *echo48_open(const char *numbers);
void echo48_reset(echo48 *);
int echo48_step(echo48 *, const int16_t *mic, const int16_t *call, int16_t *out); // 20 ms; 0: numbers that are none
int nn8_open(const char *weights, const char *start);
void nn8_reset(void);
int nn8_step(const int16_t *in, int16_t *out); // 10 ms; 0: numbers that are none

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
// under m; frame numbers start at 1, 0: nothing there
typedef struct {
    int16_t in[SLOTS][F];
    int bad[SLOTS]; // still holds sound from before a hole
    uint64_t pushed, taken;
} stage;
static stage echo_in, noise_in;
static int16_t call_in[SLOTS][F], done[SLOTS][F]; // call_in: the call's sound for echo_in
static atomic_ullong done_no[SLOTS]; // written after its sound, so the engine reads both without the lock
static uint64_t k;           // the engine's frame number
static atomic_ullong first;  // frames up to here are not for the models: from before a reset or a change of models
static uint64_t quiet;       // the engine's: frames up to here never come out, they are from before a reset
static int aged = -1;        // the engine's: how old the sound was before the models changed, until the next frame
// the engine's: this window's frames, the same for CHECK, frames in time in a row, pauses so far and their frames
static unsigned asked, late, tried, missed, good, pauses;
static uint64_t paused_at[PAUSES], resume; // no work for the model before frame resume
static int cleaned = 1, faded = FADE;      // what goes out now, and how many frames of the fade to it are done
static double from;                        // the captured sound's level where its fade starts
static int16_t last;                       // the last sample that went out
static double was_in, was_out;             // the last frame's energy, as captured and as it went out
static atomic_int state;                   // 0 on, 1 paused, 2 gave up
static atomic_int ready, failed; // which models are open, and which cannot be
static atomic_int mode;      // which work now
static atomic_int heard;     // those whose sound has gone out since they work
static int calm = SLOTS; // the engine's: frames since the last loud one came in
static atomic_ullong broken; // the last frame for which a model gave numbers that are none
// the engine's, for this call: frames, those with sound in the microphone, and how many of these came out silent
static unsigned total, loud, silent;
// the engine's: the call's sound, how much of it came, and the one that belongs to the next microphone sample
static int16_t far[FAR];
static uint64_t far_wr, far_rd, far_least;
static int far_synced, far_looked;

static int lag(int models) { return (models & ECHO ? 1488 : 0) + (models & NOISE ? 2400 : 0); }

static double energy(const int16_t *f)
{
    double e = 0;
    for (int i = 0; i < F; i++)
        e += (double)f[i] * f[i];
    return e / F;
}

static const char *clock_text(void)
{
    static char b[16]; // the engine's
    struct tm tm;
    const time_t t = time(NULL);
    strftime(b, sizeof b, "%H:%M:%S", gmtime_r(&t, &tm));
    return b;
}

const char *voice_model_state(int model)
{
    static const char *const name[] = {"on", "paused", "off"};
    const int now = state; // before heard: a new start clears that first
    return mode & model && (heard & model || now) ? name[now] : "";
}

void voice_model_reset(void)
{
    first = quiet = k;
    heard = 0;
    calm = SLOTS;
    aged = -1;
    cleaned = !state; // after a pause BACK frames in time come first, also here
    faded = FADE;
    good = 0;
    last = 0;
    was_in = was_out = 0;
    far_synced = 0;
    far_wr = far_rd = 0;
}

void voice_model_call(const int16_t *stereo)
{
    if (!(mode & ECHO))
        return;
    for (int i = 0; i < F; i++)
        far[(far_wr + (unsigned)i) % FAR] = (int16_t)((stereo[2 * i] + stereo[2 * i + 1]) / 2);
    far_wr += F;
}

void voice_model_skip(int samples)
{
    far_rd += (unsigned)samples;
}

// The call's sound that belongs to this microphone frame. The pairing only has to stay the same: the model finds the
// rest. It moves when the two sides lost each other, or when the microphone stays behind (lost samples, clocks apart).
static void take_call(int16_t out[F])
{
    const uint64_t behind = far_wr - far_rd - F; // huge when the microphone is ahead
    int move = !far_synced || behind > 9 * F;
    if (!move) {
        far_least = !far_looked || behind < far_least ? behind : far_least;
        if (++far_looked >= LOOK) {
            far_looked = 0;
            move = far_least > GUARD + F;
        }
    }
    if (move) {
        if (far_wr < F + GUARD) { // the call has just begun
            memset(out, 0, F * sizeof *out);
            return;
        }
        far_rd = far_wr - F - GUARD;
        far_synced = 1;
        far_looked = 0;
    }
    for (int i = 0; i < F; i++)
        out[i] = far[(far_rd + (unsigned)i) % FAR];
    far_rd += F;
}

static void pause_model(void)
{
    paused_at[pauses++ % PAUSES] = k;
    const int bad = broken > first, over = bad || (pauses >= PAUSES && k - paused_at[pauses % PAUSES] < SPAN);
    resume = over ? UINT64_MAX : k + PAUSE;
    state = over ? 2 : 1;
    LOG("voice model: %s UTC %s: %s, %u of %u frames late", clock_text(),
        over ? "GAVE UP until the next call or switch" : "PAUSED for 3 s", bad ? "bad numbers" : "too slow", missed, tried);
    tried = missed = 0;
}

// The engine never waits: when a worker holds the lock, as often with two frames at a time, this frame is given with the next.
void voice_model_frame(int16_t pcm[F])
{
    static int16_t raw[SLOTS * F], call[SLOTS * F]; // the engine's own copy; frame k starts at sample k * F
    const int now_on = mode, behind = lag(now_on);
    stage *const s = now_on & ECHO ? &echo_in : &noise_in;
    int16_t clean[F] = {0};
    k++;
    calm = energy(pcm) > LOUD * LOUD ? 0 : calm + (calm < SLOTS);
    memcpy(raw + k % SLOTS * F, pcm, F * sizeof *pcm);
    if (now_on & ECHO)
        take_call(call + k % SLOTS * F);
    if (broken > first && state != 2)
        pause_model();
    const uint64_t want = k > first + DELAY ? k - DELAY : 0;
    const int working = k >= resume;
    int there = working && !want && first == quiet; // silence is right only after a reset
    const uint64_t oldest = (quiet + 1) * F + DELAY * F, start = k * F; // nothing from before the reset
    const unsigned was_behind = (unsigned)(aged < 0 ? behind : aged);
    aged = -1;
#define CAPTURED(at, age) ((at) >= oldest + (age) ? raw[((at) - DELAY * F - (age)) % (SLOTS * F)] : 0)
    for (int i = 0; i < F; i++)
        pcm[i] = (int16_t)((CAPTURED(start + i, was_behind) * (F - 1 - i) + CAPTURED(start + i, (unsigned)behind) * (i + 1)) / F);
    if (working && pthread_mutex_trylock(&m) == 0) {
        if (k - s->pushed >= SLOTS)
            s->pushed = k - 1;
        while (s->pushed < k) { // with those that found the lock busy
            const uint64_t n = ++s->pushed % SLOTS;
            memcpy(s->in[n], raw + n * F, sizeof s->in[0]);
            s->bad[n] = 0;
            memcpy(call_in[n], call + n * F, sizeof call_in[0]);
        }
        pthread_cond_broadcast(&c);
        pthread_mutex_unlock(&m);
    }
    if (working && want && done_no[want % SLOTS] == want) {
        memcpy(clean, done[want % SLOTS], sizeof clean);
        there = 1;
    }

    good = there && want ? good + 1 : 0;
    if (good >= BACK)
        heard |= now_on;
    const double now_in = energy(pcm);
    double off = 0;
    if (cleaned && !there) { // from the level of the last frame up to the captured sound, starting where the last sample was
        cleaned = faded = 0;
        from = was_out < was_in ? sqrt(was_out / was_in) : 1;
        off = last - from * CAPTURED(start - 1, was_behind);
    } else if (!cleaned && good >= BACK) {
        cleaned = 1;
        faded = 0;
        if (state == 1) {
            state = 0;
            LOG("voice model: %s UTC BACK after a pause", clock_text());
        }
    }
    for (int i = 0; i < F; i++) {
        const double w = faded < FADE ? (faded + (i + 1.0) / F) / FADE : 1;
        const double v = cleaned ? clean[i] * w + pcm[i] * (1 - w) : pcm[i] * (from + (1 - from) * w) + off * (1 - (i + 1.0) / F);
        pcm[i] = (int16_t)lrint(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    faded += faded < FADE;
#undef CAPTURED
    last = pcm[F - 1];
    was_in = now_in;
    was_out = energy(pcm);
    total++;
    loud += now_in > LOUD * LOUD;
    silent += now_in > LOUD * LOUD && was_out < SILENT * SILENT;

    if (working && k >= resume + (resume ? BACK : 0)) { // the first results after a pause need a moment
        tried++;
        missed += !there;
        if (missed > MAX_LATE)
            pause_model();
        else if (tried == CHECK)
            tried = missed = 0;
    }
    late += !there;
    if (++asked < WINDOW)
        return;
    LOG("voice model: %u of %u frames late or paused", late, asked);
    asked = late = 0;
}

static int64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

// FNV-1a
static int file_is(const char *path, uint64_t sum)
{
    static unsigned char block[1 << 16]; // the noise worker's
    FILE *f = fopen(path, "rb");
    uint64_t h = 0xcbf29ce484222325;
    for (size_t n; f && (n = fread(block, 1, sizeof block, f)) > 0;)
        for (size_t i = 0; i < n; i++)
            h = (h ^ block[i]) * 0x100000001b3;
    if (f)
        fclose(f);
    return h == sum;
}

static void *worker(void *arg)
{
    const int me = arg == &echo_in ? ECHO : NOISE;
    const char *const name = me == ECHO ? "echo" : "noise";
    stage *const s = arg;
    echo48 *e = NULL;
    char file[APP_PATH_CAP + 64], start[APP_PATH_CAP + 64];
    snprintf(file, sizeof file, "%s", app_file(me == ECHO ? "voice-model/echo.bin" : "voice-model/weights.d8.bin"));
    snprintf(start, sizeof start, "%s", app_file("voice-model/init.d8.bin"));
    const int64_t began = now_us();
    // Only the very files this was made for: one bad number and nobody is heard any more.
    static pthread_mutex_t opening = PTHREAD_MUTEX_INITIALIZER; // one after the other: echo48_open() asks for its memory first
    pthread_mutex_lock(&opening);
    const int opened = me == ECHO ? (e = echo48_open(file)) != NULL
                                  : file_is(file, 0x91e638342f592f8e) && file_is(start, 0x221303ada02641af) && nn8_open(file, start);
    pthread_mutex_unlock(&opening);
    if (!opened) {
        LOG("voice model: %s: cannot open %s, the microphone stays as it is", name, file);
        failed |= me;
        return NULL;
    }
    _mm_setcsr(_mm_getcsr() | 0x8040); // tiny numbers count as zero: silence must not get slow
    const struct sched_param p = {.sched_priority = PRIORITY};
    const int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
    LOG("voice model: %s ready after %lld ms, thread priority %d rc %d", name, (long long)(now_us() - began) / 1000, PRIORITY, rc);
    ready |= me;

    uint64_t seen = UINT64_MAX, valid = 0;
    double before = 0, after = 0;
    int64_t sum = 0, worst = 0;
    unsigned n = 0, dropped = 0;
    for (;;) {
        int16_t a[F], b[F], call[F];
        pthread_mutex_lock(&m);
        while (s->taken == s->pushed)
            pthread_cond_wait(&c, &m);
        const uint64_t t = s->pushed - s->taken > DELAY + 1 ? s->pushed : s->taken + 1; // too far behind: the newest only
        const uint64_t from = first;
        const int on = mode;
        const unsigned own = (unsigned)(lag(me) + F - 1) / F; // so long the model holds sound from before a hole
        if (t != s->taken + 1) {
            dropped += (unsigned)(t - s->taken - 1);
            valid = t + own;
        }
        const int bad = s->bad[t % SLOTS];
        s->taken = t;
        memcpy(a, s->in[t % SLOTS], sizeof a);
        if (me == ECHO)
            memcpy(call, call_in[t % SLOTS], sizeof call);
        pthread_mutex_unlock(&m);
        if (t <= from || !(on & me))
            continue;
        if (seen != from) {
            seen = from;
            if (me == ECHO)
                echo48_reset(e);
            else
                nn8_reset();
            valid = 0; // nothing from before the hole is left in it
        }
        if (bad)
            valid = t + 1 + own;
        const int64_t at = now_us();
        int fine;
        if (me == ECHO)
            fine = echo48_step(e, a, call, b);
        else {
            fine = nn8_step(a, b);
            fine &= nn8_step(a + F / 2, b + F / 2);
        }
        const int64_t took = now_us() - at;
        pthread_mutex_lock(&m);
        if (on != mode || t <= first)
            ; // the setting changed meanwhile, or changed and changed back: this sound is from before
        else if (!fine)
            broken = t; // this frame is late, and the engine gives up
        else if (me == ECHO && on & NOISE) { // frames missing here are missing there: the hole is seen again
            memcpy(noise_in.in[t % SLOTS], b, sizeof b);
            noise_in.bad[t % SLOTS] = t < valid;
            noise_in.pushed = t;
            pthread_cond_broadcast(&c);
        } else {
            memcpy(done[t % SLOTS], b, sizeof b);
            done_no[t % SLOTS] = t >= valid ? t : 0;
        }
        pthread_mutex_unlock(&m);

        n++;
        sum += took;
        if (took > worst)
            worst = took;
        before += energy(a);
        after += energy(b);
        if (n < WINDOW)
            continue;
        LOG("voice model: %s: %u frames, RMS in %.1f out %.1f, time mean %lld worst %lld us, dropped %u", name, n,
            sqrt(before / n), sqrt(after / n), (long long)(sum / n), (long long)worst, dropped);
        before = after = 0;
        sum = worst = 0;
        n = dropped = 0;
    }
    return NULL;
}

int voice_model_update(int want, int talking)
{
    static int started, waited, wanted;
    const int again = want & ~wanted; // the next call or switch tries again what could not be opened
    wanted = want;
    started &= ~(atomic_fetch_and(&failed, ~again) & again);
    for (int one = ECHO; one <= NOISE; one <<= 1) {
        if (!(want & one & ~started))
            continue;
        started |= one;
        pthread_attr_t a;
        pthread_t t;
        pthread_attr_init(&a);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&a, 1024 * 1024);
        if (pthread_create(&t, &a, worker, one == ECHO ? &echo_in : &noise_in)) {
            failed |= one;
            LOG("voice model: no thread, the microphone stays as it is");
        }
        pthread_attr_destroy(&a);
    }
    // At the start of a call one change is enough: all together.
    const int on = !mode && want & ~(ready | failed) ? 0 : want & ready;
    // Off and on again while someone speaks: nothing has changed yet, but whoever does that wants a new try.
    const int retry = on == mode && state == 2 && again & mode;
    if (on == mode && !retry)
        waited = 0;
    else if (!retry && talking >= 0 && (talking || (mode && calm < (lag(mode | on) + F - 1) / F + DELAY)) && waited < WAIT)
        waited++; // what is still in the models would be cut out of the middle of a word
    else {
        waited = 0;
        if (!on)
            LOG("voice model: end: %.1f s, %.1f s of them with sound in the microphone, %.1f s of these silent after cleaning",
                total * .02, loud * .02, silent * .02);
        if (!mode)
            total = loud = silent = 0;
        asked = late = tried = missed = pauses = 0;
        resume = 0;
        heard &= state ? 0 : on & mode;
        state = 0;
        // first the new start: frames up to it do no harm in either mode, later ones know the new one
        if (mode && on) { // in the middle of the call: the sound goes on
            aged = lag(mode);
            first = k;
            good = 0;
            far_synced = 0;
            far_wr = far_rd = 0;
        } else
            voice_model_reset();
        mode = on;
    }
    return mode;
}
