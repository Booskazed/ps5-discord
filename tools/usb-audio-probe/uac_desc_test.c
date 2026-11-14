// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <stdio.h>
#include "uac_desc.h"

#define IFACE(n, alt, eps, sub, proto) 9, 4, n, alt, eps, 1, sub, proto, 0
#define AS2(n, alt, ep, ch, sub, bits, lo, hi) \
    IFACE(n, alt, 1, 2, 0x20), \
    16, 0x24, 1, (ep & 0x80 ? 4 : 1), 0, 1, 1, 0, 0, 0, ch, 0, 0, 0, 0, 0, \
    6, 0x24, 2, 1, sub, bits, 7, 5, ep, 0x0d, lo, hi, 1, \
    8, 0x25, 1, 0, 0, 0, 0, 0

// High-speed Headphone Zone x ddHiFi topology: independent programmable clocks,
// synchronous stereo playback S16/S24/S32 and mono capture S16/S24, plus HID.
static const uint8_t dac[] = {
    9, 2, 0, 0, 4, 1, 0, 0x80, 50,
    8, 11, 0, 3, 1, 0, 0x20, 0,
    IFACE(0, 0, 0, 1, 0x20),
    9, 0x24, 1, 0, 2, 1, 83, 0, 0,
    8, 0x24, 0x0a, 10, 3, 7, 0, 0,
    8, 0x24, 0x0a, 11, 3, 7, 0, 0,
    17, 0x24, 2, 1, 1, 1, 0, 10, 2, 3, 0, 0, 0, 0, 0, 0, 0,
    12, 0x24, 3, 2, 1, 3, 0, 1, 10, 0, 0, 0,
    17, 0x24, 2, 3, 1, 2, 0, 11, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    12, 0x24, 3, 4, 1, 1, 0, 3, 11, 0, 0, 0,
    IFACE(1, 0, 0, 2, 0x20),
    AS2(1, 1, 1, 2, 2, 16, 192, 0),
    AS2(1, 2, 1, 2, 3, 24, 32, 1),
    AS2(1, 3, 1, 2, 4, 32, 128, 1),
    IFACE(2, 0, 0, 2, 0x20),
    AS2(2, 1, 0x81, 1, 2, 16, 24, 0),
    AS2(2, 2, 0x81, 1, 3, 24, 36, 0),
    9, 4, 3, 0, 1, 3, 0, 0, 0,
    9, 0x21, 0x11, 1, 0, 1, 0x22, 30, 0,
    7, 5, 0x82, 3, 64, 0, 8
};

static const uint8_t headset[] = {
    9, 2, 0, 0, 4, 1, 0, 0x80, 50,
    // HID first, sparse interface numbers: USB numbers must not become indices.
    9, 4, 2, 0, 1, 3, 0, 0, 0, 7, 5, 0x83, 3, 8, 0, 10,
    IFACE(4, 0, 0, 1, 0),
    10, 0x24, 1, 0, 1, 52, 0, 2, 7, 9,
    12, 0x24, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
    9, 0x24, 3, 2, 1, 3, 0, 1, 0,
    12, 0x24, 2, 3, 1, 2, 0, 1, 0, 0, 0, 0,
    9, 0x24, 3, 4, 1, 1, 0, 3, 0,
    IFACE(7, 0, 0, 2, 0), IFACE(7, 3, 1, 2, 0),
    7, 0x24, 1, 1, 1, 1, 0,
    11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xbb, 0,
    9, 5, 1, 9, 192, 0, 1, 0, 0,
    7, 0x25, 1, 1, 0, 0, 0,
    IFACE(9, 0, 0, 2, 0), IFACE(9, 2, 1, 2, 0),
    7, 0x24, 1, 4, 1, 1, 0,
    11, 0x24, 2, 1, 1, 2, 16, 1, 0x80, 0xbb, 0,
    9, 5, 0x81, 5, 96, 0, 1, 0, 0,
    7, 0x25, 1, 1, 0, 0, 0
};

static void total(uint8_t *b, size_t n)
{
    b[2] = (uint8_t)n;
    b[3] = (uint8_t)(n >> 8);
}

static size_t find(uint8_t *b, size_t size, unsigned type, unsigned subtype, unsigned id)
{
    for (size_t off = 9; off < size; off += b[off])
        if (b[off + 1] == type && b[off] >= 4 &&
            b[off + 2] == subtype && b[off + 3] == id)
            return off;
    assert(0);
    return 0;
}

