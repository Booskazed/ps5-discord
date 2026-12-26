// SPDX-License-Identifier: AGPL-3.0-or-later
// Call sound over a simulated network: the real engine (src/voice_audio.c), driven tick by tick
// on a fake clock, receives a friend's voice through loss, bunching, reordering and drift. What
// it plays is compared with what was said. Everything is seeded, so two runs give equal numbers.
//   voice-bench              every scenario, one line each
//   voice-bench -w DIR       also writes each scenario's sound to DIR (48 kHz mono, s16le)
//   voice-bench -i FILE.raw  says FILE.raw (48 kHz mono, s16le) instead of the made-up voice
#include "../src/voice_audio.h"
#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <pcm_stream.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double bench_ms; // the fake clock
static int bench_clock(clockid_t clock, struct timespec *t)
{
    (void)clock;
    const int64_t us = (int64_t)(bench_ms * 1000);
    t->tv_sec = us / 1000000;
    t->tv_nsec = us % 1000000 * 1000;
    return 0;
}
static ssize_t bench_recv(int fd, void *bytes, size_t count, int flags);
static ssize_t bench_send(int fd, const void *bytes, size_t count, int flags);
static size_t bench_play(ds5_pcm_stream *s, const uint8_t *bytes, size_t count);

#define clock_gettime bench_clock
#define recv bench_recv
#define send bench_send
#define ds5_pcm_receive bench_play
#include "../src/voice_audio.c"
#undef clock_gettime
#undef recv
#undef send
#undef ds5_pcm_receive

#define SECONDS 60
#define FRAMES (SECONDS * 50)
#define SAMPLES (FRAMES * VAU_FRAME)
#define TAIL 50 // ticks after the last word
#define SSRC 77

static int16_t said[SAMPLES], played[SAMPLES + TAIL * VAU_FRAME];
static uint32_t lcg = 1;
static double uniform(void)
{
    lcg = lcg * 1664525u + 1013904223u;
    return ((lcg >> 8) + 0.5) / 16777216.0;
}

// Syllables: a gliding pitch with formant-weighted harmonics and short pauses. No hiss: a codec
// is free to replace noise by other noise, which compare() would take for damage.
static void make_voice(void)
{
    double phase = 0;
    for (int at = 0; at < SAMPLES;) {
        const int len = (int)(VAU_RATE * (0.09 + 0.16 * uniform()));
        const double f0 = 95 + 120 * uniform(), f1 = f0 * (0.8 + 0.4 * uniform());
        const double a = 300 + 500 * uniform(), b = 900 + 1500 * uniform();
        const int vowel = uniform() >= 0.12;
        double w[24];
        for (int h = 0; h < 24; h++) {
            const double f = (h + 1) * f0;
            w[h] = exp(-pow((f - a) / 180, 2)) + 0.6 * exp(-pow((f - b) / 250, 2)) + 0.03;
        }
        for (int i = 0; i < len && at < SAMPLES; i++, at++) {
            const double x = (double)i / len, env = vowel ? sin(M_PI * x) : 0;
            double v = 0;
            phase += 2 * M_PI * (f0 + (f1 - f0) * x) / VAU_RATE;
            for (int h = 0; vowel && h < 24; h++)
                v += w[h] * sin((h + 1) * phase);
            said[at] = (int16_t)(4500 * env * v);
        }
        if (phase > 1e6)
            phase = fmod(phase, 2 * M_PI);
    }
}

// ---- the network -----------------------------------------------------------------
typedef struct {
    const char *name;
    double loss;        // packets lost, each on its own
    double burst;       // chance per packet that a loss of 3 in a row starts
    double hold_ms, hold_every_s; // the line stops this long about this often, then all arrive together
    double jitter_ms;   // later by up to this, in order
    double swap;        // chance that a packet comes after the next one
    double twice;       // chance that a packet comes twice
    double ppm;         // the friend's clock against ours
    double stall_ms, stall_every_s; // our engine wakes up this late about this often. Shows what a
                                    // pile of packets does; how the player bridges the wait is not measured
    int pauses;         // the friend stops sending between sentences
} scenario;

