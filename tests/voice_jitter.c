// SPDX-License-Identifier: AGPL-3.0-or-later
// The receive buffer for friends' voices (src/voice_jitter.c), packet by packet.
#include "../src/voice_jitter.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FRAME = 960, TONES = 50 };
static uint8_t tone[TONES][400];
static int tone_len[TONES];
static const uint8_t silence[3] = {0xf8, 0xff, 0xfe};
static vau_jitter_counts c;
static int16_t out[2 * FRAME];

static void make_tone(void)
{
    OpusEncoder *e = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, NULL);
    assert(e);
    opus_encoder_ctl(e, OPUS_SET_BITRATE(64000));
    opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(10));
    for (int f = 0; f < TONES; f++) {
        int16_t pcm[FRAME];
        for (int i = 0; i < FRAME; i++) // 200 Hz fits a second exactly, so the tones repeat without a seam
            pcm[i] = (int16_t)(6000 * sin(2 * M_PI * 200 * (f * FRAME + i) / 48000) +
                               3000 * sin(2 * M_PI * 600 * (f * FRAME + i) / 48000));
        tone_len[f] = opus_encode(e, pcm, FRAME, tone[f], sizeof tone[f]);
        assert(tone_len[f] > 3);
    }
    opus_encoder_destroy(e);
}

typedef struct {
    vau_jitter *j;
    OpusDecoder *d;
} friend;
static friend start(void)
{
    friend f = {calloc(1, sizeof(vau_jitter)), opus_decoder_create(48000, 2, NULL)};
    assert(f.j && f.d);
    memset(&c, 0, sizeof c);
    return f;
}
static void stop(friend f)
{
    free(f.j);
    opus_decoder_destroy(f.d);
}
// Packet i of a talk whose numbers start at first; i also sets the time stamp.
static void put(friend f, uint16_t first, int i)
{
    vau_jitter_put(f.j, (uint16_t)(first + i), 0xffffe000u + (uint32_t)i * FRAME, 0, tone[(i + TONES) % TONES],
                   (size_t)tone_len[(i + TONES) % TONES], &c);
}
static double loudness(void)
{
    double e = 0;
    for (int i = 0; i < FRAME; i++)
        e += (double)out[2 * i] * out[2 * i];
    return sqrt(e / FRAME);
}
static int get(friend f) { return vau_jitter_get(f.j, f.d, out, &c); }

// Numbers wrap, neighbours swap, some come twice: nothing is heard of it.
static void order(void)
{
    friend f = start();
    int spoken = 0;
    for (int i = 0; i < 200; i++) {
        if (i % 10 == 3)
            put(f, 65500, i + 1);
        else if (i % 10 == 4)
            put(f, 65500, i - 1);
        else
            put(f, 65500, i);
        if (i % 7 == 0)
            put(f, 65500, i);
        const int heard = get(f);
        spoken += heard;
        assert(!heard || i < 5 || loudness() > 2500);
    }
    assert(spoken >= 198 && !c.holes && !c.cut && c.concealed + c.repaired <= 1 && c.lost <= 1);
    assert(c.twice >= 25 && c.copies >= 50);
    stop(f);
}

// One lost packet comes back from its copy; three in a row are bridged; the voice keeps its level.
static void loss(void)
{
    friend f = start();
    for (int i = 0; i < 200; i++) {
        if (i != 50 && (i < 100 || i > 102))
            put(f, 0, i);
        assert(get(f) || i < 1);
        assert(i < 5 || loudness() > 800);
    }
    assert(c.lost == 4 && !c.late && c.repaired >= 1 && c.repaired + c.concealed >= 4 && c.repaired + c.concealed <= 6 && !c.holes);
    stop(f);
}

// Discord in a browser gives numbers to packets without sound, with the time of the one before.
// Nothing is invented for them, and the talk keeps its length.
static void empty_numbers(void)
{
    friend f = start();
    int number = 0, sounds = 0;
    for (int i = 0; i < 200; i++, number++) {
        vau_jitter_put(f.j, (uint16_t)(65400 + number), 0xffffe000u + (uint32_t)i * FRAME, 0, tone[i % TONES],
                       (size_t)tone_len[i % TONES], &c);
        if (i % 40 == 20)
            number++;
        if (i == 100)
            number += 2;
        sounds += get(f);
        assert(i < 5 || loudness() > 2500);
    }
    while (f.j->waiting) // what is still held
        sounds += get(f);
    assert(c.empty == 7 && !c.lost && !c.repaired && !c.concealed && !c.holes && !c.faster);
    assert(sounds == 200);
    stop(f);
}

