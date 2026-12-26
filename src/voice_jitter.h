// SPDX-License-Identifier: AGPL-3.0-or-later
// One friend's incoming voice: puts packets in order, repairs or conceals lost ones, and holds
// just enough sound to bridge late ones. Holds more on a bad line and gives it back when the
// line is quiet again, by playing slightly faster. No locks, no clock: one get per 20 ms tick.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <opus.h>

#define VAU_JITTER_SLOTS 32   // packets kept, 640 ms
#define VAU_JITTER_PACKET 1500
#define VAU_JITTER_MAX 2880   // samples in the longest packet we take (60 ms)

typedef struct {
    unsigned lost;      // packets that were not there when their place came
    unsigned late;      // those of them that came afterwards
    unsigned empty;     // numbers without any sound, no loss
    unsigned twice;     // packets sent twice
    unsigned copies;    // packets that carry a copy of the one before
    unsigned cut;       // packets dropped because the buffer was full
    unsigned holes;     // words broken by silence
    unsigned repaired;  // lost packets rebuilt from the copy in the next one
    unsigned concealed; // 20 ms pieces invented by the decoder
    unsigned faster;    // samples left out to catch up
    unsigned queue_max; // most packets waiting
    unsigned target_max;
} vau_jitter_counts;

typedef struct {
    struct {
        int used, silence;
        int span; // samples
        uint16_t seq, len;
        uint32_t ts;
        uint8_t opus[VAU_JITTER_PACKET];
    } slot[VAU_JITTER_SLOTS];
    int waiting;        // used slots
    int started;        // next is known
    int playing, ended; // ended: the last packet played was the silence that closes a word
    int closing;        // so is the newest one
    uint16_t next, newest;
    uint32_t next_ts;
    uint32_t done;      // bit n: packet next - 1 - n really was played
    int restart;        // the decoder still knows another stream
    int stale;          // old numbers in a row: their app started again
    int held;           // ticks a new word has waited for its start
    int dry;            // ticks without a packet or sound left
    int invented;       // samples concealed since the last packet we played
    int target;         // packets to hold
    int low, high, window; // fewest and most waiting in the last 10 s of speech: what the line needs
    int recent[8], recent_at; // packets waiting at the last ticks
    int since_faster;   // samples since we last caught up
    int have;           // samples ready in pcm
    int16_t pcm[2 * (VAU_JITTER_MAX + 960)];
} vau_jitter;

// Zeroed memory is a valid, empty buffer. put returns 0 for a packet it cannot use.
int vau_jitter_put(vau_jitter *j, uint16_t seq, uint32_t ts, int silence, const uint8_t *opus, size_t n,
                    vau_jitter_counts *c);
// The next 20 ms, 960 stereo samples at 48 kHz. 0 when this friend is silent.
int vau_jitter_get(vau_jitter *j, OpusDecoder *dec, int16_t *stereo, vau_jitter_counts *c);
