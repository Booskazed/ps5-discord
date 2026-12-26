// SPDX-License-Identifier: AGPL-3.0-or-later
// One-shot generic UAC1/UAC2 experiment. No HID requests or HID driver detach.
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "uac_desc.h"

#define PROBE_DIR "/data/dcord"
#define LOG_PATH PROBE_DIR "/logs/usb-audio-probe.log"
#define WAV_PATH PROBE_DIR "/usb-audio-probe.wav"
#define RATE 48000u
#define TONE_SAMPLES (RATE * 4u)
#define MIC_SAMPLES (RATE * 10u)
#define WATCHDOG_MS 15000u
#define SLOTS 4u
#define FRAMES 32u
#define STRIDE 3072u

extern int32_t sceKernelSendNotificationRequest(int, void *, size_t, int);
static FILE *g_log;
static volatile sig_atomic_t g_stop;
static struct usb_fs_endpoint g_eps[SLOTS];
static uint8_t g_buffer[SLOTS][FRAMES][STRIDE], g_descriptors[65535];
static void *g_pointers[SLOTS][FRAMES];
static uint32_t g_lengths[SLOTS][FRAMES];
static int16_t g_tone[48];

struct stream_slot {
    const struct uac_format *format;
    unsigned frames, packet, samples, tone_samples, busy, errors, completed;
    uint64_t submitted;
};

struct counters {
    uint64_t packets[2], errors[2], bytes[2], samples;
    double squares;
    unsigned peak;
};

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void log_line(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    // Same payload-loader stderr channel as the DualSense one-shot probes.
    fprintf(stderr, "[usb-audio] %s\n", line);
    if (g_log) {
        fprintf(g_log, "%s\n", line);
        fflush(g_log);
    }
}

static int checked_ioctl(int fd, unsigned long request, void *arg, const char *name)
{
    int rc = ioctl(fd, request, arg);
    int saved = rc ? errno : 0;
    log_line("%s rc %d errno %d", name, rc, saved);
    errno = saved;
    return rc;
}

static void notify(const char *message)
{
    struct { char reserved[45]; char message[3075]; } request = {0};
    snprintf(request.message, sizeof request.message, "%s", message);
    int rc = sceKernelSendNotificationRequest(0, &request, sizeof request, 0);
    log_line("notification rc %d: %s", rc, message);
}

static void stop_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void put_le(uint8_t *p, uint32_t value, unsigned bytes)
{
    for (unsigned n = 0; n < bytes; n++)
        p[n] = (uint8_t)(value >> (8 * n));
}

