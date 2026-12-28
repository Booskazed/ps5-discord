// SPDX-License-Identifier: AGPL-3.0-or-later
// ITU-T H.264 7.3.2.1.1 (sequence parameter set) and E.1.1 (its display part). libwebrtc does the same on arrival.
#include "h264_order.h"

#include <string.h>

typedef struct {
    const uint8_t *b;
    size_t bits, at;
    int bad;
} rd;
static uint32_t u(rd *r, int n)
{
    uint32_t v = 0;
    for (; n; n--, r->at++) {
        if (r->at >= r->bits)
            return r->bad = 1, 0;
        v = v << 1 | (r->b[r->at / 8] >> (7 - r->at % 8) & 1);
    }
    return v;
}
static uint32_t ue(rd *r)
{
    int zeros = 0;
    while (!r->bad && !u(r, 1))
        if (++zeros > 31)
            r->bad = 1;
    return r->bad ? 0 : (uint32_t)(((uint64_t)1 << zeros) - 1 + u(r, zeros));
}
static int32_t se(rd *r)
{
    const uint32_t v = ue(r);
    if (v > 1u << 20) // no real one is; keeps the sums below in range
        return r->bad = 1, 0;
    return v & 1 ? (int32_t)(v / 2 + 1) : -(int32_t)(v / 2);
}

typedef struct {
    uint8_t b[256];
    size_t at;
    int bad;
} wr;
static void put(wr *w, uint32_t v, int n)
{
    while (n--) {
        if (w->at >= 8 * sizeof w->b) {
            w->bad = 1;
            return;
        }
        w->b[w->at / 8] |= (uint8_t)((v >> n & 1) << (7 - w->at % 8));
        w->at++;
    }
}
static void put_ue(wr *w, uint32_t v)
{
    int len = 0;
    while ((v + 1) >> (len + 1))
        len++;
    put(w, 0, len);
    put(w, v + 1, len + 1);
}

static size_t unescape(const uint8_t *p, size_t n, uint8_t *out, size_t cap)
{
    size_t m = 0;
    for (size_t i = 0; i < n && m < cap; i++)
        if (!(i >= 2 && p[i] == 3 && !p[i - 1] && !p[i - 2]))
            out[m++] = p[i];
    return m;
}

static void hrd(rd *r)
{
    const uint32_t n = ue(r);
    u(r, 8);
    if (n > 31)
        r->bad = 1;
    for (uint32_t i = 0; i <= n && !r->bad; i++)
        ue(r), ue(r), u(r, 1);
    u(r, 20);
}