typedef struct {
    double at;
    int len;
    uint8_t bytes[VAU_MAX_PKT];
} datagram;
static datagram *net;
static int net_count, net_next;
static const uint8_t bench_key[32] = {7};

static int by_arrival(const void *a, const void *b)
{
    const double d = ((const datagram *)a)->at - ((const datagram *)b)->at;
    return d < 0 ? -1 : d > 0;
}

static void say(const scenario *s)
{
    // As Discord's own clients send: repair copies in each packet.
    OpusEncoder *e = vau_encoder_new();
    assert(e);
    opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(30));
    uint16_t number = 65000; // wraps early
    uint32_t stamp = 0xffff0000u;
    double line_free = 0, next_hold = s->hold_every_s * 1000, last = 0;
    int in_burst = 0;
    net_count = net_next = 0;
    for (int i = 0; i < FRAMES; i++, stamp += VAU_FRAME) {
        uint8_t opus[VAU_MAX_PKT];
        int n = opus_encode(e, said + (size_t)i * VAU_FRAME, VAU_FRAME, opus, sizeof opus);
        assert(n > 0);
        if (s->pauses && i % 200 >= 150) { // 3 s of talk, 1 s of nothing
            if (i % 200 >= 155)
                continue;
            static const uint8_t silence[3] = {0xf8, 0xff, 0xfe};
            memcpy(opus, silence, n = 3);
        }
        const uint16_t mine = number++;
        const double sent = 1000 + (i + 1) * 20.0 * (1 + s->ppm / 1e6);
        if (s->hold_ms > 0 && sent - 1000 >= next_hold) {
            line_free = 1000 + next_hold + s->hold_ms;
            next_hold += s->hold_every_s * 1000 * (0.5 + uniform());
        }
        double at = sent + 30 + s->jitter_ms * uniform();
        if (at < line_free + 30)
            at = line_free + 30;
        if (at < last)
            at = last;
        last = at;
        if (uniform() < s->burst)
            in_burst = 3;
        if (uniform() < s->loss || (in_burst && in_burst--))
            continue;
        if (uniform() < s->swap)
            at += 25;
        datagram *d = &net[net_count++];
        d->at = at + net_count * 1e-6; // a stable order
        d->len = (int)vau_build_packet(NULL, bench_key, SSRC, mine, stamp, (uint32_t)i, opus, (size_t)n, d->bytes,
                                       sizeof d->bytes);
        assert(d->len);
        if (uniform() < s->twice) {
            net[net_count] = *d;
            net[net_count++].at += 3;
        }
    }
    opus_encoder_destroy(e);
    qsort(net, (size_t)net_count, sizeof *net, by_arrival);
}

static ssize_t bench_recv(int fd, void *bytes, size_t count, int flags)
{
    if (fd != udp || fd < 0)
        return recv(fd, bytes, count, flags);
    if (net_next == net_count || net[net_next].at > bench_ms) {
        errno = EAGAIN;
        return -1;
    }
    const datagram *d = &net[net_next++];
    memcpy(bytes, d->bytes, (size_t)d->len);
    return d->len;
}

static ssize_t bench_send(int fd, const void *bytes, size_t count, int flags)
{
    return fd == udp && fd >= 0 ? (ssize_t)count : send(fd, bytes, count, flags);
}

static int out_tick;
static size_t bench_play(ds5_pcm_stream *s, const uint8_t *bytes, size_t count)
{
    (void)s;
    const int16_t *stereo = (const int16_t *)(const void *)bytes;
    assert(count == 4 * VAU_FRAME);
    if (out_tick < FRAMES + TAIL)
        for (int i = 0; i < VAU_FRAME; i++)
            played[out_tick * VAU_FRAME + i] = stereo[2 * i];
    return count;
}