static int scan(struct uac_device *device, unsigned *speed)
{
    DIR *directory = opendir("/dev");
    if (!directory) {
        log_line("opendir /dev errno %d", errno);
        return -1;
    }
    int selected = -1;
    struct dirent *entry;
    while (!g_stop && (entry = readdir(directory))) {
        unsigned bus, unit;
        int used = 0;
        if (sscanf(entry->d_name, "ugen%u.%u%n", &bus, &unit, &used) != 2 ||
            entry->d_name[used] || !unit)
            continue;
        char path[64];
        snprintf(path, sizeof path, "/dev/ugen%u.%u", bus, unit);
        int fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd < 0)
            continue;
        struct usb_device_info info = {0};
        int info_rc = ioctl(fd, USB_GET_DEVICEINFO, &info);
        int info_errno = info_rc ? errno : 0;
        log_line("%s USB_GET_DEVICEINFO rc %d errno %d%s", path, info_rc, info_errno,
                 info_rc ? "; non-fatal, using speed fallback" : "");
        struct usb_device_descriptor descriptor = {0};
        if (checked_ioctl(fd, USB_GET_DEVICE_DESC, &descriptor, "USB_GET_DEVICE_DESC")) {
            close(fd);
            continue;
        }
        unsigned vid = UGETW(descriptor.idVendor), pid = UGETW(descriptor.idProduct);
        unsigned usb_version = UGETW(descriptor.bcdUSB);
        if (descriptor.iProduct && vid != 0x054c) {
            // String descriptor: length byte first, then exactly that many bytes (no short-OK flag).
            uint8_t s[256] = {0};
            struct usb_ctl_request c = {.ucr_data = s};
            c.ucr_request.bmRequestType = 0x80;
            c.ucr_request.bRequest = 6;
            USETW(c.ucr_request.wValue, 0x0300 | descriptor.iProduct);
            USETW(c.ucr_request.wIndex, 0x0409);
            USETW(c.ucr_request.wLength, 2);
            int rc = ioctl(fd, USB_DO_REQUEST, &c);
            if (!rc && s[0] > 2) {
                USETW(c.ucr_request.wLength, s[0]);
                rc = ioctl(fd, USB_DO_REQUEST, &c);
            }
            char name[128];
            unsigned n = 0;
            for (unsigned i = 2; !rc && i + 1 < s[0] && n + 1 < sizeof name; i += 2)
                name[n++] = s[i + 1] || s[i] < 0x20 || s[i] > 0x7e ? '?' : (char)s[i];
            name[n] = 0;
            log_line("%s product string rc %d errno %d: \"%s\"", path, rc, rc ? errno : 0, name);
        }
        if (vid == 0x054c) {
            log_line("skip Sony %s VID:PID %04x:%04x", path, vid, pid);
            close(fd);
            continue;
        }
        int config = -1;
        if (checked_ioctl(fd, USB_GET_CONFIG, &config, "USB_GET_CONFIG") || config < 0 || config >= 255) {
            close(fd);
            continue;
        }
        struct usb_gen_descriptor desc = {.ugd_data = g_descriptors,
            .ugd_maxlen = sizeof g_descriptors, .ugd_config_index = (uint8_t)config};
        if (checked_ioctl(fd, USB_GET_FULL_DESC, &desc, "USB_GET_FULL_DESC")) {
            close(fd);
            continue;
        }
        int rc = uac_parse(g_descriptors, desc.ugd_actlen, device);
        if (rc <= 0) {
            log_line("%s VID:PID %04x:%04x config bytes %u parser %d", path,
                     vid, pid, desc.ugd_actlen, rc);
            close(fd);
            continue;
        }
        *speed = info_rc ? USB_SPEED_VARIABLE : info.udi_speed;
        if (*speed == USB_SPEED_VARIABLE && usb_version < 0x0200) {
            *speed = USB_SPEED_FULL;
            log_line("bcdUSB %04x < 0200: assuming full speed", usb_version);
        }
        log_line("selected %s VID:PID %04x:%04x bcdUSB %04x speed %u (%s) config index %d",
                 path, vid, pid, usb_version, *speed,
                 *speed == USB_SPEED_HIGH ? "high" : *speed == USB_SPEED_FULL ? "full" :
                 *speed == USB_SPEED_VARIABLE ? "measurement pending" : "unsupported", config);
        log_line("USB_GET_FULL_DESC: complete %u-byte configuration follows", desc.ugd_actlen);
        for (unsigned off = 0; off < desc.ugd_actlen; off += 16) {
            char line[80];
            int n = snprintf(line, sizeof line, "%04x:", off);
            for (unsigned j = off; j < desc.ugd_actlen && j < off + 16; j++)
                n += snprintf(line + n, sizeof line - (size_t)n, " %02x", g_descriptors[j]);
            log_line("%s", line);
        }
        selected = fd;
        break;
    }
    closedir(directory);
    if (selected < 0)
        log_line("no non-Sony AudioStreaming device found");
    return selected;
}

static void describe(const char *name, const struct uac_format *f)
{
    if (!f->present) {
        log_line("%s: no compatible PCM 48000 Hz mono/stereo alternate", name);
        return;
    }
    log_line("%s UAC %04x control %u/index %u interface %u/index %u alt %u/index %u",
             name, f->version, f->control_interface, f->control_index,
             f->interface_number, f->interface_index, f->alt_setting, f->alt_index);
    log_line("%s EP %02x wMaxPacketSize %04x capacity %u interval %u channels %u subslot %u bits %u",
             name, f->endpoint, f->max_packet_size, f->packet_capacity, f->interval,
             f->channels, f->subslot, f->bits);
    log_line("%s sync %u (0=none 1=async 2=adaptive 3=synchronous) feedback EP %02x terminal %u clock %u selector %u",
             name, f->sync_type, f->feedback_endpoint, f->terminal, f->clock_source, f->clock_selector);
    if (!(f->endpoint & 0x80) && f->sync_type == 1)
        log_line("async OUT: trying fixed packets; feedback %02x is logged, not consumed", f->feedback_endpoint);
}

static int control(int fd, const char *name, uint8_t type, uint8_t request,
                   uint16_t value, uint16_t index, uint8_t *data, uint16_t length)
{
    struct usb_ctl_request c = {.ucr_data = data};
    c.ucr_request.bmRequestType = type;
    c.ucr_request.bRequest = request;
    USETW(c.ucr_request.wValue, value);
    USETW(c.ucr_request.wIndex, index);
    USETW(c.ucr_request.wLength, length);
    int rc = ioctl(fd, USB_DO_REQUEST, &c);
    int saved = rc ? errno : 0;
    log_line("USB_DO_REQUEST %s type %02x request %02x value %04x index %04x length %u actual %u rc %d errno %d",
             name, type, request, value, index, length, c.ucr_actlen, rc, saved);
    if (!rc && (type & 0x80) && c.ucr_actlen != length) {
        log_line("%s: short control reply", name);
        return -1;
    }
    return rc;
}