// The NAL unit without its start code. 0: leave it as it is.
// size: width and height as they are to be seen (4:2:0, which is all a call sends); 0 when it cannot be read.
static size_t sps(const uint8_t *nal, size_t n, uint8_t *out, size_t cap, uint32_t size[2])
{
    uint8_t raw[200];
    if (n < 5 || n > sizeof raw)
        return 0;
    rd r = {raw, 8 * unescape(nal, n, raw, sizeof raw), 8, 0};
    const uint32_t profile = u(&r, 8);
    u(&r, 16);
    ue(&r);
    static const uint8_t high[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
    if (memchr(high, (int)profile, sizeof high)) {
        const uint32_t chroma = ue(&r);
        if (chroma == 3)
            u(&r, 1);
        ue(&r), ue(&r), u(&r, 1);
        if (u(&r, 1))
            for (int i = 0; i < (chroma == 3 ? 12 : 8) && !r.bad; i++)
                if (u(&r, 1))
                    for (int j = 0, last = 8, next = 8; j < (i < 6 ? 16 : 64); j++) {
                        if (next)
                            next = (last + se(&r) + 256) % 256;
                        last = next ? next : last;
                    }
    }
    ue(&r);
    const uint32_t order = ue(&r);
    if (!order) {
        ue(&r);
    } else if (order == 1) {
        u(&r, 1), se(&r), se(&r);
        for (uint32_t i = ue(&r); i && !r.bad; i--)
            se(&r);
    }
    const uint32_t refs = ue(&r);
    u(&r, 1);
    const uint32_t wide = ue(&r), high_ = ue(&r), frames = u(&r, 1);
    if (!frames)
        u(&r, 1);
    u(&r, 1);
    uint32_t cut[4] = {0}; // left, right, top, bottom, in steps of two points
    if (u(&r, 1))
        for (int i = 0; i < 4; i++)
            cut[i] = ue(&r);
    if (!r.bad && wide < 1024 && high_ < 1024 && cut[0] < 512 && cut[1] < 512 && cut[2] < 512 && cut[3] < 512) {
        const uint32_t w = 16 * (wide + 1), h = 16 * (high_ + 1) * (2 - frames), x = 2 * (cut[0] + cut[1]), y = 2 * (cut[2] + cut[3]) * (2 - frames);
        if (x < w && y < h)
            size[0] = w - x, size[1] = h - y;
    }
    size_t keep = r.at; // copied as it is
    const int shown = (int)u(&r, 1);
    int says = 0;
    uint32_t v[4] = {2, 1, 16, 16}; // bytes, bits, and the two vector lengths: what holds when nothing is said
    int beyond = 1;
    if (shown) {
        if (u(&r, 1) && u(&r, 8) == 255)
            u(&r, 32);
        if (u(&r, 1))
            u(&r, 1);
        if (u(&r, 1) && (u(&r, 4), u(&r, 1)))
            u(&r, 24);
        if (u(&r, 1))
            ue(&r), ue(&r);
        if (u(&r, 1))
            u(&r, 32), u(&r, 32), u(&r, 1);
        const int a = (int)u(&r, 1);
        if (a)
            hrd(&r);
        const int b = (int)u(&r, 1);
        if (b)
            hrd(&r);
        if (a || b)
            u(&r, 1);
        u(&r, 1);
        keep = r.at;
        if ((says = (int)u(&r, 1))) {
            beyond = (int)u(&r, 1);
            for (int i = 0; i < 4; i++)
                if ((v[i] = ue(&r)) > 0xffff)
                    r.bad = 1;
            const uint32_t reorder = ue(&r), hold = ue(&r);
            if (!reorder && hold <= refs)
                return 0;
        }
    }
    if (r.bad || refs > 16)
        return 0;
    wr w = {{0}, 0, 0};
    if (keep > 8 * (sizeof w.b - 32))
        return 0;
    for (size_t i = 0; i < keep; i++)
        put(&w, raw[i / 8] >> (7 - i % 8) & 1, 1);
    if (!shown)
        put(&w, 1, 1), put(&w, 0, 8); // the display part: nothing in it but the promise
    put(&w, 1, 1), put(&w, (uint32_t)beyond, 1);
    for (int i = 0; i < 4; i++)
        put_ue(&w, v[i]);
    put_ue(&w, 0), put_ue(&w, refs);
    put(&w, 1, 1);
    size_t m = 0, zeros = 0;
    for (size_t i = 0; i < (w.at + 7) / 8; i++) {
        if (m + 2 > cap)
            return 0;
        if (zeros == 2 && w.b[i] <= 3)
            out[m++] = 3, zeros = 0;
        out[m++] = w.b[i];
        zeros = w.b[i] ? 0 : zeros + 1;
    }
    return w.bad ? 0 : m;
}

int h264_shown_size(const uint8_t *nal, size_t n, uint32_t size[2])
{
    uint8_t none[1];
    size[0] = size[1] = 0;
    sps(nal, n, none, 0, size);
    return size[0] != 0;
}

size_t h264_in_order(const uint8_t *au, size_t n, uint8_t *out, size_t cap, int *mixed)
{
    size_t m = 0, from = 0; // copied up to here
    int changed = 0;
    for (size_t i = 0; i + 4 < n;) {
        if (au[i] || au[i + 1] || au[i + 2] != 1) {
            i++;
            continue;
        }
        const size_t s = i + 3;
        const int type = au[s] & 31;
        if (type == 1 || type == 5) {
            uint8_t raw[12];
            rd r = {raw, 8 * unescape(au + s + 1, n - s - 1 < 16 ? n - s - 1 : 16, raw, sizeof raw), 0, 0};
            ue(&r);
            if (ue(&r) % 5 == 1 && !r.bad)
                *mixed = 1;
        }
        size_t e = s;
        while (e < n && !(e + 3 <= n && !au[e] && !au[e + 1] && au[e + 2] <= 1))
            e++;
        if (type == 7) {
            if (m + (s - from) > cap)
                return 0;
            memcpy(out + m, au + from, s - from);
            uint32_t size[2];
            const size_t k = sps(au + s, e - s, out + m + (s - from), cap - m - (s - from), size);
            if (k)
                m += s - from + k, from = e, changed = 1;
        }
        i = e;
    }
    if (!changed || *mixed || m + (n - from) > cap)
        return 0;
    memcpy(out + m, au + from, n - from);
    return m + n - from;
}