// Tone i with any number: the time stamp follows the tone, not the number.
static void put_as(friend f, int number, int i)
{
    vau_jitter_put(f.j, (uint16_t)number, 5000u + (uint32_t)i * FRAME, 0, tone[i % TONES], (size_t)tone_len[i % TONES], &c);
}

// Every second number is empty: the buffer does not look fuller than it is, a lost packet beside
// an empty one still comes back from its copy, and a stop of the line still makes it longer.
static void every_second_empty(void)
{
    friend f = start();
    int sounds = 0;
    for (int i = 0; i < 300; i++) {
        if (i != 150)
            put_as(f, 2 * i, i);
        sounds += get(f);
    }
    assert(sounds >= 298 && c.lost == 1 && c.repaired == 1 && !c.concealed && !c.faster && c.queue_max <= 3);
    const int target = f.j->target;
    for (int i = 0; i < 4; i++) // the line stops
        get(f);
    put_as(f, 600, 300);
    assert(f.j->target > target && c.lost == 1);
    stop(f);
}

// The buffer runs over while every second number is empty: what is left plays without invented sound.
static void overflow_with_empty(void)
{
    friend f = start();
    for (int i = 0; i < 40; i++)
        put_as(f, 2 * i, i);
    assert(c.cut > 0);
    for (int i = 0; i < 5; i++)
        assert(get(f));
    assert(!c.repaired && !c.concealed);
    stop(f);
}

// Many late packets in a row do not throw away what still waits.
static void late_ones_keep_the_queue(void)
{
    friend f = start();
    for (int i = 0; i < 40; i++) {
        put(f, 0, i);
        get(f);
    }
    for (int i = 40; i < 43; i++)
        put(f, 0, i);
    const int waiting = f.j->waiting;
    for (int i = 0; i < 12; i++)
        put(f, 0, i);
    assert(waiting >= 3 && f.j->waiting == waiting);
    stop(f);
}

// Catching up on a stereo voice that speaks on the right side only: pieces get shorter, none goes whole.
static void right_side_only(void)
{
    friend f = start();
    OpusEncoder *e = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, NULL);
    assert(e);
    for (int p = 0; p < 20; p++) {
        int16_t pcm[2 * FRAME] = {0};
        uint8_t packet[1000];
        for (int i = 0; i < FRAME; i++)
            pcm[2 * i + 1] = (int16_t)(6000 * sin(2 * M_PI * 200 * (p * FRAME + i) / 48000));
        const int n = opus_encode(e, pcm, FRAME, packet, sizeof packet);
        assert(n > 3 && vau_jitter_put(f.j, (uint16_t)p, (uint32_t)p * FRAME, 0, packet, (size_t)n, &c));
    }
    opus_encoder_destroy(e);
    for (int i = 0; i < 15; i++) {
        const unsigned before = c.faster;
        assert(get(f) && c.faster - before < FRAME);
    }
    stop(f);
}

// Empty numbers after the end of a talk are not lost when the next one starts.
static void empty_after_the_end(void)
{
    friend f = start();
    for (int i = 0; i < 10; i++) {
        put_as(f, i, i);
        get(f);
    }
    vau_jitter_put(f.j, 10, 5000u + 10 * FRAME, 1, silence, sizeof silence, &c);
    for (int i = 0; i < 20; i++)
        get(f);
    for (int i = 11; i < 20; i++) { // numbers 11 to 15 were empty
        put_as(f, i + 5, i);
        get(f);
    }
    assert(!c.lost && c.empty == 5);
    stop(f);
}

// The first two packets swap places: both are heard.
static void swapped_start(void)
{
    friend f = start();
    put(f, 0, 1);
    put(f, 0, 0);
    put(f, 0, 2);
    int sounds = 0;
    for (int i = 0; i < 3; i++)
        sounds += get(f);
    assert(sounds == 3 && !c.late && !c.lost && !c.concealed && !f.j->waiting);
    stop(f);
}

// A packet that comes after its place was filled is not played again, but makes the buffer longer.
static void too_late(void)
{
    friend f = start();
    for (int i = 0; i < 60; i++) {
        if (i != 30)
            put(f, 10, i);
        if (i == 33)
            put(f, 10, 30);
        get(f);
    }
    assert(c.lost == 1 && c.late == 1 && c.repaired + c.concealed >= 1 && f.j->target > 2 && !c.holes);
    const int target = f.j->target;
    for (int i = 60; i < 70; i++) { // twice is not late
        put(f, 10, i);
        put(f, 10, i - 6);
        get(f);
    }
    assert(f.j->target == target);
    stop(f);
}

