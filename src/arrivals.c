// SPDX-License-Identifier: AGPL-3.0-or-later
#include "arrivals.h"
#include "video_rx.h"

int arrivals_number(const uint8_t *p, size_t n)
{
    size_t len;
    const uint8_t *b = video_rx_note(p, n, ARRIVALS_NOTE, &len);
    return b && len == 2 ? b[0] << 8 | b[1] : -1;
}

void arrivals_put(arrivals *a, uint16_t number, int64_t at)
{
    int64_t k = a->newest + (int16_t)(uint16_t)(number - (uint16_t)a->newest);
    if (a->on && a->kept[(uint64_t)k % ARRIVALS_KEPT].number == k)
        return; // twice: the first time counts
    if (!a->on || k > a->newest + ARRIVALS_TOLD || k <= a->newest - ARRIVALS_TOLD) { // a leap: another count, not that many lost ones
        a->on = 1;
        k = a->first = a->next = a->newest = 0x10000 + number;
        for (unsigned i = 0; i < ARRIVALS_KEPT; i++)
            a->kept[i].number = -1;
    }
    if (k < a->first)
        return; // from before the start: what lies between is not known, so nothing is said about it
    a->kept[(uint64_t)k % ARRIVALS_KEPT].number = k;
    a->kept[(uint64_t)k % ARRIVALS_KEPT].at = at;
    if (k > a->newest)
        a->newest = k;
    if (k < a->next) // reported as missing, and here after all: told again from there
        a->next = k;
    if (a->newest - a->next >= (int64_t)ARRIVALS_KEPT) // nobody asked for a report for long
        a->next = a->newest - ARRIVALS_KEPT + 1;
}

static size_t put(uint8_t *out, size_t at, uint32_t v, int bytes)
{
    while (bytes--)
        out[at++] = (uint8_t)(v >> 8 * bytes);
    return at;
}

size_t arrivals_report(arrivals *a, uint32_t self, uint32_t media, uint8_t *out, size_t cap, int64_t now)
{
    if (!a->on || now < a->due || cap < 64 || a->newest < a->next)
        return 0;
    const int64_t last = a->newest < a->next + ARRIVALS_TOLD ? a->newest : a->next + ARRIVALS_TOLD - 1;
    // Two bits for each packet: 0 missing, 1 a step of one byte, 2 one of two (also backwards), in quarters of a millisecond.
    uint8_t kind[ARRIVALS_TOLD], steps[2 * ARRIVALS_TOLD];
    size_t n = 0, m = 0;
    unsigned missing = 0;
    int64_t start = -1, at = 0; // of the first that is there, in steps of 64 ms
    for (int64_t k = a->next; k <= last; k++, n++) {
        const int here = a->kept[(uint64_t)k % ARRIVALS_KEPT].number == k;
        int64_t step = 0;
        if (here) {
            const int64_t t = a->kept[(uint64_t)k % ARRIVALS_KEPT].at;
            if (start < 0)
                start = t / 64000, at = start * 64000;
            step = (t - at + (t >= at ? 125 : -125)) / 250;
            if (step < INT16_MIN || step > INT16_MAX)
                break; // seconds apart: a report of its own
        }
        if (20 + 2 * (n / 7 + 1) + m + 2 + 3 > cap)
            break;
        kind[n] = !here ? 0 : step >= 0 && step <= 255 ? 1 : 2;
        if (here)
            m = put(steps, m, (uint32_t)step, kind[n]);
        else
            missing++;
        at += step * 250;
    }
    if (start < 0) { // only missing ones fit: passed over, not told
        a->next += (int64_t)n;
        return 0;
    }
    size_t o = put(out, 0, 0x8fcd0000, 4);
    o = put(out, o, self, 4);
    o = put(out, o, media, 4);
    o = put(out, o, (uint16_t)a->next, 2);
    o = put(out, o, (uint32_t)n, 2);
    o = put(out, o, (uint32_t)(start & 0xffffff), 3);
    o = put(out, o, a->count++, 1);
    for (size_t i = 0; i < n; i += 7) {
        uint32_t chunk = 3; // two bits each, seven in one
        for (size_t k = i; k < i + 7; k++)
            chunk = chunk << 2 | (k < n ? kind[k] : 0);
        o = put(out, o, chunk, 2);
    }
    for (size_t i = 0; i < m; i++)
        out[o++] = steps[i];
    const size_t pad = -o & 3;
    for (size_t i = pad; i; i--)
        out[o++] = i == 1 ? (uint8_t)pad : 0;
    if (pad)
        out[0] |= 0x20;
    put(out, 2, (uint32_t)(o / 4 - 1), 2);
    a->next += (int64_t)n;
    a->due = now + ARRIVALS_EVERY_US;
    a->reports++, a->told += (unsigned)n, a->missing += missing;
    return o;
}
