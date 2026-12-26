// SPDX-License-Identifier: AGPL-3.0-or-later
#include "voice_jitter.h"

#include <math.h>
#include <string.h>

#define RATE 48000
#define FRAME 960
#define TARGET_MIN 2    // 40 ms, as on a good line
#define TARGET_MAX 8    // 160 ms, on a line that keeps stopping
#define CONCEAL_MAX (5 * FRAME) // invent at most 100 ms, then silence
#define JUMP 100        // a number this far off is a new start, not a loss
#define WINDOW 500      // ticks (10 s) before an unused target goes down

static int slot_of(uint16_t seq) { return seq % VAU_JITTER_SLOTS; }
static int holds(const vau_jitter *j, uint16_t seq)
{
    return j->slot[slot_of(seq)].used && j->slot[slot_of(seq)].seq == seq;
}
// Of the numbers from next up to a packet with this time: how many had sound. A browser numbers
// its empty packets too, but they take no time.
static int sounds(const vau_jitter *j, int numbers, uint32_t ts, int span)
{
    const int32_t time = (int32_t)(ts - j->next_ts);
    const int most = time <= 0 ? 0 : (time - 1) / span + 1;
    return numbers < most ? numbers : most;
}
// Packets from the next one to the newest, missing ones included.
static int depth(const vau_jitter *j)
{
    const int s = slot_of(j->newest);
    return j->waiting ? sounds(j, (int16_t)(j->newest - j->next), j->slot[s].ts, j->slot[s].span) + 1 : 0;
}

static void advance(vau_jitter *j, int played)
{
    j->next++;
    j->done = j->done << 1 | (uint32_t)played;
}

// Goes past the empty numbers before the next packet we have. Returns how many with sound are
// missing there. Only while something waits.
static int pass_empty(vau_jitter *j, vau_jitter_counts *c)
{
    int numbers = 0;
    while (!holds(j, (uint16_t)(j->next + numbers)))
        numbers++;
    const int s = slot_of((uint16_t)(j->next + numbers));
    const int missing = sounds(j, numbers, j->slot[s].ts, j->slot[s].span);
    for (; numbers > missing; numbers--, c->empty++)
        advance(j, 0);
    return missing;
}

static void need(vau_jitter *j, int packets)
{
    if (packets > TARGET_MAX)
        packets = TARGET_MAX;
    if (packets > j->target)
        j->target = packets;
    j->window = 0;
}

int vau_jitter_put(vau_jitter *j, uint16_t seq, uint32_t ts, int silence, const uint8_t *opus, size_t n,
                   vau_jitter_counts *c)
{
    const int span = n && n <= VAU_JITTER_PACKET ? opus_packet_get_nb_samples(opus, (opus_int32)n, RATE) : 0;
    if (span <= 0 || span > VAU_JITTER_MAX)
        return 0;
    if (j->target < TARGET_MIN)
        j->target = TARGET_MIN;
    int ahead = (int16_t)(seq - j->next);
    if (j->started && j->restart && ahead < 0 && (int16_t)(j->newest - seq) < VAU_JITTER_SLOTS && ahead > -VAU_JITTER_SLOTS) {
        j->next = seq; // nothing was played yet: the talk starts with this one
        j->next_ts = ts;
        ahead = 0;
    }
    if (j->started && ahead < 0 && ahead >= -JUMP && (++j->stale < 10 || j->waiting)) {
        // Its place is over. If it was missing there, hold more from now on.
        if (ahead >= -32 && j->done >> (-ahead - 1) & 1) {
            c->twice++;
        } else {
            c->late++;
            if (ahead >= -32)
                need(j, j->target - ahead);
        }
        return 0;
    }
    if (!j->started || ahead < 0 || ahead > JUMP) { // first packet, or the friend's app started again
        const int target = j->target;
        memset(j, 0, offsetof(vau_jitter, pcm));
        j->target = target;
        j->started = j->restart = 1;
        j->next = seq;
        j->next_ts = ts;
        ahead = 0;
    }
    j->stale = 0;
    if (ahead < VAU_JITTER_SLOTS && holds(j, seq)) {
        c->twice++;
        return 0;
    }
    c->copies += opus_packet_has_lbrr(opus, (opus_int32)n) > 0;
    if (j->dry && !j->ended && ts - j->next_ts <= (uint32_t)(ahead * span)) { // the word went on
        c->holes += !j->playing;
        if (ts == j->next_ts) // and nothing was lost: this one was late
            need(j, j->target + j->dry);
    }
    for (; ahead >= VAU_JITTER_SLOTS; ahead--) { // full: the oldest goes
        const int s = slot_of(j->next);
        if (holds(j, j->next)) {
            j->next_ts = j->slot[s].ts + (uint32_t)j->slot[s].span;
            j->slot[s].used = 0;
            j->waiting--;
            c->cut++;
        } else {
            c->lost++;
        }
        advance(j, 0);
    }
    if (!j->waiting || (int16_t)(seq - j->newest) > 0) {
        j->newest = seq;
        j->closing = silence;
    }
    j->dry = 0;
    j->waiting++;
    j->slot[slot_of(seq)].used = 1;
    j->slot[slot_of(seq)].silence = silence;
    j->slot[slot_of(seq)].span = span;
    j->slot[slot_of(seq)].seq = seq;
    j->slot[slot_of(seq)].len = (uint16_t)n;
    j->slot[slot_of(seq)].ts = ts;
    memcpy(j->slot[slot_of(seq)].opus, opus, n);
    if ((unsigned)depth(j) > c->queue_max)
        c->queue_max = (unsigned)depth(j);
    return 1;
}

