// SPDX-License-Identifier: AGPL-3.0-or-later
// src/arrivals.c: every report is read back with a reader of its own and compared with what arrived.
#include "../src/arrivals.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned be(const uint8_t *p, int n) { unsigned v = 0; while (n--) v = v << 8 | *p++; return v; }

static struct { unsigned first, count, number; int64_t at[2 * ARRIVALS_TOLD]; } got; // at: -1 missing, else microseconds
static void read_back(const uint8_t *p, size_t n)
{
    assert(n % 4 == 0 && n <= ARRIVALS_MAX && n >= 20 && (p[0] & 0xdf) == 0x8f && p[1] == 205 && be(p + 2, 2) == n / 4 - 1);
    assert(be(p + 4, 4) == 42 && be(p + 8, 4) == 555);
    const size_t end = n - (p[0] & 0x20 ? p[n - 1] : 0);
    got.first = be(p + 12, 2), got.count = be(p + 14, 2), got.number = p[19];
    int64_t t = (int64_t)be(p + 16, 3) * 64000;
    size_t at = 20 + 2 * ((got.count + 6) / 7);
    assert(got.count && got.count <= ARRIVALS_TOLD && at <= end);
    for (unsigned i = 0; i < got.count; i++) {
        const unsigned chunk = be(p + 20 + 2 * (i / 7), 2), kind = chunk >> (12 - 2 * (i % 7)) & 3;
        assert(chunk >> 14 == 3 && kind < 3);
        got.at[i] = -1;
        if (!kind) continue;
        t += 250 * (kind == 1 ? (int)p[at] : (int16_t)be(p + at, 2));
        at += kind;
        got.at[i] = t;
    }
    assert(at == end && n - end < 4);
}

static size_t report(arrivals *a, int64_t now)
{
    uint8_t out[ARRIVALS_MAX];
    const size_t n = arrivals_report(a, 42, 555, out, sizeof out, now);
    if (n) read_back(out, n);
    return n;
}
static int near(int64_t a, int64_t b) { return llabs(a - b) <= 125; } // the steps are 250 us, and the rest never adds up

int main(void)
{
    static arrivals a;
    // Nothing came, nothing is said; after a report the next one waits.
    assert(!report(&a, 1000000));
    arrivals_put(&a, 65534, 1000000), arrivals_put(&a, 65535, 1000100), arrivals_put(&a, 1, 1090333); // 0 is missing, over the end of the count
    assert(report(&a, 1100000) && got.first == 65534 && got.count == 4 && got.number == 0);
    assert(near(got.at[0], 1000000) && near(got.at[1], 1000100) && got.at[2] == -1 && near(got.at[3], 1090333));
    assert(!report(&a, 1300000)); // nothing new
    arrivals_put(&a, 2, 1300000);
    assert(report(&a, 1300000) && got.first == 2 && got.count == 1 && got.number == 1);
    arrivals_put(&a, 3, 1300500);
    assert(!report(&a, 1300000 + ARRIVALS_EVERY_US - 1) && report(&a, 1300000 + ARRIVALS_EVERY_US) && got.first == 3);
    // The missing one comes after all: told again from there, with its own late time. Twice the same: the first time counts.
    arrivals_put(&a, 0, 1410000), arrivals_put(&a, 3, 1999999);
    assert(report(&a, 1600000) && got.first == 0 && got.count == 4 && near(got.at[0], 1410000) && near(got.at[1], 1090333) && near(got.at[3], 1300500));
    // Out of order within one report: backwards in time is told as it was.
    arrivals_put(&a, 5, 1700000), arrivals_put(&a, 4, 1712000);
    assert(report(&a, 1800000) && got.first == 4 && got.count == 2 && near(got.at[0], 1712000) && near(got.at[1], 1700000));
    // More than nine seconds apart: two reports, and nothing in between is made up.
    arrivals_put(&a, 6, 2000000), arrivals_put(&a, 7, 12000000);
    assert(report(&a, 12100000) && got.first == 6 && got.count == 1 && near(got.at[0], 2000000));
    assert(report(&a, 12300000) && got.first == 7 && got.count == 1 && near(got.at[0], 12000000));
    // A leap is another count, forwards and backwards.
    arrivals_put(&a, 9000, 13000000);
    assert(report(&a, 13000000) && got.first == 9000 && got.count == 1);
    arrivals_put(&a, 100, 14000000);
    assert(report(&a, 14000000) && got.first == 100 && got.count == 1);
    // A copy of an old one, 512 behind the newest: nothing starts anew, and its first time stays.
    for (int i = 101; i <= 612; i++) arrivals_put(&a, (uint16_t)i, 14000000 + i);
    arrivals_put(&a, 100, 19000000);
    assert(report(&a, 14100000) && got.first == 101 && got.count == ARRIVALS_TOLD && near(got.at[0], 14000101));
    // Begun anew behind one without a time: a late one from before is not told, nor is that one called missing.
    a.on = 0;
    arrivals_put(&a, 900, 15000000), arrivals_put(&a, 898, 15000100);
    assert(report(&a, 15000000) && got.first == 900 && got.count == 1);
    // The header note itself, one-byte form, and packets without it or cut short.
    const uint8_t rtp[] = {0x90, 101, 0, 1, 0, 0, 0, 0, 0, 0, 2, 43, 0xbe, 0xde, 0, 2, 0x40, 1, 0x51, 0xab, 0xcd, 0, 0, 0, 0x41};
    // Number 0 with a length is no padding (RFC 8285, 4.1.2): what follows it is not read as a note.
    const uint8_t lies[] = {0x90, 101, 0, 1, 0, 0, 0, 0, 0, 0, 2, 43, 0xbe, 0xde, 0, 1, 0x01, 0x51, 0xab, 0xcd, 0x41};
    assert(arrivals_number(lies, sizeof lies) == -1);
    assert(arrivals_number(rtp, sizeof rtp) == 0xabcd && arrivals_number(rtp, 23) == -1 && arrivals_number(rtp, 12) == -1 && arrivals_number(rtp, 0) == -1);

    // Chance: losses, bursts, order mixed up, 300 000 packets. Every packet is told once, at its time, or missing.
    srand(7);
    memset(&a, 0, sizeof a);
    static int64_t came[1 << 16], told[1 << 16];
    unsigned number = 65000, reports = 0;
    int64_t now = 5000000;
    for (int i = 0; i < 65536; i++) came[i] = told[i] = -1;
    for (int i = 0; i < 60000; i++) {
        const int burst = rand() % 12;
        unsigned order[12];
        for (int k = 0; k < burst; k++) order[k] = number++ & 0xffff;
        for (int k = 0; k + 1 < burst; k++)
            if (!(rand() % 10)) { const unsigned o = order[k]; order[k] = order[k + 1], order[k + 1] = o; }
        for (int k = 0; k < burst; k++) {
            came[order[k]] = -1;
            if (rand() % 50) arrivals_put(&a, (uint16_t)order[k], came[order[k]] = now + rand() % 20000);
        }
        now += 20000;
        const int64_t before = a.next;
        if (report(&a, now)) {
            reports++;
            assert(a.next - before == got.count);
            for (unsigned k = 0; k < got.count; k++) {
                const unsigned w = (got.first + k) & 0xffff;
                assert(came[w] < 0 ? got.at[k] == -1 : llabs((got.at[k] - came[w]) % (64000LL << 24)) <= 125);
            }
        }
    }
    assert(reports > 11000 && a.missing > 5000);
    puts("arrivals ok");
    return 0;
}