// ---- what a listener would notice -------------------------------------------------
typedef struct {
    double lost;    // percent of the spoken sound that never came out
    double holes;   // times a minute that a word was cut by silence
    double damaged; // percent of the sound played that is not like anything said around then
    double delay, delay_max; // ms from said to played: median, 99th percentile
} heard;

#define DS 6 // compare at 8 kHz
#define STEP (VAU_FRAME / DS)
static int by_value(const void *a, const void *b)
{
    const double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}

static heard compare(const scenario *s)
{
    const int n = SAMPLES / DS, total = (SAMPLES + TAIL * VAU_FRAME) / DS, window = 3 * STEP, max_lag = 40 * STEP;
    float *x = calloc((size_t)(total + window), sizeof *x), *y = calloc((size_t)(total + window), sizeof *y);
    uint8_t *covered = calloc(FRAMES, 1);
    double *lags = malloc(sizeof *lags * (FRAMES + TAIL));
    assert(x && y && covered && lags);
    for (int i = 0; i < total; i++)
        for (int k = 0; k < DS; k++) {
            x[i] += i < n && !(s->pauses && i / STEP % 200 >= 150) ? said[i * DS + k] / (float)DS : 0;
            y[i] += played[i * DS + k] / (float)DS;
        }
    int good = 0, bad = 0, holes = 0, silent = 0, lag_now = 4 * STEP;
    for (int t = 0; t + window <= total; t += STEP) {
        double energy = 0;
        for (int i = 0; i < window; i++)
            energy += y[t + i] * y[t + i];
        double now = 0, then = 0; // is this very block silent while the friend was mid-word?
        for (int i = 0; i < STEP; i++) {
            now += y[t + i] * y[t + i];
            const int from = t + i - lag_now;
            then += from >= 0 ? x[from] * x[from] : 0;
        }
        if (now < STEP * 4.0 && then > STEP * 250.0 * 250.0) {
            if (!silent++)
                holes++;
        } else {
            silent = 0;
        }
        if (energy < window * 100.0 * 100.0)
            continue;
        double best = 0;
        int best_lag = -1;
        for (int lag = 0; lag <= max_lag && lag <= t; lag++) {
            float xy = 0, xx = 0;
            for (int i = 0; i < window; i++) {
                const float v = x[t + i - lag];
                xy += v * y[t + i];
                xx += v * v;
            }
            if (xy > 0 && xx > 0) {
                const double c = xy / sqrt(xx * energy);
                if (c > best) {
                    best = c;
                    best_lag = lag;
                }
            }
        }
        if (best < 0.75) {
            bad++;
            continue;
        }
        lags[good++] = best_lag * 1000.0 * DS / VAU_RATE;
        lag_now = best_lag;
        // Only the middle of the window counts as heard: its edges may be a neighbour's.
        for (int f = (t - best_lag + STEP) / STEP; f <= (t - best_lag + 2 * STEP - 1) / STEP; f++)
            if (f < FRAMES)
                covered[f] = 1;
    }
    int spoken = 0, missing = 0;
    for (int f = 0; f + 3 < FRAMES; f++) {
        double e = 0;
        for (int i = 0; i < STEP; i++)
            e += x[f * STEP + i] * x[f * STEP + i];
        if (e < STEP * 250.0 * 250.0)
            continue;
        spoken++;
        missing += !covered[f];
    }
    qsort(lags, (size_t)good, sizeof *lags, by_value);
    heard h = {.lost = 100.0 * missing / (spoken ? spoken : 1),
               .holes = holes * 60.0 / SECONDS,
               .damaged = 100.0 * bad / (good + bad ? good + bad : 1),
               .delay = good ? lags[good / 2] : 0,
               .delay_max = good ? lags[good * 99 / 100] : 0};
    free(x), free(y), free(covered), free(lags);
    return h;
}