static int clock_rate(int fd, const struct uac_format *f)
{
    // Select/verify every selector on the parser's chosen path.
    for (unsigned n = 0; n < f->selectors; n++) {
        uint16_t index = (uint16_t)(f->selector_id[n] << 8) | f->control_interface;
        uint8_t pin = 0;
        if (control(fd, "selector GET_CUR", 0xa1, 1, 0x0100, index, &pin, 1))
            return -1;
        log_line("selector %u current pin %u chosen %u", f->selector_id[n], pin, f->selector_pin[n]);
        if (pin != f->selector_pin[n]) {
            pin = f->selector_pin[n];
            if (control(fd, "selector SET_CUR", 0x21, 1, 0x0100, index, &pin, 1) ||
                control(fd, "selector GET_CUR verify", 0xa1, 1, 0x0100, index, &pin, 1) ||
                pin != f->selector_pin[n])
                return -1;
        }
    }
    for (unsigned n = 0; n < f->multipliers; n++) {
        uint16_t index = (uint16_t)(f->multiplier_id[n] << 8) | f->control_interface;
        uint8_t numerator[2] = {0}, denominator[2] = {0};
        if (control(fd, "multiplier numerator GET_CUR", 0xa1, 1, 0x0100, index, numerator, 2) ||
            control(fd, "multiplier denominator GET_CUR", 0xa1, 1, 0x0200, index, denominator, 2))
            return -1;
        log_line("multiplier %u ratio %u/%u", f->multiplier_id[n], uac_le16(numerator), uac_le16(denominator));
        if (!uac_le16(numerator) || uac_le16(numerator) != uac_le16(denominator)) {
            log_line("non-unity multiplier unsupported by this probe");
            return -1;
        }
    }
    uint16_t index = (uint16_t)(f->clock_source << 8) | f->control_interface;
    uint8_t range[2 + 12 * 64] = {0};
    if (control(fd, "clock GET_RANGE count", 0xa1, 2, 0x0100, index, range, 2))
        return -1;
    unsigned count = uac_le16(range);
    if (!count || count > 64) {
        log_line("clock GET_RANGE count %u outside bounded capacity", count);
        return -1;
    }
    if (control(fd, "clock GET_RANGE", 0xa1, 2, 0x0100, index, range, (uint16_t)(2 + count * 12)) ||
        uac_le16(range) != count)
        return -1;
    int supported = 0;
    for (unsigned n = 0; n < count; n++) {
        const uint8_t *p = range + 2 + 12 * n;
        uint32_t min = uac_le(p, 4), max = uac_le(p + 4, 4), step = uac_le(p + 8, 4);
        log_line("clock %u range %u: min %u max %u resolution %u", f->clock_source, n, min, max, step);
        supported |= min <= RATE && max >= RATE && (!step || (RATE - min) % step == 0);
    }
    if (!supported) {
        log_line("clock %u does not support 48000 Hz", f->clock_source);
        return -1;
    }
    uint8_t rate[4];
    put_le(rate, RATE, 4);
    int set_rc = control(fd, "clock SET_CUR 48000", 0x21, 1, 0x0100, index, rate, 4);
    memset(rate, 0, sizeof rate);
    if (control(fd, "clock GET_CUR", 0xa1, 1, 0x0100, index, rate, 4))
        return -1;
    log_line("clock %u GET_CUR %u Hz (SET_CUR rc %d)", f->clock_source, uac_le(rate, 4), set_rc);
    // A fixed/read-only source may reject SET_CUR but already be at 48 kHz.
    return uac_le(rate, 4) == RATE ? 0 : -1;
}

static int endpoint_rate(int fd, const struct uac_format *f)
{
    uint8_t rate[3];
    put_le(rate, RATE, 3);
    int rc = control(fd, "endpoint SET_CUR 48000", 0x22, 1, 0x0100, f->endpoint, rate, 3);
    if (rc && f->fixed_48000 && !f->frequency_control) {
        log_line("fixed 48000-only UAC1 endpoint has no frequency control; accepting descriptor rate");
        return 0;
    }
    return rc;
}

static int set_alt(int fd, unsigned index, unsigned alt)
{
    struct usb_alt_interface a = {.uai_interface_index = (uint8_t)index, .uai_alt_index = (uint8_t)alt};
    log_line("alternate interface index %u alt index %u", index, alt);
    return checked_ioctl(fd, USB_SET_ALTINTERFACE, &a, "USB_SET_ALTINTERFACE");
}

