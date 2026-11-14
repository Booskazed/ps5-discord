// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <stdio.h>
#include "../src/usb_headset_audio.h"

int main(void)
{
    struct uac_format f = {.present = 1, .interval = 1, .sync_type = 3,
        .channels = 2, .subslot = 2, .bits = 16, .max_packet_size = 192, .packet_capacity = 192};
    struct usb_audio_geometry g;
    assert(usb_audio_geometry(&f, USB_AUDIO_HIGH, &g));
    assert(g.samples == 6 && g.packets == 32 && g.bytes == 24);
    assert(usb_audio_geometry(&f, USB_AUDIO_FULL, &g));
    assert(g.samples == 48 && g.packets == 4 && g.bytes == 192);
    for (unsigned interval = 1; interval <= 4; interval++) {
        f.interval = interval;
        assert(usb_audio_geometry(&f, USB_AUDIO_HIGH, &g));
        assert(g.samples * g.packets == 192);
        assert(g.packets == (32u >> (interval-1)));
    }
    assert(!usb_audio_geometry(&f, USB_AUDIO_FULL, &g));
    f.interval = 5;
    assert(!usb_audio_geometry(&f, USB_AUDIO_HIGH, &g));
    f.interval = 1; f.packet_capacity = 23;
    assert(!usb_audio_geometry(&f, USB_AUDIO_HIGH, &g));
    f.packet_capacity = 192; f.max_packet_size |= 0x800;
    assert(!usb_audio_geometry(&f, USB_AUDIO_FULL, &g));
    f.max_packet_size = 192;

    assert(usb_audio_measured_speed(1, 4000, 32) == USB_AUDIO_HIGH);
    assert(usb_audio_measured_speed(1, 9000, 32) == USB_AUDIO_HIGH);
    assert(usb_audio_measured_speed(1, 32000, 32) == USB_AUDIO_FULL);
    assert(usb_audio_measured_speed(4, 32000, 32) == USB_AUDIO_UNKNOWN); // ambiguous
    assert(usb_audio_measured_speed(1, 16000, 32) == USB_AUDIO_UNKNOWN);
    assert(usb_audio_measured_speed(1, 500000, 32) == USB_AUDIO_UNKNOWN);

    struct uac_device d = {.playback = f};
    assert(!*usb_audio_reason(&d));
    assert(!*usb_audio_policy_reason(USB_AUDIO_ALWAYS, 0, 0, 0x054c, 0x1234, &d, 0));
    assert(*usb_audio_policy_reason(USB_AUDIO_ALWAYS, 0, 0, 0x054c, 0x0ce6, &d, 0));

    d.playback.sync_type = 1; d.playback.feedback_endpoint = 0x83;
    assert(!strcmp(usb_audio_reason(&d), "asynchronous output with feedback not supported yet"));
    d.playback.feedback_endpoint = 0; // async without explicit feedback remains eligible
    assert(!*usb_audio_reason(&d));
    d.capture = f;
    assert(*usb_audio_reason(&d)); // same interface
    d.capture.interface_index = 2;
    assert(!*usb_audio_reason(&d));
    d.playback.present = 0;
    assert(!*usb_audio_reason(&d)); // capture-only
    assert(!usb_audio_can_play(&d) && usb_audio_can_record(&d));
    for (int mode = 0; mode < 4; mode++)
        for (int kernel = -1; kernel <= 1; kernel++)
            for (int match = 0; match < 2; match++)
                for (int play = 0; play < 2; play++)
                    for (int record = 0; record < 2; record++) {
                        d.playback = f; d.playback.interface_index = 1; d.playback.present = play;
                        d.capture = f; d.capture.interface_index = 2; d.capture.present = record;
                        const char *reason = usb_audio_policy_reason(mode, 0x06cb, match ? 0x1234 : 0xffff,
                                                                    0x06cb, 0x1234, &d, kernel);
                        int eligible = kernel == 0 && mode != USB_AUDIO_OFF && (play || record) &&
                                       (mode != USB_AUDIO_MANUAL || match);
                        assert((!*reason) == eligible);
                        assert(usb_audio_can_play(&d) == play && usb_audio_can_record(&d) == record);
                        if (kernel == 1) assert(!strcmp(reason, "PS5 is using it"));
                    }
    // A bad output alternate must not hide a usable microphone.
    d.playback = f; d.playback.sync_type = 1; d.playback.feedback_endpoint = 0x83;
    d.capture = f; d.capture.interface_index = 2;
    assert(!usb_audio_can_play(&d) && usb_audio_can_record(&d));
    assert(!*usb_audio_reason(&d));
    assert(*usb_audio_policy_reason(USB_AUDIO_MANUAL, 0xffff, 0x1234, 0x06cb, 0x1234, &d, 0));

    const float stereo[] = {1, 1, -1, -1, .5f, .5f, -.5f, -.5f, .75f, -.75f, NAN, INFINITY};
    uint8_t bytes[6 * 2 * 4];
    int16_t mono[6];
    for (unsigned subslot = 2; subslot <= 4; subslot++) {
        for (unsigned bits = 16; bits <= subslot * 8; bits++) {
            f.subslot = subslot; f.bits = bits;
            for (unsigned channels = 1; channels <= 2; channels++) {
                f.channels = channels;
                memset(bytes, 0x55, sizeof bytes);
                usb_audio_encode(bytes, stereo, 6, &f);
                assert(usb_audio_decode(mono, bytes, 6 * channels * subslot, &f) == 6);
                assert(mono[0] == 32767 && mono[1] == -32768);
                assert(mono[2] == 16384 && mono[3] == -16384 && mono[4] == 0 && mono[5] == 0);
                assert(bytes[subslot-1] == 0x7f); // little endian, left justified
                for (unsigned b = 0; b < (subslot * 8 - bits) / 8; b++) assert(bytes[b] == 0);
            }
        }
    }
    puts("PASS: USB headset geometry, speed classification, four modes, mic/playback-only, kernel-held never taken, S16/S24/S32 conversion");
}
