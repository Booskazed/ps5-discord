// SPDX-License-Identifier: AGPL-3.0-or-later
#include "video_rx.h"

#include <string.h>

void video_rx_init(video_rx *r, vrx_codec codec)
{
    memset(r, 0, sizeof *r);
    r->codec = codec;
    r->want_key = 1;
    r->rtt_ms = 80;
    r->reorder_ms = VRX_REORDER_MS;
}

void video_rx_broken(video_rx *r) { r->want_key = 1; }

static vrx_slot *at(video_rx *r, int64_t seq) { return &r->slot[(uint64_t)seq % VRX_SLOTS]; }
static vrx_slot *have(video_rx *r, int64_t seq)
{
    vrx_slot *s = at(r, seq);
    return s->used && s->have && s->seq == seq ? s : NULL;
}

// The next note in a header extension (RFC 8285, one-byte and two-byte form), of the block b[0..n), from *i on. Returns
// its number, 0 at the end. A block that lies is read as far as it goes.
static unsigned next_note(const uint8_t *b, size_t n, unsigned profile, size_t *i, const uint8_t **at, size_t *len)
{
    const int two = (profile & 0xfff0) == 0x1000;
    if (!two && profile != 0xbede)
        return 0;
    while (*i < n && !b[*i]) // padding
        ++*i;
    if (*i >= n)
        return 0;
    const unsigned id = two ? b[*i] : b[*i] >> 4;
    if (two ? *i + 2 > n : !id || id == 15) // number 0 with a length is no padding: the block ends there
        return 0;
    *len = two ? b[*i + 1] : (size_t)(b[*i] & 15) + 1;
    *i += two ? 2 : 1;
    if (*len > n - *i)
        return 0;
    *at = b + *i;
    *i += *len;
    return id;
}

const uint8_t *video_rx_note(const uint8_t *p, size_t n, unsigned wanted, size_t *len)
{
    const size_t x = n ? 12 + 4 * (size_t)(p[0] & 0x0f) : 0;
    if (n < 12 || (p[0] >> 6) != 2 || !(p[0] & 0x10) || n < x + 4)
        return NULL;
    const size_t size = 4 * (size_t)(p[x + 2] << 8 | p[x + 3]);
    if (size > n - x - 4)
        return NULL;
    const uint8_t *at;
    for (size_t i = 0, id; (id = next_note(p + x + 4, size, (unsigned)(p[x] << 8 | p[x + 1]), &i, &at, len));)
        if (id == wanted)
            return at;
    return NULL;
}