static int geometry(const struct uac_format *f, unsigned speed, unsigned *samples)
{
    unsigned packets;
    if (speed == USB_SPEED_HIGH && f->interval >= 1 && f->interval <= 4)
        packets = 8000u >> (f->interval - 1);
    else if (speed == USB_SPEED_FULL && f->interval == 1 && !(f->max_packet_size & 0xf800))
        packets = 1000;
    else {
        log_line("unsupported speed %u / isochronous bInterval %u", speed, f->interval);
        return -1;
    }
    *samples = RATE / packets;
    unsigned bytes = *samples * f->channels * f->subslot;
    log_line("EP %02x service %u us: %u packets/s, %u sample frames/packet, %u bytes OUT or <=%u bytes IN",
             f->endpoint, 1000000u / packets, packets, *samples, bytes, f->packet_capacity);
    if (RATE % packets || bytes > f->packet_capacity || f->packet_capacity > STRIDE)
        return -1;
    return 0;
}

static int measure_speed(int fd, unsigned slot, const struct stream_slot *s, unsigned *speed)
{
    const struct uac_format *f = s->format;
    // A long enough transfer amortizes scheduling/startup and polling jitter.
    // No other slot is running, so its completion cannot contaminate the timing.
    if (s->frames < 16 || f->interval < 1 || f->interval > 4) {
        log_line("speed measurement unsupported: slot %u frames %u bInterval %u",
                 slot, s->frames, f->interval);
        return -1;
    }
    for (unsigned n = 0; n < s->frames; n++) {
        memset(g_buffer[slot][n], 0, s->packet);
        g_pointers[slot][n] = g_buffer[slot][n];
        g_lengths[slot][n] = s->packet;
    }
    g_eps[slot] = (struct usb_fs_endpoint){.ppBuffer = g_pointers[slot],
        .pLength = g_lengths[slot], .nFrames = s->frames, .timeout = 250,
        .flags = USB_FS_FLAG_SINGLE_SHORT_OK | USB_FS_FLAG_MULTI_SHORT_OK};
    struct usb_fs_start start = {.ep_index = (uint8_t)slot};
    uint64_t began = now_us();
    if (ioctl(fd, USB_FS_START, &start)) {
        log_line("speed measurement USB_FS_START slot %u errno %d", slot, errno);
        return -1;
    }
    while (!g_stop && now_us() - began < 1000000u) {
        struct usb_fs_complete complete = {0};
        if (ioctl(fd, USB_FS_COMPLETE, &complete)) {
            int saved = errno;
            if (saved != EBUSY && saved != EINTR) {
                log_line("speed measurement USB_FS_COMPLETE errno %d", saved);
                return -1;
            }
            usleep(100);
            continue;
        }
        uint64_t elapsed = now_us() - began;
        if (complete.ep_index != slot || g_eps[slot].status || g_eps[slot].aFrames != s->frames) {
            log_line("speed measurement invalid completion: slot %u expected %u status %d frames %u/%u",
                     complete.ep_index, slot, g_eps[slot].status, g_eps[slot].aFrames, s->frames);
            return -1;
        }
        for (unsigned n = 0; n < s->frames; n++)
            if (g_lengths[slot][n] > s->packet ||
                (!(f->endpoint & 0x80) && g_lengths[slot][n] != s->packet)) {
                log_line("speed measurement invalid packet %u length %u/%u",
                         n, g_lengths[slot][n], s->packet);
                return -1;
            }
        double average = (double)elapsed / s->frames;
        unsigned hs_us = 125u << (f->interval - 1);
        // At bInterval=1: <=350 us means HS, >=600 us means FS.
        // Scale the HS expectation for other intervals. Overlap (notably HS
        // bInterval=4 versus FS) cannot identify speed and must fail closed.
        int high = average >= hs_us * 0.6 && average <= hs_us + 225u;
        int full = average >= 600.0 && average <= 1400.0;
        log_line("speed measurement EP %02x: %u frames %llu us total, %.1f us/frame, bInterval %u (HS expected %u us, FS 1000 us)",
                 f->endpoint, s->frames, (unsigned long long)elapsed, average, f->interval, hs_us);
        if (high == full) {
            log_line("speed measurement ambiguous/out of range; refusing geometry (HS match %d FS match %d)", high, full);
            return -1;
        }
        *speed = high ? USB_SPEED_HIGH : USB_SPEED_FULL;
        log_line("measured speed %u (%s)", *speed, high ? "high" : "full");
        return 0;
    }
    log_line("speed measurement %s", g_stop ? "interrupted" : "timed out after 1s");
    return -1;
}