// Leaves out one or more pitch periods (5 to 13 ms), blended so that no edge is heard; a quiet
// piece goes whole. enough: how alike the two ends must be. Returns the samples left. x: n stereo samples.
static int play_faster(int16_t *x, int n, double enough)
{
    enum { BLEND = 320, MIN = 240, MAX = 640 };
    if (n < MAX + BLEND)
        return n;
    double energy = 0;
    for (int i = 0; i < 2 * n; i++) // both sides: a friend's stereo may speak on one only
        energy += (double)x[i] * x[i];
    if (energy < 2 * n * 60.0 * 60.0)
        return 0;
    double here = 0, best = 0;
    int cut = MIN;
    for (int i = 0; i < BLEND; i += 2)
        here += (double)x[2 * i] * x[2 * i];
    for (int lag = MIN; lag <= MAX; lag += 2) {
        double both = 0, there = 0;
        for (int i = 0; i < BLEND; i += 2) {
            const double v = x[2 * (i + lag)];
            both += x[2 * i] * v;
            there += v * v;
        }
        const double alike = both > 0 ? both / sqrt(here * there + 1) : 0;
        if (alike > best) {
            best = alike;
            cut = lag;
        }
    }
    if (best < enough)
        return n; // no clean place here, the next piece may have one
    for (int i = 0; i < 2 * BLEND; i++)
        x[i] = (int16_t)((x[i] * (2 * BLEND - i) + x[i + 2 * cut] * i) / (2 * BLEND));
    memmove(x + 2 * BLEND, x + 2 * (BLEND + cut), sizeof *x * 2 * (size_t)(n - BLEND - cut));
    return n - cut;
}