int video_rx_put(video_rx *r, const uint8_t *p, size_t n, int rtx, int64_t now)
{
    if (n < 12 || (p[0] >> 6) != 2)
        return 0;
    size_t off = 12 + 4 * (size_t)(p[0] & 0x0f);
    if (p[0] & 0x10) {
        if (n < off + 4)
            return 0;
        off += 4 + 4 * (size_t)(p[off + 2] << 8 | p[off + 3]);
    }
    size_t end = n;
    if (p[0] & 0x20) {
        if (!p[n - 1] || p[n - 1] > n)
            return 0;
        end -= p[n - 1];
    }
    if (off > end)
        return 0;
    uint8_t turn = 0xff;
    uint16_t notes[VRX_NOTES] = {0};
    if (p[0] & 0x10) {
        const size_t x = 12 + 4 * (size_t)(p[0] & 0x0f);
        const uint8_t *b;
        size_t len, k = 0;
        for (size_t i = 0, id; (id = next_note(p + x + 4, off - x - 4, (unsigned)(p[x] << 8 | p[x + 1]), &i, &b, &len));) {
            if (k < VRX_NOTES)
                notes[k++] = (uint16_t)(id << 8 | len);
            if (id == VRX_EXT_TURN && len == 1)
                turn = b[0] & 3; // the other bits say mirrored and which camera
        }
    }
    uint16_t seq16 = (uint16_t)(p[2] << 8 | p[3]);
    const uint32_t ts = (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7];
    if (rtx) { // RFC 4588: the original sequence number, then the original payload
        if (end - off < 2)
            return 1; // padding only, used as a bandwidth probe
        seq16 = (uint16_t)(p[off] << 8 | p[off + 1]);
        off += 2;
    }
    if (end - off > VRX_PAYLOAD)
        return 0;
    if (rtx && !r->started)
        return 1;
    int64_t seq = seq16;
    if (r->started)
        seq = r->newest + (int16_t)(uint16_t)(seq16 - (uint16_t)r->newest);
    if (!r->started || seq >= r->next + (int64_t)VRX_SLOTS) { // first packet, or a jump past the window
        memset(r->slot, 0, sizeof r->slot);
        r->started = 1;
        r->next = r->newest = seq;
        r->want_key = 1;
    } else if (!rtx && seq < r->next && !r->n.frames && r->next - seq <= VRX_EARLY && r->newest - seq < (int64_t)VRX_SLOTS) {
        // The first packet seen was not the first one sent: start further back.
        for (int64_t s = seq; s < r->next; s++) {
            vrx_slot *m = at(r, s);
            m->seq = s, m->used = 1, m->have = 0, m->tries = 0, m->missed_ms = now;
        }
        r->next = seq;
    } else if (seq < r->next) {
        vrx_slot *o = at(r, seq);
        if ((rtx || r->plain_repair) && o->used && o->seq == seq && !o->have && o->tries) { // asked for, and here after we gave it up
            r->n.repaired_late++;
            o->tries = 0; // a second answer does not count
        }
        return 1;
    }
    for (int64_t s = r->newest + 1; s < seq; s++) {
        vrx_slot *m = at(r, s);
        m->seq = s, m->used = 1, m->have = 0, m->tries = 0, m->missed_ms = now;
    }
    vrx_slot *s = at(r, seq);
    if (seq <= r->newest && s->used && s->seq == seq) {
        if (s->have) {
            r->n.twice++;
            return 1;
        }
        const int repaired = rtx || (r->plain_repair && s->tries);
        if (repaired) {
            r->n.repaired++;
            r->repair.seq = (uint16_t)seq;
            r->repair.tries = s->tries;
            r->repair.first_ms = s->tries ? (int)(s->first_asked_ms - s->missed_ms) : -1;
            r->repair.last_ms = s->tries ? (int)(s->asked_ms - s->missed_ms) : -1;
            r->repair.came_ms = (int)(now - s->missed_ms);
        }
        if (!repaired && now - s->missed_ms + 5 > r->reorder_ms) // it was only late
            r->reorder_ms = now - s->missed_ms + 5 < VRX_REORDER_MAX_MS ? (int)(now - s->missed_ms + 5) : VRX_REORDER_MAX_MS;
    }
    if (seq > r->newest)
        r->newest = seq;
    s->seq = seq, s->used = 1, s->have = 1, s->ts = ts, s->marker = p[1] >> 7;
    s->turn = turn;
    memcpy(s->notes, notes, sizeof notes);
    s->len = (uint16_t)(end - off);
    memcpy(s->payload, p + off, end - off);
    r->n.packets++;
    return 1;
}

// Does this packet begin a frame a decoder can start with? (parameter sets first, as every known sender does)
static int key_start(vrx_codec codec, const uint8_t *b, size_t n)
{
    if (n < 3)
        return 0;
    if (codec == VRX_H264) {
        int t = b[0] & 31;
        if (t == 24 && n > 3) // STAP-A
            t = b[3] & 31;
        else if (t == 28)
            t = b[1] & 0x80 ? b[1] & 31 : 0;
        return t == 7;
    }
    if (codec == VRX_H265) {
        int t = (b[0] >> 1) & 63;
        if (t == 48 && n > 4)
            t = (b[4] >> 1) & 63;
        else if (t == 49)
            t = b[2] & 0x80 ? b[2] & 63 : 0;
        return t == 32 || t == 33;
    }
    if (codec == VRX_AV1)
        return (b[0] & 0x08) != 0; // N: a new coded video sequence starts
    size_t h = 1; // VP8 descriptor
    if (b[0] & 0x80) {
        const uint8_t x = b[1];
        h = 2;
        if (x & 0x80)
            h += b[2] & 0x80 ? 2 : 1;
        h += (x & 0x40) != 0;
        h += (x & 0x30) != 0;
    }
    return (b[0] & 0x17) == 0x10 && h < n && !(b[h] & 1);
}

typedef struct {
    uint8_t *b;
    size_t n, cap;
    int bad;
} buf;
static void add(buf *o, const void *p, size_t n)
{
    if (o->bad || o->n + n > o->cap) {
        o->bad = 1;
        return;
    }
    if (n)
        memcpy(o->b + o->n, p, n);
    o->n += n;
}
static void nal(buf *o) { add(o, "\0\0\0\1", 4); }

