// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "../src/voice_relay.h"

typedef struct { size_t frames; uint32_t hash; } observation;
static int frame(void *context, uint8_t type, uint8_t flags, const uint8_t *p, unsigned n)
{
    observation *o = context;
    assert(n <= VOICE_RELAY_MAX);
    ++o->frames;
    o->hash = (o->hash * 33u) ^ type;
    o->hash = (o->hash * 33u) ^ flags;
    for (unsigned i = 0; i < n; ++i) o->hash = (o->hash * 33u) ^ p[i];
    return 1;
}
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    voice_relay_parser whole = {0}, split = {0};
    observation a = {0}, b = {0};
    int ok = voice_relay_feed(&whole, data, size, frame, &a), split_ok = 1;
    size_t at = 0;
    while (at < size && split_ok) {
        size_t n = 1 + data[at] % 31;
        if (n > size - at) n = size - at;
        split_ok = voice_relay_feed(&split, data + at, n, frame, &b);
        at += n;
    }
    assert(ok == split_ok && a.frames == b.frames && a.hash == b.hash);
    if (ok) {
        assert(whole.used == split.used && whole.length == split.length);
        assert(voice_relay_feed(&split, data, 0, frame, &b));
    }
    // A rejected stream is terminal: never feed the poisoned state again.
    return 0;
}