static heard run(const scenario *s, const char *dir)
{
    lcg = 42;
    say(s);
    memset(played, 0, sizeof played);
    bench_ms = 1000;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0);
    vau_attach(fd, bench_key, 42, "1", 0);
    vau_set_flags(1, 0);
    vau_map_ssrc(SSRC, "2");
    double next_stall = s->stall_every_s * 1000, late = 0;
    pthread_mutex_lock(&mu);
    for (out_tick = 0; out_tick < FRAMES + TAIL; out_tick++) {
        const double due = 1000 + (out_tick + 1) * 20.0;
        if (s->stall_ms > 0 && due - 1000 >= next_stall) {
            late = due + s->stall_ms;
            next_stall += s->stall_every_s * 1000;
        }
        bench_ms = due < late ? late : due; // after a stall the missed ticks run at once
        tick();
    }
    pthread_mutex_unlock(&mu);
    vau_detach();
    close(fd);
    if (dir) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.raw", dir, s->name);
        FILE *f = fopen(path, "wb");
        assert(f && fwrite(played, sizeof played, 1, f) == 1);
        fclose(f);
    }
    return compare(s);
}

static const scenario scenarios[] = {
    {.name = "clean"},
    {.name = "pauses", .pauses = 1},
    {.name = "jitter-30ms", .jitter_ms = 30},
    {.name = "loss-1", .loss = .01},
    {.name = "loss-5", .loss = .05},
    {.name = "loss-3-in-a-row", .burst = .01},
    {.name = "swapped", .swap = .02, .twice = .01},
    {.name = "bunch-100ms", .hold_ms = 100, .hold_every_s = 3},
    {.name = "bunch-200ms", .hold_ms = 200, .hold_every_s = 3},
    {.name = "one-bunch", .hold_ms = 300, .hold_every_s = 45},
    {.name = "slow-clock", .ppm = 300},
    {.name = "fast-clock", .ppm = -300},
    {.name = "busy-console", .stall_ms = 70, .stall_every_s = 2},
    {.name = "bad-wifi", .loss = .02, .hold_ms = 150, .hold_every_s = 4, .jitter_ms = 15, .swap = .01, .pauses = 1},
};

int main(int argc, char **argv)
{
    const char *dir = NULL, *input = NULL;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-w"))
            dir = argv[i + 1];
        else if (!strcmp(argv[i], "-i"))
            input = argv[i + 1];
    }
    net = calloc(2 * FRAMES, sizeof *net);
    assert(net);
    if (input) {
        FILE *f = fopen(input, "rb");
        assert(f);
        size_t n = fread(said, 2, SAMPLES, f);
        fclose(f);
        assert(n);
        for (size_t i = n; i < SAMPLES; i++) // over and over
            said[i] = said[i - n];
    } else {
        make_voice();
    }
    assert(vau_ext_acquire(VAU_EXT_BT)); // a headset route: the mixed sound arrives in bench_play
    enum { COUNT = sizeof scenarios / sizeof *scenarios, AT_ONCE = 4 };
    heard *h = mmap(NULL, COUNT * sizeof *h, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(h != MAP_FAILED);
    fflush(NULL);
    for (int i = 0, running = 0; i < COUNT || running;) { // each scenario in its own process
        if (i < COUNT && running < AT_ONCE) {
            pid_t child = fork();
            assert(child >= 0);
            if (!child) {
                h[i] = run(&scenarios[i], dir);
                _exit(0);
            }
            i++, running++;
            continue;
        }
        int status;
        assert(wait(&status) > 0 && status == 0);
        running--;
    }
    printf("%-16s %8s %8s %9s %9s %9s\n", "scenario", "lost %", "holes/m", "damaged %", "delay ms", "p99 ms");
    for (int i = 0; i < COUNT; i++)
        printf("%-16s %8.2f %8.1f %9.2f %9.0f %9.0f\n", scenarios[i].name, h[i].lost, h[i].holes, h[i].damaged,
               h[i].delay, h[i].delay_max);
    free(net);
    return 0;
}