static void malformed(const uint8_t *source, size_t size)
{
    uint8_t b[1024];
    struct uac_device d;
    memcpy(b, source, size);
    total(b, size);
    for (size_t n = 0; n < size; n++)
        assert(uac_parse(b, n, &d) == -1);
    for (size_t off = 9; off < size; off += source[off]) {
        memcpy(b, source, size);
        total(b, size);
        b[off] = 0;
        assert(uac_parse(b, size, &d) == -1);
        b[off] = 1;
        assert(uac_parse(b, size, &d) == -1);
        memcpy(b, source, size);
        total(b, off + 1);
        assert(uac_parse(b, off + 1, &d) == -1); // Partial trailing descriptor header.
    }
}

int main(void)
{
    uint8_t b[1024];
    struct uac_device d;
    memcpy(b, dac, sizeof dac);
    total(b, sizeof dac);
    assert(uac_parse(b, sizeof dac, &d) == 1);
    assert(d.version == 0x200 && d.control_interface == 0 && d.control_index == 0);
    assert(d.interface_count == 4 && d.interface_kind[3] == 0);
    assert(d.playback.present && d.capture.present);
    assert(d.playback.interface_number == 1 && d.playback.interface_index == 1);
    assert(d.playback.alt_setting == 1 && d.playback.alt_index == 1);
    assert(d.playback.endpoint == 1 && d.playback.max_packet_size == 192);
    assert(d.playback.packet_capacity == 192 && d.playback.interval == 1);
    assert(d.playback.channels == 2 && d.playback.subslot == 2 && d.playback.bits == 16);
    assert(d.playback.clock_source == 10 && d.playback.clock_selector == 0);
    assert((d.playback.clock_controls & 3) == 3);
    assert(d.playback.sync_type == 3 && !d.playback.feedback_endpoint);
    assert(d.capture.interface_number == 2 && d.capture.interface_index == 2);
    assert(d.capture.alt_setting == 1 && d.capture.endpoint == 0x81);
    assert(d.capture.max_packet_size == 24 && d.capture.interval == 1);
    assert(d.capture.channels == 1 && d.capture.subslot == 2 && d.capture.bits == 16);
    assert(d.capture.clock_source == 11 && d.capture.sync_type == 3);

    // An explicit feedback endpoint may follow the data endpoint in the alt.
    size_t ep = find(b, sizeof dac, 5, 1, 0x0d);
    size_t next = ep + b[ep];
    const uint8_t feedback[] = {7, 5, 0x83, 0x11, 4, 0, 4};
    memmove(b + next + sizeof feedback, b + next, sizeof dac - next);
    memcpy(b + next, feedback, sizeof feedback);
    b[ep + 3] = 5; // Asynchronous OUT.
    total(b, sizeof dac + sizeof feedback);
    assert(uac_parse(b, sizeof dac + sizeof feedback, &d) == 1);
    assert(d.playback.sync_type == 1 && d.playback.feedback_endpoint == 0x83);

    // High-bandwidth bits preserved raw and decoded into service-interval bytes.
    memcpy(b, dac, sizeof dac);
    total(b, sizeof dac);
    ep = find(b, sizeof dac, 5, 1, 0x0d);
    b[ep + 5] = 0x10;
    assert(uac_parse(b, sizeof dac, &d) == 1);
    assert(d.playback.max_packet_size == 0x10c0 && d.playback.packet_capacity == 576);

    // Insert a selector and multiplier before AS; terminal links through both.
    memcpy(b, dac, sizeof dac);
    size_t terminal = find(b, sizeof dac, 0x24, 2, 1);
    b[terminal + 7] = 20;
    const uint8_t clocks[] = {9, 0x24, 0x0b, 20, 2, 21, 11, 3, 0,
                             7, 0x24, 0x0c, 21, 10, 5, 0};
    size_t at = find(b, sizeof dac, 4, 1, 0);
    memmove(b + at + sizeof clocks, b + at, sizeof dac - at);
    memcpy(b + at, clocks, sizeof clocks);
    size_t size = sizeof dac + sizeof clocks;
    total(b, size);
    assert(uac_parse(b, size, &d) == 1 && d.playback.present);
    assert(d.playback.clock_source == 10 && d.playback.clock_selector == 20);
    assert(d.playback.selectors == 1 && d.playback.selector_pin[0] == 1);
    assert(d.playback.multipliers == 1 && d.playback.multiplier_id[0] == 21);
    b[at + 13] = 20; // cycle on pin 1; choose resolvable pin 2 instead.
    assert(uac_parse(b, size, &d) == 1 && d.playback.clock_source == 11);
    assert(d.playback.selector_pin[0] == 2);

    // A second collection reuses entity IDs. IAD prevents cross-function clocks.
    memcpy(b, dac, sizeof dac);
    const uint8_t other_control[] = {IFACE(4, 0, 0, 1, 0x20),
        9, 0x24, 1, 0, 2, 1, 34, 0, 0,
        8, 0x24, 0x0a, 10, 3, 7, 0, 0,
        17, 0x24, 2, 1, 1, 1, 0, 10, 2, 3, 0, 0, 0, 0, 0, 0, 0};
    memcpy(b + sizeof dac, other_control, sizeof other_control);
    total(b, sizeof dac + sizeof other_control);
    b[4] = 5;
    assert(uac_parse(b, sizeof dac + sizeof other_control, &d) == 1);
    assert(d.playback.present && d.playback.control_interface == 0 && d.playback.clock_source == 10);

    memcpy(b, headset, sizeof headset);
    total(b, sizeof headset);
    assert(uac_parse(b, sizeof headset, &d) == 1);
    assert(d.version == 0x100 && d.control_interface == 4 && d.control_index == 1);
    assert(d.interface_kind[0] == 0 && d.interface_kind[1] == 1);
    assert(d.playback.interface_number == 7 && d.playback.interface_index == 2);
    assert(d.playback.alt_setting == 3 && d.playback.alt_index == 1);
    assert(d.playback.endpoint == 1 && d.playback.packet_capacity == 192);
    assert(d.playback.channels == 2 && d.playback.bits == 16 && d.playback.subslot == 2);
    assert(d.playback.interval == 1 && d.playback.sync_type == 2);
    assert(d.playback.frequency_control && d.playback.fixed_48000);
    assert(d.capture.interface_number == 9 && d.capture.interface_index == 3);
    assert(d.capture.alt_setting == 2 && d.capture.alt_index == 1);
    assert(d.capture.endpoint == 0x81 && d.capture.channels == 1 && d.capture.bits == 16);
    assert(d.capture.max_packet_size == 96 && d.capture.interval == 1);
    assert(!d.playback.clock_source && !d.playback.feedback_endpoint);

    // Stereo capture fallback and mono playback fallback remain usable.
    size_t capture_format = 9;
    while (!(b[capture_format] == 11 && b[capture_format + 1] == 0x24 &&
             b[capture_format + 2] == 2 && b[capture_format + 4] == 1))
        capture_format += b[capture_format];
    b[capture_format + 4] = 2;
    size_t capture_ep = find(b, sizeof headset, 5, 0x81, 5);
    b[capture_ep + 4] = 192;
    assert(uac_parse(b, sizeof headset, &d) == 1 && d.capture.channels == 2);
    b[capture_format + 4] = 1;
    b[capture_ep + 4] = 96;

    size_t format = 9;
    while (!(b[format] == 11 && b[format + 1] == 0x24 && b[format + 2] == 2))
        format += b[format];
    b[format + 4] = 1;
    assert(uac_parse(b, sizeof headset, &d) == 1 && d.playback.channels == 1);
    b[format + 4] = 2;
    b[format + 8] = 0x44; b[format + 9] = 0xac; // 44100 only.
    assert(uac_parse(b, sizeof headset, &d) == 1 && !d.playback.present && d.capture.present);
    b[format + 7] = 10;
    assert(uac_parse(b, sizeof headset, &d) == -1);
    // Convert the discrete format to a continuous 8..96 kHz range.
    memcpy(b, headset, sizeof headset);
    memmove(b + format + 14, b + format + 11, sizeof headset - format - 11);
    b[format] = 14; b[format + 7] = 0;
    const uint8_t range[] = {0x40, 0x1f, 0, 0, 0x77, 1};
    memcpy(b + format + 8, range, sizeof range);
    total(b, sizeof headset + 3);
    assert(uac_parse(b, sizeof headset + 3, &d) == 1 && d.playback.present);
    assert(!d.playback.fixed_48000);

    malformed(dac, sizeof dac);
    malformed(headset, sizeof headset);
    puts("uac_desc: UAC1/UAC2 selection, clocks, rates, indices, malformed input OK");
    return 0;
}