static void unpack_h26x(buf *o, const uint8_t *b, size_t n, int h265, int *open)
{
    const size_t head = h265 ? 2 : 1;
    if (n < head + 1) {
        o->bad = 1;
        return;
    }
    const int t = h265 ? (b[0] >> 1) & 63 : b[0] & 31;
    if (t == (h265 ? 48 : 24)) { // several small NAL units in one packet
        for (size_t i = head; i < n;) {
            if (i + 2 > n)
                break;
            const size_t len = (size_t)(b[i] << 8 | b[i + 1]);
            i += 2;
            if (!len || i + len > n) {
                o->bad = 1;
                return;
            }
            nal(o);
            add(o, b + i, len);
            i += len;
        }
        *open = 0;
    } else if (t == (h265 ? 49 : 28)) { // a piece of a big one
        const uint8_t fu = b[head];
        if (fu & 0x80) {
            const uint8_t h4 = (uint8_t)((b[0] & 0xe0) | (fu & 31));
            const uint8_t h5[2] = {(uint8_t)((b[0] & 0x81) | (fu & 63) << 1), b[1]};
            nal(o);
            add(o, h265 ? h5 : &h4, head);
            *open = 1;
        } else if (!*open)
            o->bad = 1;
        add(o, b + head + 1, n - head - 1);
        if (fu & 0x40)
            *open = 0;
    } else {
        *open = 0;
        nal(o);
        add(o, b, n);
    }
}

// AV1 and VP8 are here for the lab only: Dcord would not offer them.
static void unpack_vp8(buf *o, const uint8_t *b, size_t n)
{
    size_t h = 1;
    if (n > 2 && (b[0] & 0x80)) {
        const uint8_t x = b[1];
        h = 2;
        if (x & 0x80)
            h += b[2] & 0x80 ? 2 : 1;
        h += (x & 0x40) != 0;
        h += (x & 0x30) != 0;
    }
    if (h > n)
        o->bad = 1;
    else
        add(o, b + h, n - h);
}
static void av1_close(buf *o, size_t *obu)
{
    if (*obu == (size_t)-1)
        return;
    if (o->bad || *obu >= o->n) {
        o->bad = 1;
        return;
    }
    // The OBU came without its size: put it back, as the decoder wants it.
    const size_t head = (o->b[*obu] & 4) ? 2 : 1, len = o->n - *obu;
    if (len < head) {
        o->bad = 1;
        return;
    }
    uint8_t leb[8];
    size_t k = 0, v = len - head;
    do {
        leb[k] = v & 127;
        v >>= 7;
        leb[k] |= v ? 128 : 0;
        k++;
    } while (v);
    if (o->n + k > o->cap) {
        o->bad = 1;
        return;
    }
    memmove(o->b + *obu + head + k, o->b + *obu + head, len - head);
    memcpy(o->b + *obu + head, leb, k);
    o->b[*obu] |= 2;
    o->n += k;
    *obu = (size_t)-1;
}
static void unpack_av1(buf *o, const uint8_t *b, size_t n, size_t *obu)
{
    if (n < 2) {
        o->bad = 1;
        return;
    }
    const uint8_t h = b[0];
    const int w = h >> 4 & 3;
    int i = 0;
    if ((h & 0x80) == 0 && *obu != (size_t)-1)
        o->bad = 1;
    for (size_t p = 1; p < n && !o->bad; i++) {
        size_t len = n - p;
        if (!w || i + 1 < w) {
            size_t v = 0;
            int sh = 0;
            uint8_t c;
            do {
                if (p >= n || sh > 21) {
                    o->bad = 1;
                    return;
                }
                c = b[p++];
                v |= (size_t)(c & 127) << sh;
                sh += 7;
            } while (c & 128);
            len = v;
        }
        if (len > n - p) {
            o->bad = 1;
            return;
        }
        if (i || !(h & 0x80)) {
            av1_close(o, obu);
            *obu = o->n;
        } else if (*obu == (size_t)-1)
            o->bad = 1;
        add(o, b + p, len);
        p += len;
    }
    if (!(h & 0x40))
        av1_close(o, obu);
}