static int submit(int fd, unsigned slot, struct stream_slot *s, uint64_t *queued)
{
    const struct uac_format *f = s->format;
    s->tone_samples = 0;
    for (unsigned n = 0; n < s->frames; n++) {
        g_pointers[slot][n] = g_buffer[slot][n];
        g_lengths[slot][n] = s->packet;
        if (!(f->endpoint & 0x80)) {
            uint8_t *p = g_buffer[slot][n];
            for (unsigned k = 0; k < s->samples; k++, (*queued)++) {
                int32_t sample = *queued < TONE_SAMPLES ? g_tone[*queued % 48] : 0;
                s->tone_samples += *queued < TONE_SAMPLES;
                uint32_t value = (uint32_t)sample << (f->subslot * 8 - 16);
                for (unsigned ch = 0; ch < f->channels; ch++, p += f->subslot)
                    put_le(p, value, f->subslot);
            }
        }
    }
    g_eps[slot] = (struct usb_fs_endpoint){.ppBuffer = g_pointers[slot],
        .pLength = g_lengths[slot], .nFrames = s->frames, .timeout = 250,
        .flags = USB_FS_FLAG_SINGLE_SHORT_OK | USB_FS_FLAG_MULTI_SHORT_OK};
    struct usb_fs_start start = {.ep_index = (uint8_t)slot};
    if (ioctl(fd, USB_FS_START, &start)) {
        log_line("USB_FS_START slot %u errno %d", slot, errno);
        return -1;
    }
    s->busy = 1;
    s->submitted = now_ms();
    return 0;
}

static void report(unsigned seconds, struct counters *c)
{
    log_line("t=%us packets OK OUT/IN %llu/%llu errors OUT/IN %llu/%llu bytes OUT/IN %llu/%llu mic RMS %.1f peak %u samples %llu",
             seconds, (unsigned long long)c->packets[0], (unsigned long long)c->packets[1],
             (unsigned long long)c->errors[0], (unsigned long long)c->errors[1],
             (unsigned long long)c->bytes[0], (unsigned long long)c->bytes[1],
             c->samples ? sqrt(c->squares / c->samples) : 0, c->peak, (unsigned long long)c->samples);
    memset(c, 0, sizeof *c);
}

static int save_wav(const uint8_t *pcm, uint32_t bytes)
{
    uint8_t header[44] = {0};
    memcpy(header, "RIFF", 4); put_le(header + 4, bytes + 36, 4);
    memcpy(header + 8, "WAVEfmt ", 8); put_le(header + 16, 16, 4);
    put_le(header + 20, 1, 2); put_le(header + 22, 1, 2);
    put_le(header + 24, RATE, 4); put_le(header + 28, RATE * 2, 4);
    put_le(header + 32, 2, 2); put_le(header + 34, 16, 2);
    memcpy(header + 36, "data", 4); put_le(header + 40, bytes, 4);
    FILE *file = fopen(WAV_PATH, "wb");
    if (!file) {
        log_line("open WAV errno %d", errno);
        return -1;
    }
    int failed = fwrite(header, 1, sizeof header, file) != sizeof header;
    if (!failed)
        failed = fwrite(pcm, 1, bytes, file) != bytes;
    if (fclose(file))
        failed = 1;
    log_line("WAV %s: %s %u bytes %.3fs (received PCM; missing packets omitted)",
             WAV_PATH, failed ? "failed" : "saved", bytes, bytes / 96000.0);
    return failed ? -1 : 0;
}

