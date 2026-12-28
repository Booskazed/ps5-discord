// SPDX-License-Identifier: AGPL-3.0-or-later
// When which packet arrived, told to Discord's server while a camera is watched (RTCP transport feedback,
// draft-holmer-rmcat-transport-wide-cc-extensions-01). Without it the server takes our line for a slow one and the picture
// gets small. Packets that are to be reported carry a running number of their own (header note 5), voices and pictures in
// one count. Pure: no clock, no lock, no socket.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define ARRIVALS_NOTE 5
#define ARRIVALS_EVERY_US 100000 // ten reports a second at most
#define ARRIVALS_KEPT 1024u      // a power of two
#define ARRIVALS_TOLD 512        // packets in one report at most
#define ARRIVALS_MAX 1180        // bytes one may need; with the 20 that seal it, 1200 on the wire

typedef struct {
    int on;
    int64_t first, next, newest; // where the count began, the first number not reported yet, the newest seen
    int64_t due;
    uint8_t count;        // the reports' own number
    struct { int64_t number, at; } kept[ARRIVALS_KEPT];
    unsigned reports, told, missing; // for the log
} arrivals;

// The running number of an opened RTP packet, -1 without one.
int arrivals_number(const uint8_t *rtp, size_t n);
// It arrived at this time (microseconds of one clock). With `on` at 0 it is a fresh start.
void arrivals_put(arrivals *a, uint16_t number, int64_t at_us);
// The next report, when it is time for one and there is something new. Returns its length, else 0.
size_t arrivals_report(arrivals *a, uint32_t self, uint32_t media, uint8_t *out, size_t cap, int64_t now_us);
