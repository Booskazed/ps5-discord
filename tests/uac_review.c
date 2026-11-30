// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <stdlib.h>
#include "../src/uac_desc.h"

#define IFACE(n, alt, eps, sub, proto) 9, 4, n, alt, eps, 1, sub, proto, 0

static void duplicate_headers(void)
{
    // Keep the short terminal at the allocation boundary: HEADER state must not
    // turn a four-byte entity into a validated UAC2 terminal.
    const uint8_t descriptors[] = {
        9, 2, 83, 0, 2, 1, 0, 0x80, 50,
        IFACE(1, 0, 0, 2, 0x20), IFACE(1, 1, 1, 2, 0x20),
        16, 0x24, 1, 1, 0, 1, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0,
        6, 0x24, 2, 1, 2, 16, 7, 5, 1, 0x0d, 192, 0, 1,
        IFACE(0, 0, 0, 1, 0x20),
        9, 0x24, 1, 0, 1, 0, 0, 1, 1,
        5, 0x24, 1, 0, 2,
        4, 0x24, 2, 1
    };
    assert(sizeof descriptors == 83);
    uint8_t *data = malloc(sizeof descriptors);
    assert(data);
    memcpy(data, descriptors, sizeof descriptors);
    struct uac_device dev;
    assert(uac_parse(data, sizeof descriptors, &dev) == 1);
    assert(!dev.playback.present);
    free(data);

    // Repeated, otherwise valid UAC1 headers also fail closed.
    uint8_t repeated[] = {
        9, 2, 0, 0, 2, 1, 0, 0x80, 50,
        IFACE(0, 0, 0, 1, 0),
        9, 0x24, 1, 0, 1, 0, 0, 1, 1,
        9, 0x24, 1, 0, 1, 0, 0, 1, 1,
        IFACE(1, 0, 0, 2, 0), IFACE(1, 1, 1, 2, 0),
        7, 0x24, 1, 1, 1, 1, 0,
        11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xbb, 0,
        7, 5, 1, 9, 192, 0, 1
    };
    repeated[2] = sizeof repeated;
    assert(uac_parse(repeated, sizeof repeated, &dev) == 1);
    assert(!dev.playback.present);
    repeated[22] = 2; // UAC2 followed by UAC1 must not inherit a UAC2 match.
    assert(uac_parse(repeated, sizeof repeated, &dev) == 1);
    assert(!dev.playback.present);
}

static void clock_dag(void)
{
    uint8_t data[256] = {9, 2, 0, 0, 1, 1, 0, 0x80, 50,
                          IFACE(0, 0, 0, 1, 0x20)};
    size_t size = 18;
    // Small shared DAG, with repeated pins and no clock source.
    for (unsigned id = 1; id <= 6; id++) {
        uint8_t selector[] = {13, 0x24, 0x0b, id, 6,
                              id + 1, id + 1, id + 1, id + 1, id + 1, id + 1, 3, 0};
        memcpy(data + size, selector, sizeof selector);
        size += sizeof selector;
    }
    data[2] = (uint8_t)size;
    struct uac_device dev;
    assert(uac_parse(data, size, &dev) == 0); // Validate before internal walks.
    struct uac_format f = {0};
    assert(!uac_clock(data, size, 0, 1, &f, 0));
    struct uac_clock_walk walk;
    uac_clock_init(data, size, 0, &walk);
    memset(&f, 0, sizeof f);
    assert(!uac_clock_walk(data, size, 0, 1, &f, 0, &walk));
    assert(walk.visits == 7);

    // First route reaches entity 7 too deep; a shorter pin must revisit it.
    data[18 + 6] = 7;
    uint8_t selector[] = {8, 0x24, 0x0b, 7, 1, 8, 3, 0};
    memcpy(data + size, selector, sizeof selector);
    size += sizeof selector;
    uint8_t source[] = {8, 0x24, 0x0a, 8, 3, 7, 0, 0};
    memcpy(data + size, source, sizeof source);
    size += sizeof source;
    data[2] = (uint8_t)size;
    assert(uac_parse(data, size, &dev) == 0);
    memset(&f, 0, sizeof f);
    // Start at depth 1 so the long route exhausts the eight-entity limit.
    assert(uac_clock(data, size, 0, 1, &f, 1));
    assert(f.clock_source == 8 && f.selector_pin[0] == 2);
    uac_clock_init(data, size, 0, &walk);
    walk.visits = UAC_CLOCK_VISITS;
    memset(&f, 0, sizeof f);
    assert(!uac_clock_walk(data, size, 0, 8, &f, 0, &walk));
    assert(!f.clock_source && walk.visits == UAC_CLOCK_VISITS);
    walk.visits--;
    assert(uac_clock_walk(data, size, 0, 8, &f, 0, &walk));
    assert(f.clock_source == 8 && walk.visits == UAC_CLOCK_VISITS);

}

int main(void)
{
    duplicate_headers();
    clock_dag();
    return 0;
}