size_t video_rx_get(video_rx *r, uint8_t *out, size_t cap, uint32_t *ts, int *key, int64_t now)
{
    while (r->started && r->next <= r->newest) {
        if (r->want_key) { // skip to the next frame a decoder can start with, but wait for repairs
            int64_t s = r->next;
            for (; s <= r->newest; s++) {
                vrx_slot *x = have(r, s);
                if (!x ? now - at(r, s)->missed_ms < VRX_WAIT_MS : key_start(r->codec, x->payload, x->len))
                    break;
            }
            r->next = s;
            if (s > r->newest || !have(r, s))
                return 0;
        }
        vrx_slot *first = have(r, r->next);
        if (first && !first->len) { // padding between frames
            r->next++;
            continue;
        }
        const int64_t none = INT64_MIN; // -1 is a packet, when the first one seen had number 0
        int64_t s = r->next, last = none, hole = none;
        for (; s <= r->newest; s++) {
            vrx_slot *x = have(r, s);
            if (!x) {
                hole = s;
                break;
            }
            if (x->len && x->ts != first->ts) {
                last = s - 1;
                break;
            }
            if (x->marker) {
                last = s;
                break;
            }
        }
        if (last == none) {
            if (hole == none || now - at(r, hole)->missed_ms < VRX_WAIT_MS)
                return 0;
            r->n.given_up++;
            r->want_key = 1;
            r->next = hole + 1;
            continue;
        }
        buf o = {out, 0, cap, 0};
        int open = 0;
        size_t obu = (size_t)-1;
        const int starts = key_start(r->codec, first->payload, first->len);
        if (r->codec == VRX_AV1)
            add(&o, "\x12\0", 2);
        const vrx_slot *tail = first; // the last packet with something in it: the turn is said there
        for (s = r->next; s <= last; s++) {
            vrx_slot *x = have(r, s);
            if (!x->len)
                continue;
            tail = x;
            if (r->codec == VRX_VP8)
                unpack_vp8(&o, x->payload, x->len);
            else if (r->codec == VRX_AV1)
                unpack_av1(&o, x->payload, x->len, &obu);
            else
                unpack_h26x(&o, x->payload, x->len, r->codec == VRX_H265, &open);
        }
        r->last_packets = (int)(last + 1 - r->next);
        r->next = last + 1;
        if (o.bad || open || obu != (size_t)-1) {
            r->n.bad_frames++;
            r->want_key = 1;
            continue;
        }
        r->want_key = 0;
        r->n.frames++;
        r->n.keyframes += starts != 0;
        // Senders say it on every keyframe and every frame while it is not 0: a silent keyframe is upright.
        if (tail->turn != 0xff)
            r->turn = tail->turn;
        else if (starts)
            r->turn = 0;
        memcpy(r->notes, tail->notes, sizeof r->notes);
        *ts = first->ts;
        *key = starts;
        return o.n;
    }
    return 0;
}

size_t video_rx_nacks(video_rx *r, uint16_t *out, size_t cap, int64_t now)
{
    size_t n = 0;
    const int again = r->rtt_ms + 10 > 40 ? r->rtt_ms + 10 : 40;
    for (int64_t s = r->next; r->started && s <= r->newest && n < cap; s++) {
        vrx_slot *x = at(r, s);
        if (x->have || now - x->missed_ms < r->reorder_ms || x->tries >= VRX_NACK_TRIES ||
            (x->tries && now - x->asked_ms < (x->tries < VRX_QUICK_TRIES ? VRX_QUICK_MS : again)))
            continue;
        if (!x->tries++)
            x->first_asked_ms = now;
        x->asked_ms = now;
        out[n++] = (uint16_t)s;
    }
    r->n.asked += (unsigned)n;
    return n;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v; }