// The fault of 2026-12: in Go Live a friend's packets came in bunches, and 2.6 % of the voice
// was thrown away. Every 3 seconds the line stops for 200 ms, then all of it arrives at once.
static void bunches(void)
{
    friend f = start();
    int sent = 0, arrived = 0, deepest = 0;
    for (int tick = 0; tick < 3000; tick++) { // one minute
        sent++;
        if (tick % 150 < 140)
            while (arrived < sent)
                put(f, 65000, arrived++);
        get(f);
        if (tick > 600 && f.j->waiting > deepest)
            deepest = f.j->waiting;
    }
    assert(!c.cut);         // nothing is thrown away
    assert(c.holes <= 2);   // and after the first times the buffer bridges the wait
    assert(c.concealed < 80 && deepest <= 12);
    // The line is quiet again: the delay goes back to what a good line has, in 20 seconds of speech.
    while (arrived < sent)
        put(f, 65000, arrived++);
    for (int tick = 0; tick < 1100; tick++) {
        put(f, 65000, arrived++);
        assert(get(f));
    }
    assert(f.j->target == 2 && f.j->waiting <= 2);
    const unsigned faster = c.faster;
    for (int tick = 0; tick < 1000; tick++) {
        put(f, 65000, arrived++);
        assert(get(f));
    }
    assert(c.faster == faster); // and stays there, untouched
    stop(f);
}

// Words end with silence frames: no invented sound after them, no hole, no extra delay later.
static void pauses(void)
{
    friend f = start();
    uint16_t seq = 7;
    uint32_t ts = 0;
    for (int word = 0; word < 20; word++) {
        for (int i = 0; i < 30; i++, seq++, ts += FRAME) {
            const int quiet = i >= 25;
            vau_jitter_put(f.j, seq, ts, quiet, quiet ? silence : tone[i], quiet ? 3 : (size_t)tone_len[i], &c);
            get(f);
        }
        int after = 0;
        for (int i = 0; i < 40; i++, ts += FRAME)
            after += get(f);
        assert(after <= 2);
    }
    assert(!c.holes && !c.concealed && !c.repaired && !c.cut && f.j->target == 2);
    // The last packets of a word get lost: 100 ms of invented sound at most, then silence.
    for (int i = 0; i < 10; i++, seq++, ts += FRAME) {
        vau_jitter_put(f.j, seq, ts, 0, tone[i], (size_t)tone_len[i], &c);
        get(f);
    }
    int after = 0;
    for (int i = 0; i < 40; i++)
        after += get(f);
    assert(after >= 5 && after <= 7 && c.concealed == 5);
    ts += 40 * FRAME;
    seq = (uint16_t)(seq + 5);
    vau_jitter_put(f.j, seq, ts, 0, tone[0], (size_t)tone_len[0], &c);
    get(f);
    get(f);
    assert(c.concealed == 5 && f.j->playing); // a new word: nothing invented before it
    stop(f);
}

// Their app starts again: other numbers far away, or a little lower.
static void restarts(void)
{
    friend f = start();
    for (int i = 0; i < 50; i++)
        put(f, 5000, i), get(f);
    for (int i = 0; i < 50; i++) {
        put(f, 40000, i);
        assert(get(f) || i < 2);
    }
    for (int i = 0; i < 25; i++) { // 30 numbers back: found out after ten packets, long before they catch up
        put(f, 40020, i);
        const int heard = get(f);
        assert(i < 15 || (heard && loudness() > 2500));
    }
    assert(f.j->waiting <= 3);
    stop(f);
}

// A second of packets at once: the newest 640 ms stay, and the delay is worked off.
static void flood(void)
{
    friend f = start();
    int i = 0;
    while (i < 50)
        put(f, 0, i++);
    assert(c.cut == 50 - VAU_JITTER_SLOTS && f.j->waiting == VAU_JITTER_SLOTS);
    for (int tick = 0; tick < 250; tick++) {
        put(f, 0, i++);
        assert(get(f));
    }
    assert(f.j->waiting <= 3 && !c.holes);
    stop(f);
}

