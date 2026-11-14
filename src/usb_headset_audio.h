// SPDX-License-Identifier: AGPL-3.0-or-later
// Pure UAC stream geometry, classification, and little-endian PCM conversion.
#pragma once
#include <math.h>
#include "uac_desc.h"

#define USB_AUDIO_PACKETS 32u
#define USB_AUDIO_STRIDE 3072u
#define USB_AUDIO_FRAMES 192u // 4 ms at 48 kHz, at either bus speed

enum usb_audio_speed { USB_AUDIO_UNKNOWN, USB_AUDIO_FULL, USB_AUDIO_HIGH };
struct usb_audio_geometry { unsigned packets, samples, bytes; };

static inline int usb_audio_geometry(const struct uac_format *f, enum usb_audio_speed speed,
                                      struct usb_audio_geometry *g)
{
    unsigned per_second;
    if (speed == USB_AUDIO_HIGH && f->interval >= 1 && f->interval <= 4)
        per_second = 8000u >> (f->interval - 1);
    else if (speed == USB_AUDIO_FULL && f->interval == 1 && !(f->max_packet_size & 0xf800) &&
             f->packet_capacity <= 1023)
        per_second = 1000;
    else
        return 0;
    g->samples = 48000u / per_second;
    g->packets = per_second / 250u;
    g->bytes = g->samples * f->channels * f->subslot;
    return f->channels >= 1 && f->channels <= 2 && f->subslot >= 2 && f->subslot <= 4 &&
           f->bits >= 16 && f->bits <= f->subslot * 8 && g->bytes <= f->packet_capacity &&
           f->packet_capacity <= USB_AUDIO_STRIDE;
}

// Same bounded, fail-closed timing windows as usb-audio-probe/measure_speed.
static inline enum usb_audio_speed usb_audio_measured_speed(unsigned interval, uint64_t us, unsigned packets)
{
    if (interval < 1 || interval > 4 || packets < 16)
        return USB_AUDIO_UNKNOWN;
    double average = (double)us / packets;
    unsigned hs = 125u << (interval - 1);
    int high = average >= hs * 0.6 && average <= hs + 225u;
    int full = average >= 600.0 && average <= 1400.0;
    return high == full ? USB_AUDIO_UNKNOWN : high ? USB_AUDIO_HIGH : USB_AUDIO_FULL;
}

// kernel: 0 = every AS interface returned ENXIO, 1 = attached, -1 = uncertain.
static inline const char *usb_audio_reason(uint16_t vid, const struct uac_device *d, int kernel)
{
    struct usb_audio_geometry g;
    if (vid == 0x054c)
        return "Sony devices excluded";
    if (kernel > 0)
        return "PS5 kernel audio driver attached";
    if (kernel < 0)
        return "cannot establish kernel audio ownership";
    if (!d->playback.present)
        return "no 48 kHz mono/stereo PCM playback";
    if (d->playback.sync_type == 1 && d->playback.feedback_endpoint)
        return "asynchronous output with feedback not supported yet";
    if (d->capture.present && d->capture.interface_index == d->playback.interface_index)
        return "shared playback/capture streaming interface unsupported";
    const struct uac_format *formats[2] = {&d->playback, &d->capture};
    for (unsigned n = 0; n < 2; n++)
        if (formats[n]->present &&
            !usb_audio_geometry(formats[n], USB_AUDIO_FULL, &g) &&
            !usb_audio_geometry(formats[n], USB_AUDIO_HIGH, &g))
            return "unsupported packet geometry";
    return "";
}

static inline void usb_audio_encode(uint8_t *out, const float *stereo, size_t frames,
                                    const struct uac_format *f)
{
    for (size_t i = 0; i < frames; i++)
        for (unsigned ch = 0; ch < f->channels; ch++) {
            double v = f->channels == 1 ? ((double)stereo[2*i] + stereo[2*i+1]) * 0.5 : stereo[2*i+ch];
            if (!isfinite(v)) v = 0;
            if (v > 1) v = 1;
            if (v < -1) v = -1;
            int64_t scale = (int64_t)1 << (f->bits - 1);
            int64_t sample = llround(v * (double)scale);
            if (sample >= scale) sample = scale - 1;
            uint32_t word = (uint32_t)sample << (f->subslot * 8 - f->bits);
            for (unsigned b = 0; b < f->subslot; b++)
                *out++ = (uint8_t)(word >> (b * 8));
        }
}

static inline size_t usb_audio_decode(int16_t *mono, const uint8_t *in, size_t bytes,
                                      const struct uac_format *f)
{
    size_t frames = bytes / (f->channels * f->subslot);
    for (size_t i = 0; i < frames; i++) {
        int32_t sum = 0;
        for (unsigned ch = 0; ch < f->channels; ch++, in += f->subslot) {
            // UAC PCM valid bits are left justified in the subslot, as in the probe.
            uint32_t word = uac_le(in, f->subslot) >> (f->subslot * 8 - 16);
            sum += word >= 32768 ? (int32_t)word - 65536 : (int32_t)word;
        }
        mono[i] = (int16_t)(sum / f->channels);
    }
    return frames;
}