size_t video_rx_rtcp(uint8_t *out, size_t cap, uint32_t self, uint32_t media, const uint16_t *seqs, size_t n, int pli)
{
    if (cap < 8 + 12 + 4 * n + 12)
        return 0;
    size_t at_ = 8;
    memcpy(out, "\x80\xc9\0\1", 4); // RR without blocks: RTCP must start with a report
    put32(out + 4, self);
    if (n) {
        uint8_t *p = out + at_;
        size_t words = 0;
        for (size_t i = 0; i < n; words++) {
            const uint16_t pid = seqs[i++];
            uint16_t blp = 0;
            for (; i < n && (uint16_t)(seqs[i] - pid - 1) < 16; i++)
                blp |= (uint16_t)(1u << (uint16_t)(seqs[i] - pid - 1));
            uint8_t *f = p + 12 + 4 * words;
            f[0] = pid >> 8, f[1] = (uint8_t)pid, f[2] = blp >> 8, f[3] = (uint8_t)blp;
        }
        p[0] = 0x81, p[1] = 205, p[2] = (uint8_t)((2 + words) >> 8), p[3] = (uint8_t)(2 + words);
        put32(p + 4, self), put32(p + 8, media);
        at_ += 12 + 4 * words;
    }
    if (pli) {
        uint8_t *p = out + at_;
        memcpy(p, "\x81\xce\0\2", 4);
        put32(p + 4, self), put32(p + 8, media);
        at_ += 12;
    }
    return at_;
}

void video_in_init(video_in *v, vrx_codec codec, int64_t now)
{
    video_rx_init(&v->rx, codec);
    v->ssrc = 0;
    v->first_seq = -1;
    v->last_expected = v->last_got = 0;
    v->seen_ms = now;
    v->next_pli = v->next_report = 0;
    v->pli_wait = VIN_KEY_ASK_MS;
    v->plis = 0;
}

int video_in_put(video_in *v, uint32_t ssrc, const uint8_t *rtp, size_t n, int rtx, int64_t now)
{
    if (v->ssrc != ssrc) { // the first packet, or the sender began anew
        const vrx_counts old = v->rx.n;
        video_rx_init(&v->rx, v->rx.codec);
        v->rx.n = old;
        v->rx.n.frames = 0; // lets the first packets come in any order again
        v->ssrc = ssrc;
        v->first_seq = -1;
    }
    const unsigned repaired = v->rx.n.repaired;
    if (video_rx_put(&v->rx, rtp, n, rtx, now) && v->first_seq < 0 && v->rx.started) {
        v->first_seq = v->rx.newest;
        v->last_expected = v->last_got = 0;
        v->rx.n.packets = 1;
    }
    return v->rx.n.repaired != repaired;
}

void video_in_good(video_in *v, int64_t now)
{
    v->seen_ms = now;
    v->pli_wait = VIN_KEY_ASK_MS;
}

size_t video_in_ask(video_in *v, uint32_t self, uint8_t *out, size_t cap, int64_t now)
{
    if (!v->rx.want_key && now - v->seen_ms > VIN_STALL_MS)
        video_rx_broken(&v->rx);
    if (!v->ssrc)
        return 0;
    uint16_t seqs[128];
    uint8_t ask[1200];
    const size_t missing = video_rx_nacks(&v->rx, seqs, 128, now);
    const int pli = v->rx.want_key && now >= v->next_pli;
    const int report = now >= v->next_report;
    size_t m = 0;
    if (pli) {
        v->next_pli = now + v->pli_wait;
        v->pli_wait = v->pli_wait * 2 > VIN_KEY_ASK_MAX_MS ? VIN_KEY_ASK_MAX_MS : v->pli_wait * 2;
        v->plis++;
    }
    if (report)
        v->next_report = now + VIN_REPORT_MS;
    if (!missing && !pli && !report)
        return 0;
    if (report && v->first_seq >= 0 && cap >= 32) { // RFC 3550: a receiver report with one block
        const int64_t expected = v->rx.newest - v->first_seq + 1, got = v->rx.n.packets;
        const int64_t e = expected - v->last_expected, g = got - v->last_got;
        const int64_t lost = expected > got ? expected - got : 0, part = e > 0 && e > g ? (e - g) * 256 / e : 0;
        v->last_expected = expected, v->last_got = got;
        const uint32_t w[8] = {0x81c90007, self, v->ssrc,
                               (uint32_t)(part > 255 ? 255 : part) << 24 | (uint32_t)(lost > 0x7fffff ? 0x7fffff : lost),
                               (uint32_t)v->rx.newest, 0, 0, 0};
        for (int i = 0; i < 8; i++, m += 4)
            put32(out + m, w[i]);
    }
    const size_t k = video_rx_rtcp(ask, sizeof ask, self, v->ssrc, seqs, missing, pli);
    const size_t skip = m ? 8 : 0; // its own empty report, when there is a real one
    if (k > skip && m + k - skip <= cap) {
        memcpy(out + m, ask + skip, k - skip);
        m += k - skip;
    }
    return m;
}