// Apps that send 10 or 60 ms packets, and plain noise: the same limits hold in time, and the
// delay comes down too.
static void other_lengths(void)
{
    const int lengths[] = {480, 2880, FRAME};
    for (int l = 0; l < 3; l++) {
        const int span = lengths[l], ticks = 1200;
        friend f = start();
        OpusEncoder *e = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, NULL);
        assert(e);
        int sent = 0; // packets
        uint8_t bytes[1000];
        int16_t pcm[2880];
        for (int tick = 0; tick < ticks; tick++) {
            for (; (sent + 1) * span <= (tick + 1) * FRAME; sent++) {
                for (int i = 0; i < span; i++)
                    pcm[i] = l == 2 ? (int16_t)(rand() % 12000 - 6000)
                                    : (int16_t)(6000 * sin(2 * M_PI * 200 * (sent * span + i) / 48000));
                const int n = opus_encode(e, pcm, span, bytes, sizeof bytes);
                assert(n > 0);
                vau_jitter_put(f.j, (uint16_t)sent, (uint32_t)(sent * span), 0, bytes, (size_t)n, &c);
            }
            if (tick >= 100 && tick < 115) // our side is stuck for 300 ms: a pile of packets
                continue;
            assert(get(f) || tick < 8);
        }
        assert(!c.holes && !c.lost && !c.concealed && f.j->target == 2);
        assert(f.j->waiting * span + f.j->have < 4 * (l == 1 ? 2880 : FRAME)); // 300 ms are gone
        for (int i = 0; i < 40; i++) // gone without a word: 100 ms are invented at most
            get(f);
        assert(c.concealed == 5 && !get(f));
        opus_encoder_destroy(e);
        stop(f);
    }
}

// Sound invented while waiting and for the gap found afterwards: 100 ms together.
static void late_gap(void)
{
    friend f = start();
    for (int i = 0; i < 50; i++) {
        put(f, 0, i);
        get(f);
    }
    for (int i = 0; i < 20 && c.concealed < 4; i++)
        get(f);
    assert(c.concealed == 4);
    for (int i = 60; i < 90; i++) { // ten are lost
        put(f, 0, i);
        get(f);
    }
    assert(c.lost == 10 && c.concealed + c.repaired == 5);
    stop(f);
}

// Two friends do not touch each other's sound.
static void two_friends(void)
{
    friend a = start(), b = start();
    for (int i = 0; i < 100; i++) {
        put(a, 0, i);
        if (i < 50 || i > 80)
            put(b, 30000, i);
        assert(get(a) || i < 1);
        assert(i < 5 || loudness() > 2500);
        get(b);
    }
    assert(a.j->target == 2);
    stop(a);
    stop(b);
}

// Other packet lengths, broken packets, any order: never too much sound, never out of bounds.
static void nonsense(void)
{
    OpusEncoder *e = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, NULL);
    static int16_t pcm[2 * 5760];
    friend f = start();
    unsigned r = 1;
    const int lengths[] = {120, 480, 960, 1920, 2880, 5760};
    for (int i = 0; i < 20000; i++) {
        r = r * 1103515245u + 12345u;
        uint8_t bytes[1600];
        size_t n = 1 + (r >> 16) % 300;
        if (r >> 8 & 1) {
            for (int k = 0; k < 2 * 960; k++)
                pcm[k] = (int16_t)(k * (int)(r >> 20));
            const int m = opus_encode(e, pcm, lengths[(r >> 12) % 6], bytes, 1500);
            assert(m > 0);
            n = (size_t)m;
        } else {
            for (size_t k = 0; k < n; k++)
                bytes[k] = (uint8_t)(r >> (k % 24));
        }
        vau_jitter_put(f.j, (uint16_t)(i + (int)(r >> 28) - 8), r >> 4 & 1 ? r : (uint32_t)i * FRAME, r >> 27 & 1,
                       bytes, n, &c);
        if (r >> 5 & 3)
            get(f);
        assert(f.j->have >= 0 && f.j->have <= VAU_JITTER_MAX && f.j->waiting >= 0 &&
               f.j->waiting <= VAU_JITTER_SLOTS && f.j->target <= 8);
    }
    vau_jitter_put(f.j, 1, 1, 0, tone[0], 0, &c);
    static const uint8_t big[VAU_JITTER_PACKET + 1];
    vau_jitter_put(f.j, 1, 1, 0, big, sizeof big, &c);
    stop(f);
    opus_encoder_destroy(e);
}

int main(void)
{
    make_tone();
    order();
    loss();
    empty_numbers();
    every_second_empty();
    overflow_with_empty();
    late_ones_keep_the_queue();
    right_side_only();
    empty_after_the_end();
    swapped_start();
    too_late();
    bunches();
    pauses();
    restarts();
    flood();
    other_lengths();
    late_gap();
    two_friends();
    nonsense();
    puts("voice jitter: order, wrap, loss, late, bunches and back, pauses, restarts, flood, 10 and 60 ms packets, noise, late gap, two friends, nonsense passed");
    return 0;
}