static int run_probe(void)
{
    int result = 1, fd = -1, initialized = 0;
    uint8_t detached[256] = {0}, touched[256] = {0};
    unsigned opened = 0, speed = 0, any_detached = 0;
    uint32_t mic_bytes = 0;
    uint8_t *pcm = NULL;
    struct uac_device device = {0};
    struct stream_slot slots[SLOTS] = {0};
    struct counters counts = {0};
    g_log = fopen(LOG_PATH, "w");
    if (!g_log) {
        log_line("open log errno %d", errno);
        return 1;
    }
    signal(SIGTERM, stop_signal);
    signal(SIGINT, stop_signal);
    notify("USB audio probe: 4s tone, microphone recorded for 10s from the start. Talk after the beep.");
    log_line("start: 48000 Hz, 1 kHz -12 dBFS tone; watchdog 15s; HID interfaces excluded");
    if (unlink(WAV_PATH) && errno != ENOENT) {
        log_line("remove old WAV errno %d", errno);
        goto cleanup;
    }
    fd = scan(&device, &speed);
    if (fd < 0)
        goto cleanup;
    describe("playback", &device.playback);
    describe("capture", &device.capture);
    if (!device.playback.present && !device.capture.present)
        goto cleanup;
    if (device.playback.present && device.capture.present &&
        device.playback.interface_index == device.capture.interface_index) {
        log_line("shared playback/capture streaming interface unsupported");
        goto cleanup;
    }
    if (device.capture.present && !(pcm = malloc(MIC_SAMPLES * 2)))
        goto cleanup;
    for (unsigned i = 0; i < 48; i++)
        g_tone[i] = (int16_t)(8230.0 * sin(6.283185307179586 * i / 48));
    // Speed may be unknown until an opened endpoint's timing is measured.
    for (unsigned slot = 0; slot < SLOTS; slot++) {
        const struct uac_format *f = slot < 2 ? &device.playback : &device.capture;
        if (!f->present)
            continue;
        slots[slot].format = f;
        if (!f->packet_capacity || f->packet_capacity > STRIDE) {
            log_line("EP %02x invalid packet capacity %u", f->endpoint, f->packet_capacity);
            goto cleanup;
        }
    }
    for (unsigned i = 0; i < device.interface_count; i++) {
        if (!device.interface_kind[i])
            continue;
        int index = (int)i;
        int active = checked_ioctl(fd, USB_IFACE_DRIVER_ACTIVE, &index, "USB_IFACE_DRIVER_ACTIVE");
        int saved = errno;
        log_line("audio interface %u index %u kind %u driver %s", device.interface_number[i], i,
                 device.interface_kind[i], active ? "absent" : "active");
        if (active && saved != ENXIO)
            goto cleanup;
        if (!active) {
            if (checked_ioctl(fd, USB_IFACE_DRIVER_DETACH, &index, "USB_IFACE_DRIVER_DETACH"))
                goto cleanup;
            detached[i] = 1;
            any_detached = 1;
        }
    }
    for (unsigned i = 0; i < device.interface_count; i++) {
        if (device.interface_kind[i] == 2) {
            if (device.zero_alt[i] == UAC_NONE) {
                log_line("audio interface %u has no alt 0", device.interface_number[i]);
                goto cleanup;
            }
            touched[i] = 1; // A failed alt ioctl may still have changed device state.
            if (set_alt(fd, i, device.zero_alt[i]))
                goto cleanup;
        }
    }
    const struct uac_format *formats[] = {&device.playback, &device.capture};
    for (unsigned n = 0; n < 2; n++) {
        const struct uac_format *f = formats[n];
        if (f->present && f->version == 0x200 && clock_rate(fd, f))
            goto cleanup;
    }
    for (unsigned n = 0; n < 2; n++) {
        const struct uac_format *f = formats[n];
        if (f->present && (set_alt(fd, f->interface_index, f->alt_index) ||
                          (f->version < 0x200 && endpoint_rate(fd, f))))
            goto cleanup;
    }
    struct usb_fs_init init = {.pEndpoints = g_eps, .ep_index_max = SLOTS};
    if (checked_ioctl(fd, USB_FS_INIT, &init, "USB_FS_INIT"))
        goto cleanup;
    initialized = 1;
    // No USB_FS_MAX_FRAMES_PRE_SCALE: max_frames is a literal packet count.
    // FreeBSD 11 usb_transfer.c uses fps_shift=bInterval-1 (capped at 3) for HS.
    // usb_generic.c copies per-frame user pointers into one kernel isoc buffer;
    // COMPLETE offsets advance by requested lengths, not returned short lengths.
    for (unsigned slot = 0; slot < SLOTS; slot++) {
        struct stream_slot *s = &slots[slot];
        if (!s->format)
            continue;
        struct usb_fs_open op = {.ep_index = (uint8_t)slot, .ep_no = s->format->endpoint,
            .max_frames = FRAMES, .max_bufsize = FRAMES * s->format->packet_capacity};
        if (checked_ioctl(fd, USB_FS_OPEN, &op, "USB_FS_OPEN"))
            goto cleanup;
        opened |= 1u << slot;
        log_line("slot %u EP %02x USB_FS_OPEN max_frames %u max_packet_length %u max_bufsize %u",
                 slot, op.ep_no, op.max_frames, op.max_packet_length, op.max_bufsize);
        s->frames = op.max_frames;
        s->packet = s->format->packet_capacity;
        if (!s->frames || s->frames > FRAMES || op.max_packet_length < s->format->packet_capacity ||
            op.max_bufsize < s->frames * s->packet)
            goto cleanup;
    }
    unsigned timing_slot = device.playback.present ? 0 : 2;
    if (speed == USB_SPEED_VARIABLE && measure_speed(fd, timing_slot, &slots[timing_slot], &speed))
        goto cleanup;
    for (unsigned slot = 0; slot < SLOTS; slot++) {
        struct stream_slot *s = &slots[slot];
        if (!s->format)
            continue;
        if (geometry(s->format, speed, &s->samples))
            goto cleanup;
        s->packet = slot < 2 ? s->samples * s->format->channels * s->format->subslot :
                              s->format->packet_capacity;
    }
    uint64_t queued = 0, tone_done = 0, tone_ok = 0, output_bytes = 0, input_bytes = 0;
    unsigned transfer_errors = 0;
    uint64_t start = now_ms(), last_log = start, capture_start = 0;
    int capturing = 1; // mic runs with the tone, as the real headset path will
    if (capturing)
        capture_start = start;
    for (unsigned slot = 0; slot < SLOTS; slot++)
        if (slots[slot].format && (slot < 2 || capturing) && submit(fd, slot, &slots[slot], &queued))
            goto cleanup;
    while (!g_stop && now_ms() - start < 11000) {
        uint64_t now = now_ms();
        if (!capturing && tone_done >= TONE_SAMPLES) {
            if (!device.capture.present)
                break;
            log_line("tone complete; recording microphone while sending silence");
            capturing = 1;
            capture_start = now;
            for (unsigned slot = 2; slot < SLOTS; slot++)
                if (submit(fd, slot, &slots[slot], &queued))
                    goto cleanup;
        }
        if (capturing && (now - capture_start >= 10000 || mic_bytes == MIC_SAMPLES * 2))
            break;
        for (unsigned slot = 0; slot < SLOTS; slot++)
            if (slots[slot].busy && now - slots[slot].submitted > (slots[slot].completed ? 1000u : 3000u)) {
                log_line("stream stalled slot %u", slot);
                goto cleanup;
            }
        struct usb_fs_complete complete = {0};
        if (ioctl(fd, USB_FS_COMPLETE, &complete)) {
            int saved = errno;
            if (saved != EBUSY && saved != EINTR) {
                log_line("USB_FS_COMPLETE errno %d", saved);
                goto cleanup;
            }
            usleep(500);
        } else {
            unsigned slot = complete.ep_index;
            if (slot >= SLOTS || !slots[slot].busy) {
                log_line("unexpected completion slot %u", slot);
                goto cleanup;
            }
            struct stream_slot *s = &slots[slot];
            const struct uac_format *f = s->format;
            unsigned input = slot >= 2;
            s->busy = 0;
            if (!s->completed++)
                log_line("slot %u first completion %llu ms after submit", slot,
                         (unsigned long long)(now_ms() - s->submitted));
            if (g_eps[slot].status) {
                counts.errors[input] += s->frames;
                transfer_errors++;
                if (!input)
                    tone_done += s->tone_samples;
                log_line("USB_FS_COMPLETE slot %u status %d aFrames %u", slot,
                         g_eps[slot].status, g_eps[slot].aFrames);
                if (++s->errors >= 8)
                    goto cleanup;
            } else {
                s->errors = 0;
                unsigned actual = g_eps[slot].aFrames;
                if (actual > s->frames)
                    goto cleanup;
                counts.errors[input] += s->frames - actual;
                transfer_errors += actual != s->frames;
                if (!input && actual != s->frames) {
                    log_line("short OUT completion %u/%u packets", actual, s->frames);
                    goto cleanup;
                }
                for (unsigned n = 0; n < actual; n++) {
                    unsigned bytes = g_lengths[slot][n];
                    if (bytes > s->packet || bytes % (f->channels * f->subslot) ||
                        (!input && bytes != s->packet)) {
                        log_line("invalid packet slot %u frame %u length %u", slot, n, bytes);
                        goto cleanup;
                    }
                    counts.packets[input]++;
                    counts.bytes[input] += bytes;
                    if (!input) {
                        output_bytes += bytes;
                        continue;
                    }
                    input_bytes += bytes;
                    for (unsigned p = 0; p < bytes && mic_bytes < MIC_SAMPLES * 2;
                         p += f->channels * f->subslot) {
                        int32_t mono = 0;
                        for (unsigned ch = 0; ch < f->channels; ch++) {
                            uint32_t v = uac_le(g_buffer[slot][n] + p + ch * f->subslot, f->subslot);
                            int32_t sample = (int32_t)(v >> (f->subslot * 8 - 16));
                            mono += sample >= 32768 ? sample - 65536 : sample;
                        }
                        mono /= f->channels;
                        put_le(pcm + mic_bytes, (uint32_t)mono, 2);
                        mic_bytes += 2;
                        unsigned magnitude = (unsigned)(mono < 0 ? -mono : mono);
                        counts.squares += (double)mono * mono;
                        counts.samples++;
                        if (magnitude > counts.peak)
                            counts.peak = magnitude;
                    }
                }
                if (!input) {
                    tone_done += s->tone_samples;
                    tone_ok += s->tone_samples;
                }
            }
            if (submit(fd, slot, s, &queued))
                goto cleanup;
        }
        if (now_ms() - last_log >= 1000) {
            report((unsigned)((now_ms() - start) / 1000), &counts);
            last_log = now_ms();
        }
    }
    report((unsigned)((now_ms() - start) / 1000), &counts);
    log_line("summary: OUT %llu bytes IN %llu bytes tone %llu/%u samples mono %u/%u samples wall %llu ms",
             (unsigned long long)output_bytes, (unsigned long long)input_bytes,
             (unsigned long long)tone_ok, device.playback.present ? TONE_SAMPLES : 0,
             mic_bytes / 2, device.capture.present ? MIC_SAMPLES : 0,
             (unsigned long long)(now_ms() - start));
    result = g_stop || transfer_errors || (device.playback.present && tone_ok < TONE_SAMPLES) ||
             (device.capture.present && mic_bytes < MIC_SAMPLES * 2 * 95 / 100);

cleanup:
    // USB_SET_ALTINTERFACE implicitly calls ugen_fs_uninit in upstream FreeBSD.
    // Stop/close/uninit explicitly first, then select alt 0 on audio interfaces.
    for (unsigned slot = 0; slot < SLOTS; slot++)
        if (opened & (1u << slot)) {
            struct usb_fs_stop stop = {.ep_index = (uint8_t)slot};
            if (checked_ioctl(fd, USB_FS_STOP, &stop, "USB_FS_STOP"))
                result = 1;
        }
    for (unsigned slot = 0; slot < SLOTS; slot++)
        if (opened & (1u << slot)) {
            struct usb_fs_close close_ep = {.ep_index = (uint8_t)slot};
            if (checked_ioctl(fd, USB_FS_CLOSE, &close_ep, "USB_FS_CLOSE"))
                result = 1;
        }
    if (initialized) {
        struct usb_fs_uninit uninit = {0};
        if (checked_ioctl(fd, USB_FS_UNINIT, &uninit, "USB_FS_UNINIT"))
            result = 1;
    }
    for (unsigned i = 0; i < device.interface_count; i++)
        if (touched[i] && set_alt(fd, i, device.zero_alt[i]))
            result = 1;
    if (any_detached) {
        for (unsigned i = 0; i < device.interface_count; i++)
            if (detached[i])
                log_line("handback detached interface %u/index %u", device.interface_number[i], i);
        int zero = 0;
        // Detach inhibits reattach until a configuration event. Re-enumeration
        // restores the complete device, including incidental HID reconnect.
        if (checked_ioctl(fd, USB_DEVICEENUMERATE, &zero, "USB_DEVICEENUMERATE handback")) {
            log_line("handback failed; unplug/replug USB audio device");
            result = 1;
        } else
            log_line("handback requested; kernel reattachment not verified");
    } else if (fd >= 0)
        log_line("no kernel drivers detached; leaving audio at alt 0 without re-enumeration");
    if (fd >= 0 && close(fd)) {
        log_line("close ugen errno %d", errno);
        result = 1;
    }
    if (mic_bytes && save_wav(pcm, mic_bytes))
        result = 1;
    free(pcm);
    log_line("done result %d captured %u bytes%s", result, mic_bytes, result && mic_bytes ? " (partial)" : "");
    notify(result ? "USB audio probe failed/partial. Check usb-audio-probe.log; replug if needed."
                  : "USB audio probe finished. Check log and microphone WAV (if present).");
    fclose(g_log);
    g_log = NULL;
    return result;
}

