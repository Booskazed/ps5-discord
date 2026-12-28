// SPDX-License-Identifier: AGPL-3.0-or-later
// h264_order.h with real headers: x264's with its display part taken out (as an iPhone seems to send it), one with a timing part,
// and Chromium's, which says all that is needed already. The expected bytes were read back with ffmpeg's trace_headers.
#include "../src/h264_order.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S(x) (const uint8_t *)x, sizeof x - 1
static const struct { const char *name; const uint8_t *in; size_t n; const uint8_t *out; size_t m; uint32_t wide; } sets[] = {
    {"baseline, no display part", S("\x67\x42\xc0\x1f\xd9\x00\x50\x05\xb9"),
        S("\x67\x42\xc0\x1f\xd9\x00\x50\x05\xba\x01\xb4\x11\x08\xc9"), 1280},
    {"high, no display part", S("\x67\x64\x00\x1f\xac\xb2\x00\xa0\x0b\x72"),
        S("\x67\x64\x00\x1f\xac\xb2\x00\xa0\x0b\x74\x03\x68\x22\x11\x92"), 1280},
    {"timing part, two pictures late", S("\x67\x64\x00\x1e\xac\xd9\x40\xa0\x2f\xf9\x70\x16\xa0\x20\x40\x48\x00\x00\x03\x00\x08\x00\x00\x03\x01\xe3\x13\x00\x07\xa1\x20\x00\xf4\x27\x26\x18\x03\xc5\x8b\x65\x80"),
        S("\x67\x64\x00\x1e\xac\xd9\x40\xa0\x2f\xf9\x70\x16\xa0\x20\x40\x48\x00\x00\x03\x00\x08\x00\x00\x03\x01\xe3\x13\x00\x07\xa1\x20\x00\xf4\x27\x26\x18\x03\xc5\x8b\x96"), 640},
    {"Chromium, 960x540", S("\x67\x42\xc0\x20\x8c\x68\x0f\x01\x17\xee\x6a\x0c\x0c\x0c\x0f\x08\x84\x6a\x00"), NULL, 0, 960},
};

int main(void)
{
    static const uint8_t code[] = {0, 0, 0, 1}, rest[] = {0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80, 0, 0, 0, 1, 0x65, 0xb8, 1, 2, 3},
                         b_slice[] = {0, 0, 0, 1, 0x41, 0xc0, 1, 2, 3, 4, 0, 0, 0, 1, 0x41, 0x9e, 1, 2, 3, 4}; // behind a P slice
    uint8_t in[300], out[400], spare[400];
    for (size_t i = 0; i < sizeof sets / sizeof *sets; i++) {
        memcpy(in, code, 4), memcpy(in + 4, sets[i].in, sets[i].n), memcpy(in + 4 + sets[i].n, rest, sizeof rest);
        const size_t n = 4 + sets[i].n + sizeof rest;
        int mixed = 0;
        const size_t m = h264_in_order(in, n, out, sizeof out, &mixed);
        assert(!mixed && m == (sets[i].out ? 4 + sets[i].m + sizeof rest : 0));
        uint32_t size[2];
        assert(h264_shown_size(sets[i].in, sets[i].n, size) && size[0] == sets[i].wide && size[1] == size[0] * 9 / 16);
        if (!m)
            continue;
        assert(!memcmp(out, code, 4) && !memcmp(out + 4, sets[i].out, sets[i].m) && !memcmp(out + 4 + sets[i].m, rest, sizeof rest));
        assert(!h264_in_order(out, m, spare, sizeof spare, &mixed)); // said once is enough
        assert(!h264_in_order(in, n, spare, m - 1, &mixed));
        assert(!h264_in_order(b_slice, sizeof b_slice, out, sizeof out, &mixed) && mixed);
        assert(!h264_in_order(in, n, out, sizeof out, &mixed)); // this one does send pictures out of order
    }
    for (int i = 0; i < 300000; i++) { // damaged ones: it ends, and stays inside
        const size_t k = 5 + (size_t)rand() % 60, set = (size_t)rand() % (sizeof sets / sizeof *sets);
        uint8_t *a = malloc(k), *b = malloc(k + H264_ORDER_MORE);
        for (size_t j = 0; j < k; j++)
            a[j] = j < 4 ? code[j] : j - 4 < sets[set].n && rand() % 10 ? sets[set].in[j - 4] : (uint8_t)rand();
        int mixed = 0;
        assert(h264_in_order(a, k, b, k + H264_ORDER_MORE, &mixed) <= k + H264_ORDER_MORE);
        free(a), free(b);
    }
    puts("PASS: H.264 headers say that pictures come in order");
    return 0;
}
