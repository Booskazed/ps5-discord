// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef VOICE_RELAY_H
#define VOICE_RELAY_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define VOICE_RELAY_MAX 4096
/* Incremental, bounded framing; unknown types still consume their whole payload. */
typedef struct {
    uint8_t header[4], payload[VOICE_RELAY_MAX];
    unsigned used, length;
} voice_relay_parser;
typedef int (*voice_relay_frame)(void *, uint8_t, uint8_t, const uint8_t *, unsigned);
static inline int voice_relay_feed(voice_relay_parser *p, const uint8_t *bytes, size_t n,
                                   voice_relay_frame frame, void *context)
{
    while (n) {
        unsigned target = p->used < 4 ? 4 : 4 + p->length;
        size_t take = target - p->used;
        if (take > n) take = n;
        if (p->used < 4) memcpy(p->header + p->used, bytes, take);
        else memcpy(p->payload + p->used - 4, bytes, take);
        p->used += (unsigned)take; bytes += take; n -= take;
        if (p->used == 4) {
            p->length = p->header[2] | (unsigned)p->header[3] << 8;
            if (p->length > VOICE_RELAY_MAX) { p->used = p->length = 0; return 0; } // never resume past the buffer
        }
        if (p->used == 4 + p->length) {
            const int ok = frame(context, p->header[0], p->header[1], p->payload, p->length);
            p->used = p->length = 0; // a rejected frame must not stall the next call
            if (!ok) return 0;
        }
    }
    return 1;
}
static inline void voice_relay_header(uint8_t *out, uint8_t type, uint8_t flags, unsigned len)
{
    out[0] = type; out[1] = flags; out[2] = (uint8_t)len; out[3] = (uint8_t)(len >> 8);
}
#endif