int main(void)
{
    if (mkdir(PROBE_DIR, 0755) && errno != EEXIST) {
        log_line("mkdir %s errno %d", PROBE_DIR, errno);
        return 1;
    }
    if (mkdir(PROBE_DIR "/logs", 0700) && errno != EEXIST) return 1;
    pid_t child = fork();
    if (child < 0) {
        log_line("watchdog fork errno %d; probe not started", errno);
        return 1;
    }
    if (!child)
        _exit(run_probe());
    uint64_t start = now_ms();
    int status = 0, terminated = 0;
    for (;;) {
        pid_t rc = waitpid(child, &status, WNOHANG);
        if (rc == child)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        if (rc < 0 && errno != EINTR)
            return 1;
        uint64_t elapsed = now_ms() - start;
        if (!terminated && elapsed >= WATCHDOG_MS - 2000) {
            if (kill(child, SIGTERM))
                log_line("watchdog SIGTERM errno %d", errno);
            terminated = 1;
        }
        if (elapsed >= WATCHDOG_MS) {
            g_log = fopen(LOG_PATH, "a");
            log_line("watchdog 15s: hard stop; cleanup/handback may be incomplete; unplug/replug audio device");
            if (kill(child, SIGKILL))
                log_line("watchdog SIGKILL errno %d", errno);
            // Never block the watchdog on a worker stuck inside a kernel ioctl.
            if (waitpid(child, &status, WNOHANG) < 0 && errno != EINTR)
                log_line("watchdog reap errno %d", errno);
            notify("USB audio probe timed out. Unplug/replug audio device; check log.");
            if (g_log)
                fclose(g_log);
            return 1;
        }
        usleep(10000);
    }
}