// Decodes the next piece onto the end of pcm. 0 when there is nothing to play.
static int decode_next(vau_jitter *j, OpusDecoder *dec, vau_jitter_counts *c)
{
    int16_t *out = j->pcm + 2 * j->have;
    int missing = j->waiting ? pass_empty(j, c) : 0;
    if (missing) { // lost: later ones are here
        // Sound invented while we waited already stood in for some; a long loss is not filled whole.
        const int span = j->slot[slot_of((uint16_t)(j->next + missing))].span;
        const int most = j->invented < CONCEAL_MAX ? (CONCEAL_MAX - j->invented) / span : 0;
        const int filled = j->invented / span;
        int skip = j->ended || filled > missing ? missing : filled;
        if (missing - skip > most)
            skip = missing - most;
        j->invented = 0;
        for (; skip; skip--, missing--, c->lost++) {
            advance(j, 0);
            j->next_ts += (uint32_t)span;
        }
        if (missing) {
            const int s = slot_of((uint16_t)(j->next + 1)), copy = missing == 1 &&
                opus_packet_has_lbrr(j->slot[s].opus, j->slot[s].len) > 0;
            const int n = copy ? opus_decode(dec, j->slot[s].opus, j->slot[s].len, out, span, 1)
                               : opus_decode(dec, NULL, 0, out, span, 0);
            advance(j, 0);
            c->lost++;
            if (n <= 0)
                return 0;
            *(copy ? &c->repaired : &c->concealed) += 1;
            j->next_ts += (uint32_t)n;
            j->have += n;
            return 1;
        }
    }
    if (j->waiting) {
        const int s = slot_of(j->next);
        if (j->restart)
            opus_decoder_ctl(dec, OPUS_RESET_STATE);
        j->restart = 0;
        const int n = opus_decode(dec, j->slot[s].opus, j->slot[s].len, out, VAU_JITTER_MAX, 0);
        j->slot[s].used = 0;
        j->waiting--;
        j->invented = 0;
        j->ended = j->slot[s].silence;
        j->next_ts = j->slot[s].ts + (uint32_t)j->slot[s].span;
        advance(j, 1);
        if (n <= 0)
            return 1; // broken packet: on to the next
        int least = depth(j) + 1;
        for (int i = 0; i < 8; i++)
            if (j->recent[i] < least)
                least = j->recent[i];
        j->have += n;
        j->since_faster += n;
        const int extra = least - j->target, most = (extra > 0 ? 52 : 5) * FRAME;
        if (j->since_faster > most)
            j->since_faster = most;
        if (extra > 0 && j->since_faster >= (extra > 2 ? 2 : 5) * FRAME) {
            // Noise has no pitch: after a while without a clean place any will do.
            const int tried = j->since_faster / FRAME;
            const double enough = tried > (extra > 2 ? 10 : 50) ? 0 : extra > 2 ? 0.5 : 0.8;
            const int left = play_faster(j->pcm, j->have, enough);
            if (left < j->have)
                j->since_faster = j->window = 0; // catching up is not the line's doing
            c->faster += (unsigned)(j->have - left);
            j->have = left;
        }
        return 1;
    }
    if (j->ended || j->invented >= CONCEAL_MAX) // the word is over, or the line is gone
        return 0;
    const int n = opus_decode(dec, NULL, 0, out, FRAME, 0); // late: go on with what the voice was doing
    if (n <= 0)
        return 0;
    c->concealed++;
    j->invented += n;
    j->have += n;
    return 1;
}

int vau_jitter_get(vau_jitter *j, OpusDecoder *dec, int16_t *stereo, vau_jitter_counts *c)
{
    if (j->started && !j->waiting && j->have < FRAME && j->dry < 1000)
        j->dry++;
    if (!j->playing && !j->have) {
        if (!j->waiting || (j->waiting < j->target && ++j->held < j->target))
            return 0;
        for (int missing = pass_empty(j, c); missing; missing--, c->lost++) // a new word: nothing to conceal before it
            advance(j, 0);
        j->invented = 0;
        j->playing = 1;
        for (int i = 0; i < 8; i++)
            j->recent[i] = 0;
    }
    if (j->playing) {
        const int waiting = depth(j);
        j->recent[j->recent_at++ & 7] = waiting;
        if (waiting && !j->closing) { // the end of a word empties the buffer: that says nothing
            if (!j->window || waiting < j->low)
                j->low = waiting;
            if (!j->window || waiting > j->high)
                j->high = waiting;
            if (++j->window >= WINDOW) { // the wait for packets changed by this much, the rest is only delay
                const int used = j->high - j->low + 1;
                if (used < j->target)
                    j->target = used > TARGET_MIN ? used : TARGET_MIN;
                j->window = 0;
            }
        }
        if ((unsigned)j->target > c->target_max)
            c->target_max = (unsigned)j->target;
        while (j->have < FRAME && decode_next(j, dec, c)) {}
        if (j->have < FRAME)
            j->playing = j->held = 0;
    }
    if (!j->have)
        return 0;
    const int n = j->have < FRAME ? j->have : FRAME;
    memcpy(stereo, j->pcm, sizeof *stereo * 2 * (size_t)n);
    memset(stereo + 2 * n, 0, sizeof *stereo * 2 * (size_t)(FRAME - n));
    j->have -= n;
    memmove(j->pcm, j->pcm + 2 * n, sizeof *stereo * 2 * (size_t)j->have);
    return 1;
}
