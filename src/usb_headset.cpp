// SPDX-License-Identifier: AGPL-3.0-or-later
// USB audio: one worker owns discovery, controls, streaming and teardown.
#include "usb_headset.h"
#ifdef __PROSPERO__
#include "usb_headset_audio.h"
#include "call_mix.h"
#include "headset_volume.h"
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <vector>
extern "C" {
#include "game_audio.h"
#include "log.h"
#include "prefs.h"
#include "voice.h"
#include "voice_audio.h"
}

namespace {
constexpr unsigned kSlots = 4;
std::mutex g_mutex;
std::condition_variable g_finished;
std::vector<usb_headset_device> g_status;
std::atomic<bool> g_stop{false};
bool g_started = false, g_done = false;

uint64_t now_us()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
uint64_t now_ms() { return now_us() / 1000; }
const char *speed_name(usb_audio_speed s) { return s == USB_AUDIO_HIGH ? "high" : s == USB_AUDIO_FULL ? "full" : "unknown"; }
bool unplug_error(int e) { return e == ENXIO || e == ENODEV || e == EIO; }

struct Device {
    usb_headset_device status{};
    uac_device desc{};
    usb_audio_speed speed = USB_AUDIO_UNKNOWN;
    int kernel = -1;
    unsigned retries = 0;
    uint64_t retry_at = 0;
    bool exhausted = false, handback_failed = false;
    uint32_t plugtime = 0;
    char serial[128]{};
    usb_device_port_path port{};
    bool port_known = false;
    std::vector<uint8_t> descriptors;
};

// Ownership includes AC parents, not incidental HID/MIDI interfaces.
int kernel_state(int fd, const uac_device& d)
{
    bool unknown = false, attached = false, found = false;
    for (unsigned i = 0; i < d.interface_count; i++) {
        if (d.interface_kind[i] != 1 && d.interface_kind[i] != 2) continue;
        found = true;
        int index = (int)i;
        if (!ioctl(fd, USB_IFACE_DRIVER_ACTIVE, &index)) attached = true;
        else if (errno != ENXIO) unknown = true;
    }
    return attached ? 1 : unknown || !found ? -1 : 0;
}

int control(int fd, uint8_t type, uint8_t request, uint16_t value, uint16_t index,
            uint8_t *data, uint16_t length)
{
    usb_ctl_request c{};
    c.ucr_data = data;
    c.ucr_request.bmRequestType = type;
    c.ucr_request.bRequest = request;
    USETW(c.ucr_request.wValue, value);
    USETW(c.ucr_request.wIndex, index);
    USETW(c.ucr_request.wLength, length);
    if (ioctl(fd, USB_DO_REQUEST, &c)) return -1;
    if ((type & 0x80) && c.ucr_actlen != length) { errno = EPROTO; return -1; }
    return 0;
}
void put_le(uint8_t *p, uint32_t v, unsigned bytes)
{
    for (unsigned n = 0; n < bytes; n++) p[n] = (uint8_t)(v >> (8*n));
}

void product_name(int fd, uint8_t index, char *out, size_t cap)
{
    if (!index) return;
    uint8_t s[256]{};
    // No short-OK flag: first request the length, then exactly that many bytes.
    if (control(fd, 0x80, 6, 0x0300 | index, 0x0409, s, 2) || s[0] <= 2) return;
    const unsigned len = s[0];
    if (control(fd, 0x80, 6, 0x0300 | index, 0x0409, s, (uint16_t)len) || s[1] != 3) return;
    size_t n = 0;
    for (unsigned i = 2; i + 1 < len && n + 1 < cap; i += 2)
        out[n++] = s[i+1] || s[i] < 0x20 || s[i] > 0x7e ? '?' : (char)s[i];
    out[n] = 0;
}

bool read_device(int fd, const std::string& node, Device& d)
{
    usb_device_descriptor ident{};
    int config = -1;
    bool audio = false;
    do {
        // USB_GET_DEVICEINFO is ENOTTY on PS5; identity comes from this descriptor.
        if (ioctl(fd, USB_GET_DEVICE_DESC, &ident)) break;
        d.status.vid = UGETW(ident.idVendor);
        d.status.pid = UGETW(ident.idProduct);
        if (!usb_audio_inventory_visible(d.status.vid, d.status.pid)) break;
        if (ioctl(fd, USB_GET_CONFIG, &config) || config < 0 || config >= 255) break;
        std::vector<uint8_t> bytes(65535);
        usb_gen_descriptor desc{};
        desc.ugd_data = bytes.data();
        desc.ugd_maxlen = (uint16_t)bytes.size();
        desc.ugd_config_index = (uint8_t)config;
        d.speed = UGETW(ident.bcdUSB) < 0x0200 ? USB_AUDIO_FULL : USB_AUDIO_UNKNOWN;
        if (ioctl(fd, USB_GET_FULL_DESC, &desc) || usb_audio_parse(bytes.data(), desc.ugd_actlen, &d.desc, d.speed) <= 0) break;
        d.descriptors.assign(bytes.begin(), bytes.begin() + desc.ugd_actlen);
        audio = true;
        d.status.uac_version = d.desc.version;
        // Unsupported alternates still belong in the stage-B inventory.
        if (!d.status.uac_version) {
            bool ac = false;
            for (size_t off = 9; off < desc.ugd_actlen; off += bytes[off]) {
                const uint8_t *p = bytes.data() + off;
                if (p[1] == 4) ac = p[5] == 1 && p[6] == 1;
                else if (ac && p[1] == 0x24 && p[0] >= 5 && p[2] == 1) {
                    d.status.uac_version = uac_le16(p + 3);
                    break;
                }
            }
        }
        snprintf(d.status.node, sizeof d.status.node, "%s", node.c_str());
        snprintf(d.status.name, sizeof d.status.name, "USB audio %04x:%04x", d.status.vid, d.status.pid);
        product_name(fd, ident.iProduct, d.status.name, sizeof d.status.name);
        product_name(fd, ident.iSerialNumber, d.serial, sizeof d.serial);
        d.port_known = !ioctl(fd, USB_GET_DEV_PORT_PATH, &d.port) &&
            d.port.udp_port_level > 0 && d.port.udp_port_level <= USB_DEVICE_PORT_PATH_MAX;
        if (ioctl(fd, USB_GET_PLUGTIME, &d.plugtime)) d.plugtime = 0;
        d.kernel = kernel_state(fd, d.desc);
        d.status.kernel_driver_attached = d.kernel > 0;
        d.status.can_play = usb_audio_can_play(&d.desc);
        d.status.can_record = usb_audio_can_record(&d.desc);
    } while (false);
    return audio;
}

// busy: another opener (e.g. the Bluetooth/DualSense search) holds the node.
bool inspect(const std::string& node, Device& d, bool& busy)
{
    int fd = open(node.c_str(), O_RDWR | O_NONBLOCK);
    busy = fd < 0;
    if (fd < 0) return false;
    bool audio = read_device(fd, node, d);
    close(fd);
    return audio;
}

bool same_identity(const Device& a, const Device& b)
{
    return a.status.vid == b.status.vid && a.status.pid == b.status.pid &&
           (!a.serial[0] || !strcmp(a.serial, b.serial)) &&
           (!a.port_known || (b.port_known && a.port.udp_bus == b.port.udp_bus &&
            a.port.udp_port_level == b.port.udp_port_level &&
            !memcmp(a.port.udp_port_no, b.port.udp_port_no, a.port.udp_port_level)));
}
bool possibly_same_identity(const Device& a, const Device& b)
{
    // A failed optional identity query must not bypass the replug lockout.
    Device candidate = b;
    if (!candidate.serial[0]) snprintf(candidate.serial, sizeof candidate.serial, "%s", a.serial);
    if (!candidate.port_known) { candidate.port = a.port; candidate.port_known = a.port_known; }
    return same_identity(a, candidate);
}
bool ugen_names(std::vector<std::string>& names);

enum usb_audio_lease_action lease_action(const Device& d, int mode, int vid, int pid)
{
    return usb_audio_lease_action(mode, d.status.vid == vid && d.status.pid == pid,
        d.kernel, voice_wanted(), d.handback_failed,
        d.status.vid == 0x054c); // never lease any Sony device
}

struct Slot {
    const uac_format *format = nullptr;
    struct usb_audio_geometry geometry{};
    uint8_t buffer[USB_AUDIO_PACKETS][USB_AUDIO_STRIDE]{};
    void *pointers[USB_AUDIO_PACKETS]{};
    uint32_t lengths[USB_AUDIO_PACKETS]{};
    unsigned packets = 0, packet_bytes = 0, errors = 0;
    uint64_t submitted = 0, refill_due = 0;
    bool busy = false;
};
struct Counters {
    uint64_t ok[2]{}, errors[2]{}, underruns = 0, call = 0, mic_samples = 0;
    double squares = 0;
    unsigned peak = 0;
    uint64_t primed = 0, clipped = 0, refill_us = 0;
    unsigned queue_min = UINT32_MAX, queue_max = 0;
    double output_peak = 0;
};

class Stream {
  public:
    usb_headset_device device{};
    bool dead = false;
    usb_audio_speed speed = USB_AUDIO_UNKNOWN;
    unsigned recoveries = 0;
    bool leased = false, call_scoped = false;
    Device identity{}; // Updated by handback rediscovery, including a changed ugen name.
    bool handback_seen = false;

    bool open_device(Device& d)
    {
        identity = d;
        device = d.status;
        formats = d.desc;
        formats.playback.present = device.can_play;
        formats.capture.present = device.can_record;
        speed = d.speed;
        recoveries = d.retries;
        fd = ::open(device.node, O_RDWR | O_NONBLOCK);
        if (fd < 0) { dead = unplug_error(errno); return false; }
        // Re-read identity, connection generation and descriptors on this exact fd.
        Device fresh;
        if (!read_device(fd, device.node, fresh) || !same_identity(d, fresh) ||
            (d.plugtime && fresh.plugtime && d.plugtime != fresh.plugtime) ||
            memcmp(&d.desc, &fresh.desc, sizeof d.desc)) {
            LOG("USB audio %s: reopen identity/descriptors changed", device.name);
            dead = true;
            return false;
        }
        identity = fresh;
        d.kernel = fresh.kernel;
        d.status.kernel_driver_attached = d.kernel > 0;
        const char *reason = usb_audio_policy_reason(prefs_get("usb_headset"), prefs_get("usb_headset_vid"),
                                                     prefs_get("usb_headset_pid"), device.vid, device.pid,
                                                     &d.desc, d.kernel);
        d.status.eligible = !*reason;
        if (*reason) {
            snprintf(d.status.reason, sizeof d.status.reason, "%s", reason);
            return false;
        }
        if (lease_action(d, prefs_get("usb_headset"), prefs_get("usb_headset_vid"),
                         prefs_get("usb_headset_pid")) == USB_AUDIO_RELEASE) return false;
        call_scoped = d.kernel > 0;
        // When possible, time an alternate that fits both speeds. An HS-only
        // best format must not prevent measuring an FS device's S16 fallback.
        struct usb_audio_geometry probe_geometry{};
        if (speed == USB_AUDIO_UNKNOWN && formats.playback.present &&
            !usb_audio_geometry(&formats.playback, USB_AUDIO_FULL, &probe_geometry)) {
            uac_device probe{};
            if (usb_audio_parse(fresh.descriptors.data(), fresh.descriptors.size(), &probe, USB_AUDIO_FULL) <= 0) return false;
            probe.capture.present = device.can_record;
            if (probe.playback.present && !*usb_audio_reason(&probe)) formats = probe;
        }
        if (call_scoped && !takeover()) return false;
        // Measure first, then reselect with the actual bus geometry if necessary.
        for (unsigned attempt = 0; attempt < 2; attempt++) {
            for (unsigned i = 0; i < kSlots; i++) {
                const uac_format *f = i < 2 ? &formats.playback : &formats.capture;
                slots[i].format = f->present ? f : nullptr;
            }
            const uac_format *directions[] = {&formats.playback, &formats.capture};
            for (const uac_format *f : directions) {
                if (!f->present) continue;
                touched[f->interface_index] = true;
                if (!alt(f->interface_index, formats.zero_alt[f->interface_index])) return false;
            }
            for (const uac_format *f : directions)
                if (f->present && f->version == 0x200 && !clock_rate(*f)) return false;
            // UAC1 endpoint frequency control is available after choosing the alternate.
            for (const uac_format *f : directions)
                if (f->present && (!alt(f->interface_index, f->alt_index) ||
                                  (f->version < 0x200 && !endpoint_rate(*f)))) return false;
            usb_fs_init init{};
            init.pEndpoints = endpoints;
            init.ep_index_max = kSlots;
            if (!io(USB_FS_INIT, &init)) return false;
            initialized = true;
            for (unsigned i = 0; i < kSlots; i++) {
                Slot& s = slots[i];
                if (!s.format) continue;
                usb_fs_open op{};
                op.ep_index = (uint8_t)i;
                op.ep_no = s.format->endpoint;
                op.max_frames = USB_AUDIO_PACKETS; // literal packet count; never PRE_SCALE
                op.max_bufsize = USB_AUDIO_PACKETS * s.format->packet_capacity;
                if (!io(USB_FS_OPEN, &op)) return false;
                opened |= 1u << i;
                if (op.max_frames < USB_AUDIO_PACKETS || op.max_packet_length < s.format->packet_capacity ||
                    op.max_bufsize < USB_AUDIO_PACKETS * s.format->packet_capacity) return false;
            }
            if (speed == USB_AUDIO_UNKNOWN && !measure_speed()) return false;
            uac_device selected{};
            if (usb_audio_parse(fresh.descriptors.data(), fresh.descriptors.size(), &selected, speed) <= 0) return false;
            selected.capture.present = device.can_record;
            if (memcmp(&selected.playback, &formats.playback, sizeof selected.playback)) {
                if (attempt || !selected.playback.present || *usb_audio_reason(&selected)) return false;
                for (unsigned i = 0; i < kSlots; i++)
                    if (opened & (1u << i)) {
                        usb_fs_close c{}; c.ep_index = (uint8_t)i;
                        if (!io(USB_FS_CLOSE, &c)) return false;
                    }
                opened = 0;
                usb_fs_uninit u{};
                if (!io(USB_FS_UNINIT, &u)) return false;
                initialized = false;
                if (formats.playback.present && !alt(formats.playback.interface_index,
                                                    formats.zero_alt[formats.playback.interface_index])) return false;
                formats = selected;
                if (call_scoped && !takeover()) return false;
                continue;
            }
            for (Slot& s : slots) {
                if (!s.format) continue;
                if (!usb_audio_geometry(s.format, speed, &s.geometry)) return false;
                s.packets = s.geometry.packets;
                s.packet_bytes = (s.format->endpoint & 0x80) ? s.format->packet_capacity : s.geometry.bytes;
            }
            break;
        }
        scheduled[0] = scheduled[1] = 0;
        if (formats.playback.present) {
            game_id = ga_acquire(); // no game capture for a mic-only device
            if (game_id < 0) LOG("USB audio %s: no game capture reader available; continuing with call audio", device.name);
        }
        vau_ext_app_speaker(VAU_EXT_USB, !formats.playback.present);
        vau_ext_app_mic(VAU_EXT_USB, !formats.capture.present);
        vau_ext_acquire(VAU_EXT_USB);
        acquired = true;
        mixer.reset();
        LOG("USB audio %s: open %04x:%04x UAC %04x measured speed %s; OUT EP %02x %uch %ubit/%ubyte interval %u %u packets/8ms; IN EP %02x %uch %ubit/%ubyte interval %u %u packets/8ms; recoveries %u",
            device.name, device.vid, device.pid, device.uac_version, speed_name(speed),
            formats.playback.endpoint, formats.playback.channels, formats.playback.bits, formats.playback.subslot,
            formats.playback.interval, slots[0].packets, formats.capture.endpoint, formats.capture.channels,
            formats.capture.bits, formats.capture.subslot, formats.capture.interval, slots[2].packets, recoveries);
        // Prepare every buffer before starting either direction: game/voice locks
        // must not delay the first IN start after OUT has already started.
        for (unsigned i = 0; i < kSlots; i++)
            if (slots[i].format) prepare(i, false);
        last_report = now_us();
        for (unsigned i : {0u, 2u, 1u, 3u})
            if (slots[i].format && !start(i)) return false;
        return true;
    }

    bool pump()
    {
        uint64_t now = now_ms();
        for (unsigned i = 0; i < kSlots; i++)
            if (slots[i].busy && now - slots[i].submitted >= 500) {
                LOG("USB audio %s: slot %u stalled (500 ms)", device.name, i);
                return false;
            }
        usb_fs_complete complete{};
        if (ioctl(fd, USB_FS_COMPLETE, &complete)) {
            int error = errno;
            if (error != EBUSY && error != EINTR) { failed_ioctl("COMPLETE", error); return false; }
            usleep(250);
        } else {
            unsigned i = complete.ep_index;
            if (i >= kSlots || !slots[i].busy) return false;
            Slot& s = slots[i];
            s.busy = false;
            unsigned input = i >= 2;
            bool bad = endpoints[i].status || endpoints[i].aFrames != s.packets;
            if (!bad) {
                for (unsigned p = 0; p < s.packets; p++) {
                    unsigned bytes = s.lengths[p];
                    if (bytes > s.packet_bytes || bytes % (s.format->channels * s.format->subslot) ||
                        (!input && bytes != s.packet_bytes)) { bad = true; break; }
                }
            }
            if (bad) {
                counts.errors[input] += s.packets;
                if (++s.errors >= 8) {
                    LOG("USB audio %s: slot %u failed 8 consecutive transfers, status %d", device.name, i, endpoints[i].status);
                    return false;
                }
            } else {
                s.errors = 0;
                counts.ok[input] += s.packets;
                if (input) receive(s);
            }
            if (!submit(i, false)) return false;
        }
        uint64_t report_now = now_us(), elapsed = report_now - last_report;
        if (elapsed >= 5000000) {
            uint64_t expected = formats.playback.present ? elapsed * slots[0].geometry.packets / 8000 : 0;
            LOG("USB audio %s: speed %s window %.1f ms OUT expected/delivered %llu/%llu IN %llu err %llu/%llu refill max %.2f ms game queue min/max %.1f/%.1f ms primed/zero-filled %llu/%llu frames call %llu frames pre-encode %.2f dBFS clipped %llu volume %d mic RMS %.1f peak %u recoveries %u",
                device.name, speed_name(speed), elapsed / 1000.0, (unsigned long long)expected,
                (unsigned long long)counts.ok[0], (unsigned long long)counts.ok[1],
                (unsigned long long)counts.errors[0], (unsigned long long)counts.errors[1],
                counts.refill_us / 1000.0, counts.queue_min == UINT32_MAX ? 0 : counts.queue_min / 48.0,
                counts.queue_max / 48.0, (unsigned long long)counts.primed,
                (unsigned long long)counts.underruns, (unsigned long long)counts.call,
                counts.output_peak > 0 ? 20 * log10(counts.output_peak) : -INFINITY,
                (unsigned long long)counts.clipped, prefs_get("headset_volume"),
                counts.mic_samples ? sqrt(counts.squares / counts.mic_samples) : 0, counts.peak, recoveries);
            counts = {};
            last_report = report_now;
        }
        return true;
    }

    void close_device(bool unplugged)
    {
        // Release the call first, even if cleanup fails. Only this worker touches fd.
        if (acquired) { vau_ext_release(VAU_EXT_USB); acquired = false; }
        dead |= unplugged;
        // EIO is also a control/transfer error. A recorded detach must never lose
        // its handback obligation, even when unplug_error() classified it as dead.
        const bool cleanup = fd >= 0 && (!dead || leased);
        for (unsigned i = 0; i < kSlots && cleanup; i++)
            if (opened & (1u << i)) {
                usb_fs_stop stop{}; stop.ep_index = (uint8_t)i;
                io(USB_FS_STOP, &stop);
            }
        for (unsigned i = 0; i < kSlots && cleanup; i++)
            if (opened & (1u << i)) {
                usb_fs_close c{}; c.ep_index = (uint8_t)i;
                io(USB_FS_CLOSE, &c);
            }
        if (initialized && cleanup) { usb_fs_uninit u{}; io(USB_FS_UNINIT, &u); }
        for (unsigned i = 0; i < formats.interface_count && cleanup; i++)
            if (touched[i]) alt(i, formats.zero_alt[i]);
        uint64_t began = now_ms();
        if (leased && fd >= 0) {
            int zero = 0;
            int rc = ioctl(fd, USB_DEVICEENUMERATE, &zero), error = rc ? errno : 0;
            LOG("USB audio %s: re-enumerate rc %d errno %d (%llu ms)", device.name, rc, error,
                (unsigned long long)(now_ms() - began));
        }
        if (fd >= 0) { ::close(fd); fd = -1; }
        if (game_id >= 0) { ga_release(game_id); game_id = -1; }
        if (leased) {
            bool verified = false;
            do {
                usleep(100000);
                handback_seen = false; // Baseline only a device present at the end of verification.
                std::vector<std::string> names;
                if (!ugen_names(names)) continue;
                for (const auto& node : names) {
                    // Read the descriptor first: leave unrelated devices alone.
                    int probe = ::open(node.c_str(), O_RDWR | O_NONBLOCK);
                    if (probe < 0) continue;
                    usb_device_descriptor id{};
                    Device found;
                    bool match = !ioctl(probe, USB_GET_DEVICE_DESC, &id) &&
                        UGETW(id.idVendor) == device.vid && UGETW(id.idProduct) == device.pid &&
                        read_device(probe, node, found) && same_identity(identity, found);
                    ::close(probe);
                    if (!match) continue;
                    identity = found;
                    handback_seen = true;
                    verified = found.kernel > 0;
                    if (verified) break;
                }
            } while (!verified && now_ms() - began < 6000);
            identity.handback_failed = !verified;
            identity.exhausted = !verified;
            LOG("USB audio %s: re-enumeration %s after %llu ms", device.name,
                verified ? "verified" : "timed out", (unsigned long long)(now_ms() - began));
            LOG("USB audio %s: %s", device.name,
                verified ? "handed back to PS5" : "handback not verified");
        }
    }

  private:
    int fd = -1, game_id = -1;
    uac_device formats{};
    bool touched[256]{}, detached[256]{}, initialized = false, acquired = false;
    unsigned opened = 0;
    usb_fs_endpoint endpoints[kSlots]{};
    Slot slots[kSlots];
    CallMix mixer;
    headset_volume volume{};
    usb_audio_game_state game_state{};
    uint32_t random = 0x75ac1234u;
    Counters counts;
    float game_buf[USB_AUDIO_FRAMES * 2]{};
    int16_t call_buf[USB_AUDIO_FRAMES * 2]{};
    int16_t mic_buf[USB_AUDIO_PACKETS * (USB_AUDIO_STRIDE / 2)]{};
    uint64_t last_report = 0;
    uint64_t scheduled[2]{};

    bool takeover()
    {
        uint8_t indices[256];
        unsigned count = usb_audio_detach_list(&formats, indices);
        if (!count) return false;
        for (unsigned n = 0; n < count; n++) {
            if (g_stop || lease_action(identity, prefs_get("usb_headset"), prefs_get("usb_headset_vid"),
                                      prefs_get("usb_headset_pid")) != USB_AUDIO_TAKE) return false;
            int index = indices[n];
            // Query immediately before each detach, especially after AC has
            // released child AS drivers. These are indices, not interface numbers.
            int rc = ioctl(fd, USB_IFACE_DRIVER_ACTIVE, &index), error = rc ? errno : 0;
            LOG("USB audio %s: takeover iface %u active rc %d errno %d", device.name, indices[n], rc, error);
            if (rc) {
                if (error == ENXIO) continue;
                failed_ioctl("takeover ACTIVE", error);
                return false;
            }
            index = indices[n];
            rc = ioctl(fd, USB_IFACE_DRIVER_DETACH, &index);
            error = rc ? errno : 0;
            if (!rc) { detached[indices[n]] = true; leased = true; }
            LOG("USB audio %s: detached iface %u %s errno %d", device.name, indices[n], rc ? "failed" : "ok", error);
            if (rc) { failed_ioctl("takeover DETACH", error); return false; }
        }
        return true;
    }

    void failed_ioctl(const char *what, int error)
    {
        dead |= unplug_error(error);
        LOG("USB audio %s: %s errno %d", device.name, what, error);
    }
    bool io(unsigned long request, void *arg)
    {
        if (!ioctl(fd, request, arg)) return true;
        failed_ioctl("ioctl", errno);
        return false;
    }
    bool ctl(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t len)
    {
        if (!control(fd, type, request, value, index, data, len)) return true;
        failed_ioctl("control", errno);
        return false;
    }
    bool alt(unsigned index, unsigned setting)
    {
        usb_alt_interface a{};
        a.uai_interface_index = (uint8_t)index;
        a.uai_alt_index = (uint8_t)setting;
        return io(USB_SET_ALTINTERFACE, &a);
    }
    bool clock_rate(const uac_format& f)
    {
        for (unsigned n = 0; n < f.selectors; n++) {
            uint16_t index = (uint16_t)(f.selector_id[n] << 8) | f.control_interface;
            uint8_t pin = 0;
            if (!ctl(0xa1, 1, 0x0100, index, &pin, 1)) return false;
            if (pin != f.selector_pin[n]) {
                pin = f.selector_pin[n];
                if (!ctl(0x21, 1, 0x0100, index, &pin, 1) ||
                    !ctl(0xa1, 1, 0x0100, index, &pin, 1) || pin != f.selector_pin[n]) return false;
            }
        }
        for (unsigned n = 0; n < f.multipliers; n++) {
            uint16_t index = (uint16_t)(f.multiplier_id[n] << 8) | f.control_interface;
            uint8_t numerator[2]{}, denominator[2]{};
            if (!ctl(0xa1, 1, 0x0100, index, numerator, 2) || !ctl(0xa1, 1, 0x0200, index, denominator, 2) ||
                !uac_le16(numerator) || uac_le16(numerator) != uac_le16(denominator)) return false;
        }
        uint16_t index = (uint16_t)(f.clock_source << 8) | f.control_interface;
        uint8_t range[2 + 12 * 64]{};
        if (!ctl(0xa1, 2, 0x0100, index, range, 2)) return false;
        unsigned n = uac_le16(range);
        if (!n || n > 64 || !ctl(0xa1, 2, 0x0100, index, range, (uint16_t)(2 + 12*n)) || uac_le16(range) != n)
            return false;
        bool supported = false;
        for (unsigned i = 0; i < n; i++) {
            const uint8_t *p = range + 2 + 12*i;
            uint32_t min = uac_le(p, 4), max = uac_le(p+4, 4), step = uac_le(p+8, 4);
            supported |= min <= VAU_RATE && max >= VAU_RATE && (!step || (VAU_RATE-min) % step == 0);
        }
        if (!supported) { LOG("USB audio %s: clock %u has no 48000 Hz range", device.name, f.clock_source); return false; }
        uint8_t rate[4];
        put_le(rate, VAU_RATE, 4);
        // A descriptor-declared read-only clock cannot accept SET_CUR. Avoid
        // a STALL/EIO there, and verify its fixed rate with GET_CUR instead.
        int rc = (f.clock_controls & 3) == 1 ? 0 : control(fd, 0x21, 1, 0x0100, index, rate, 4);
        if (rc && unplug_error(errno)) { failed_ioctl("clock SET_CUR", errno); return false; }
        memset(rate, 0, sizeof rate);
        return ctl(0xa1, 1, 0x0100, index, rate, 4) && uac_le(rate, 4) == VAU_RATE;
    }
    bool endpoint_rate(const uac_format& f)
    {
        // A fixed 48 kHz endpoint with no frequency control needs no request
        // (an unsupported SET_CUR can STALL with EIO, indistinguishable from unplug).
        if (f.fixed_48000 && !f.frequency_control) return true;
        uint8_t rate[3]; put_le(rate, VAU_RATE, 3);
        if (!control(fd, 0x22, 1, 0x0100, f.endpoint, rate, 3)) return true;
        int error = errno;
        if (unplug_error(error)) { failed_ioctl("endpoint SET_CUR", error); return false; }
        return false;
    }

    void prepare(unsigned i, bool silence)
    {
        Slot& s = slots[i];
        if (i < 2 && !silence) fill_output(s);
        for (unsigned p = 0; p < s.packets; p++) {
            s.pointers[p] = s.buffer[p];
            s.lengths[p] = s.packet_bytes;
            if (silence) memset(s.buffer[p], 0, s.packet_bytes);
        }
        endpoints[i] = {};
        endpoints[i].ppBuffer = s.pointers;
        endpoints[i].pLength = s.lengths;
        endpoints[i].nFrames = s.packets;
        endpoints[i].timeout = 250;
        endpoints[i].flags = USB_FS_FLAG_SINGLE_SHORT_OK | USB_FS_FLAG_MULTI_SHORT_OK;
    }
    bool start(unsigned i)
    {
        Slot& s = slots[i];
        usb_fs_start request{}; request.ep_index = (uint8_t)i;
        s.submitted = now_ms();
        if (!io(USB_FS_START, &request)) return false;
        unsigned input = i >= 2;
        scheduled[input] = std::max(scheduled[input], now_us()) + 8000;
        s.refill_due = scheduled[input];
        s.busy = true;
        return true;
    }
    bool submit(unsigned i, bool silence)
    {
        uint64_t due = slots[i].refill_due;
        prepare(i, silence);
        if (!start(i)) return false;
        uint64_t now = now_us();
        if (i < 2 && now > due)
            counts.refill_us = std::max(counts.refill_us, now - due);
        return true;
    }
    bool measure_speed()
    {
        uint64_t began[kSlots]{};
        unsigned pending = 0;
        // Run IN with OUT even during timing: starting capture late stalled hardware.
        for (unsigned i = 0; i < kSlots; i++) {
            Slot& s = slots[i];
            if (!s.format) continue;
            s.packets = USB_AUDIO_PACKETS;
            s.packet_bytes = s.format->packet_capacity;
            prepare(i, true);
        }
        for (unsigned i : {0u, 2u, 1u, 3u}) {
            if (!slots[i].format) continue;
            began[i] = now_us();
            if (!start(i)) return false;
            pending |= 1u << i;
        }
        uint64_t deadline = now_ms() + 500;
        while (pending && !g_stop && now_ms() < deadline) {
            usb_fs_complete c{};
            if (ioctl(fd, USB_FS_COMPLETE, &c)) {
                int error = errno;
                if (error != EBUSY && error != EINTR) { failed_ioctl("measure COMPLETE", error); return false; }
                usleep(100);
                continue;
            }
            unsigned i = c.ep_index;
            if (i >= kSlots || !(pending & (1u << i)) || endpoints[i].status || endpoints[i].aFrames != USB_AUDIO_PACKETS)
                return false;
            Slot& s = slots[i];
            for (unsigned p = 0; p < s.packets; p++)
                if (s.lengths[p] > s.packet_bytes || (i < 2 && s.lengths[p] != s.packet_bytes)) return false;
            pending &= ~(1u << i);
            s.busy = false;
            if (i == (formats.playback.present ? 0u : 2u)) {
                uint64_t elapsed = now_us() - began[i];
                speed = usb_audio_measured_speed(s.format->interval, elapsed, s.packets);
                LOG("USB audio %s: measured %u packets in %llu us: %s speed", device.name, s.packets,
                    (unsigned long long)elapsed, speed_name(speed));
            }
        }
        return !pending && !g_stop && speed != USB_AUDIO_UNKNOWN;
    }
    void fill_output(Slot& s)
    {
        float *game = game_buf;
        int16_t *call = call_buf;
        const unsigned frames = s.geometry.samples * s.packets;
        memset(game, 0, frames * 2 * sizeof *game);
        memset(call, 0, frames * 2 * sizeof *call);
        int gap = 0;
        unsigned queued = ga_queued_frames(game_id, &gap);
        counts.queue_min = std::min(counts.queue_min, queued);
        counts.queue_max = std::max(counts.queue_max, queued);
        unsigned got = 0;
        bool ready = usb_audio_game_begin(&game_state, queued, gap);
        if (!ready) counts.primed += frames;
        while (ready && got < frames) {
            int discontinuity = 0;
            int n = game_id >= 0 ? ga_read2(game_id, game + got * 2, (frames-got) * 8, 0, &discontinuity) : 0;
            if (n <= 0) break; // zero-filled game must never block or silence the call
            if (discontinuity) {
                game_state = {};
                if (got || !usb_audio_game_begin(&game_state, ga_queued_frames(game_id, nullptr) + (unsigned)n / 8, 0)) {
                    got = 0;
                    break;
                }
            }
            got += (unsigned)n / 8;
        }
        usb_audio_game_end(&game_state, game, frames, got);
        queued = ga_queued_frames(game_id, nullptr);
        counts.queue_min = std::min(counts.queue_min, queued);
        counts.queue_max = std::max(counts.queue_max, queued);
        counts.underruns += frames-got;
        if (vau_ext_selected_out(VAU_EXT_USB) && voice_wanted()) {
            size_t call_frames = vau_ext_playback(VAU_EXT_USB, call, frames);
            counts.call += call_frames;
            mixer.process(game, call, frames, !call_frames);
        } else {
            mixer.reset();
            // Discard a previous call's tail while selected, matching Bluetooth.
            if (vau_ext_selected_out(VAU_EXT_USB)) vau_ext_playback(VAU_EXT_USB, call, frames);
        }
        headset_volume_apply_float(&volume, game, frames, 2, prefs_get("headset_volume"));
        for (unsigned n = 0; n < frames; n++)
            for (unsigned ch = 0; ch < s.format->channels; ch++) {
                double sample = s.format->channels == 1 ? ((double)game[2*n] + game[2*n+1]) * 0.5 : game[2*n+ch];
                double peak = fabs(sample);
                if (isfinite(peak)) {
                    counts.output_peak = std::max(counts.output_peak, peak);
                    if (peak > 1) counts.clipped++;
                }
            }
        for (unsigned p = 0; p < s.packets; p++)
            usb_audio_encode(s.buffer[p], game + p * s.geometry.samples * 2, s.geometry.samples, s.format, &random);
    }
    void receive(Slot& s)
    {
        // One hand-off per transfer (~8 ms), not per 125 us packet: vau_ext_mic takes a lock.
        int16_t *mono = mic_buf; // worst case 192 KB: kept off the worker's stack
        size_t total = 0;
        for (unsigned p = 0; p < s.packets; p++) {
            size_t frames = usb_audio_decode(mono + total, s.buffer[p], s.lengths[p], s.format);
            for (size_t n = 0; n < frames; n++) {
                int v = mono[total + n];
                counts.squares += (double)v * v;
                counts.peak = std::max(counts.peak, (unsigned)(v < 0 ? -v : v));
            }
            total += frames;
        }
        counts.mic_samples += total;
        if (total && vau_ext_selected_in(VAU_EXT_USB) && voice_wanted()) vau_ext_mic(VAU_EXT_USB, mono, total);
    }
};

void publish(const std::vector<Device>& devices)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_status.clear();
    for (const Device& d : devices)
        if (usb_audio_inventory_visible(d.status.vid, d.status.pid)) g_status.push_back(d.status);
}
bool ugen_names(std::vector<std::string>& names)
{
    DIR *dir = opendir("/dev");
    if (!dir) return false;
    while (dirent *e = readdir(dir)) {
        unsigned bus, unit; int used = 0;
        if (sscanf(e->d_name, "ugen%u.%u%n", &bus, &unit, &used) == 2 && !e->d_name[used] && unit)
            names.push_back(std::string("/dev/") + e->d_name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return true;
}
void *worker(void *)
{
    std::vector<std::string> previous;
    std::vector<Device> devices;
    struct Blocked { Device identity; bool observed, absent = false; };
    std::vector<Blocked> blocked; // Survives our reset's node removal/rename.
    std::vector<std::pair<std::string, unsigned>> busy_tries;
    std::vector<std::pair<std::string, uint64_t>> first_seen;
    std::unique_ptr<Stream> stream;
    uint64_t next_scan = now_ms() + 5000, next_policy = 0;
    int mode = -1, saved_vid = -1, saved_pid = -1;
    auto pick_device = [&](uint64_t now) -> Device * {
        std::vector<usb_audio_candidate> candidates;
        for (const Device& d : devices)
            candidates.push_back({d.status.vid, d.status.pid, d.status.eligible && !d.exhausted &&
                now >= d.retry_at && lease_action(d, mode, saved_vid, saved_pid) != USB_AUDIO_RELEASE});
        size_t picked = usb_audio_pick(mode, saved_vid, saved_pid, candidates.data(), candidates.size());
        return picked < devices.size() ? &devices[picked] : nullptr;
    };
    auto close_stream = [&](Device& d, bool unplugged) {
        d.status.active = 0;
        if (stream->leased) {
            snprintf(d.status.reason, sizeof d.status.reason, "Returning to PS5");
            publish(devices);
        }
        unsigned retries = d.retries;
        stream->close_device(unplugged);
        if (stream->leased) {
            d = stream->identity;
            d.retries = retries;
            d.status.eligible = !*usb_audio_policy_reason(prefs_get("usb_headset"),
                prefs_get("usb_headset_vid"), prefs_get("usb_headset_pid"),
                d.status.vid, d.status.pid, &d.desc, d.kernel) && !d.handback_failed;
            if (d.handback_failed) {
                snprintf(d.status.reason, sizeof d.status.reason, "Replug to use again");
                blocked.push_back({d, stream->handback_seen});
            }
            // A reset may change ugen names. Reconcile discovery immediately.
            previous.clear();
            next_scan = 0;
        }
    };
    while (!g_stop) {
        uint64_t now = now_ms();
        if (now >= next_scan) {
            next_scan = now + 1000;
            std::vector<std::string> names;
            // Only when the node set changes (a handback clears `previous`): opening a
            // ugen node is exclusive, so idle PS5-held headsets are not reopened every second.
            if (ugen_names(names) && names != previous) {
                if (stream && !std::binary_search(names.begin(), names.end(), std::string(stream->device.node))) {
                    for (Device& d : devices)
                        if (!strcmp(d.status.node, stream->device.node)) { close_stream(d, true); break; }
                    stream.reset();
                    names.clear();
                    ugen_names(names);
                }
                for (auto& b : blocked)
                    if (b.observed && !std::binary_search(names.begin(), names.end(), std::string(b.identity.status.node)))
                        b.absent = true;
                devices.erase(std::remove_if(devices.begin(), devices.end(), [&](const Device& d) {
                    return !std::binary_search(names.begin(), names.end(), std::string(d.status.node));
                }), devices.end());
                std::vector<std::string> retry;
                for (const std::string& name : names) {
                    if (stream && name == stream->device.node) continue;
                    auto existing = std::find_if(devices.begin(), devices.end(),
                        [&](const Device& d) { return name == d.status.node; });
                    if (existing == devices.end()) {
                        if (std::binary_search(previous.begin(), previous.end(), name)) continue;
                        auto seen = std::find_if(first_seen.begin(), first_seen.end(),
                                                 [&](const auto& f) { return f.first == name; });
                        if (seen == first_seen.end()) seen = first_seen.insert(first_seen.end(), {name, now});
                        if (now - seen->second < 2000) { retry.push_back(name); continue; }
                    }
                    Device d;
                    bool busy = false;
                    if (inspect(name, d, busy)) {
                        // Refresh idle audio nodes too: same-name replug otherwise goes unseen.
                        if (existing != devices.end() && same_identity(*existing, d) &&
                            (!existing->plugtime || !d.plugtime || existing->plugtime == d.plugtime)) {
                            d.retries = existing->retries;
                            d.retry_at = existing->retry_at;
                            d.exhausted = existing->exhausted;
                            snprintf(d.status.reason, sizeof d.status.reason, "%s", existing->status.reason);
                        }
                        auto block = std::find_if(blocked.begin(), blocked.end(),
                            [&](const Blocked& b) { return possibly_same_identity(b.identity, d); });
                        if (block != blocked.end()) {
                            if (block->observed && ((block->identity.plugtime && d.plugtime &&
                                block->identity.plugtime != d.plugtime) ||
                                (!block->identity.plugtime && block->absent))) {
                                blocked.erase(block); // Observed a new connection after handback settled.
                                d.exhausted = false;
                                d.retries = 0;
                                d.retry_at = 0;
                            } else {
                                // If reset never returned within 6 s, its first late return is
                                // still blocked. Require a subsequent unplug/replug.
                                snprintf(block->identity.status.node, sizeof block->identity.status.node, "%s", d.status.node);
                                if (d.plugtime) block->identity.plugtime = d.plugtime;
                                block->observed = true;
                                d.handback_failed = d.exhausted = true;
                                snprintf(d.status.reason, sizeof d.status.reason, "Replug to use again");
                            }
                        }
                        if (existing == devices.end()) devices.push_back(d);
                        else *existing = d;
                        next_policy = 0;
                    } else if (busy && existing == devices.end()) {
                        auto it = std::find_if(busy_tries.begin(), busy_tries.end(),
                                               [&](const auto& b) { return b.first == name; });
                        if (it == busy_tries.end()) it = busy_tries.insert(busy_tries.end(), {name, 0u});
                        if (++it->second < 5) retry.push_back(name);
                    } else if (!busy && existing != devices.end()) devices.erase(existing);
                }
                busy_tries.erase(std::remove_if(busy_tries.begin(), busy_tries.end(), [&](const auto& b) {
                    return !std::binary_search(names.begin(), names.end(), b.first);
                }), busy_tries.end());
                first_seen.erase(std::remove_if(first_seen.begin(), first_seen.end(), [&](const auto& f) {
                    return !std::binary_search(names.begin(), names.end(), f.first);
                }), first_seen.end());
                previous = std::move(names);
                for (const std::string& name : retry)
                    previous.erase(std::remove(previous.begin(), previous.end(), name), previous.end());
                publish(devices);
            }
        }
        if (now >= next_policy) {
            next_policy = now + 500;
            int next_mode = prefs_get("usb_headset"), next_vid = prefs_get("usb_headset_vid"),
                next_pid = prefs_get("usb_headset_pid");
            bool changed = mode != next_mode || saved_vid != next_vid || saved_pid != next_pid;
            mode = next_mode; saved_vid = next_vid; saved_pid = next_pid;
            for (Device& d : devices) {
                const char *reason = usb_audio_policy_reason(mode, saved_vid, saved_pid,
                                                             d.status.vid, d.status.pid, &d.desc, d.kernel);
                d.status.eligible = !*reason && !d.handback_failed;
                if (changed && !d.handback_failed) { d.retries = 0; d.retry_at = 0; d.exhausted = false; }
                if (d.status.active && stream && (!d.status.eligible ||
                    (stream->call_scoped && lease_action(d, mode, saved_vid, saved_pid) == USB_AUDIO_RELEASE))) {
                    close_stream(d, false);
                    stream.reset();
                    reason = usb_audio_policy_reason(mode, saved_vid, saved_pid,
                                                    d.status.vid, d.status.pid, &d.desc, d.kernel);
                    d.status.eligible = !*reason && !d.handback_failed;
                }
                if (d.handback_failed) reason = "Replug to use again";
                else if (d.status.active) reason = "In use";
                else if (d.status.eligible && d.kernel > 0 && !d.exhausted && !d.retry_at)
                    reason = "PS5 is using it; taken during calls";
                if (*reason || changed || (!d.exhausted && !d.retry_at))
                    snprintf(d.status.reason, sizeof d.status.reason, "%s", reason);
            }
            Device *preferred = pick_device(now);
            if (stream && preferred && usb_audio_preferred(mode, saved_vid, saved_pid, preferred->status.vid, preferred->status.pid) &&
                strcmp(preferred->status.node, stream->device.node)) {
                for (Device& d : devices)
                    if (!strcmp(d.status.node, stream->device.node)) { close_stream(d, false); break; }
                stream.reset();
            }
            publish(devices);
        }
        if (!stream) {
            if (Device *d = pick_device(now)) {
                stream = std::make_unique<Stream>();
                if (stream->open_device(*d)) {
                    d->status.active = 1;
                    snprintf(d->status.reason, sizeof d->status.reason, "In use");
                    publish(devices);
                }
            }
        }
        if (stream) {
            bool running = false;
            for (const Device& d : devices)
                if (!strcmp(d.status.node, stream->device.node)) running = d.status.active;
            if (!running || !stream->pump()) {
                bool dead = stream->dead, leased = stream->leased;
                for (Device& d : devices) {
                    if (strcmp(d.status.node, stream->device.node)) continue;
                    close_stream(d, dead);
                    dead |= stream->dead;
                    if (d.handback_failed) {
                        d.status.eligible = 0;
                    } else if ((!leased && dead) || d.retries >= 3 || !d.status.eligible) {
                        d.exhausted = true;
                        if (d.status.eligible)
                            snprintf(d.status.reason, sizeof d.status.reason, "%s", dead ? "disconnected; waiting for replug" : "recovery exhausted; waiting for replug");
                    } else {
                        d.retries++;
                        d.retry_at = now_ms() + 1000;
                        snprintf(d.status.reason, sizeof d.status.reason, "reopening (retry %u/3)", d.retries);
                    }
                    LOG("USB audio %s: %s", d.status.name, d.status.reason);
                    break;
                }
                stream.reset();
                publish(devices);
            }
        } else usleep(10000);
    }
    if (stream) {
        for (Device& d : devices)
            if (!strcmp(d.status.node, stream->device.node)) { close_stream(d, false); break; }
    }
    for (Device& d : devices) d.status.active = 0;
    publish(devices);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_done = true;
    }
    g_finished.notify_all();
    return nullptr;
}

} // namespace

extern "C" void usb_headset_init(void)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_started) return;
    pthread_t thread;
    int rc = pthread_create(&thread, nullptr, worker, nullptr);
    if (rc) { LOG("USB audio: worker start failed %d", rc); return; }
    g_started = true;
    pthread_detach(thread);
}
extern "C" void usb_headset_shutdown(void)
{
    g_stop = true;
    std::unique_lock<std::mutex> lock(g_mutex);
    if (g_started && !g_finished.wait_for(lock, std::chrono::seconds(8), [] { return g_done; }))
        LOG("USB audio: worker still stopping after 8 s");
}
extern "C" size_t usb_headset_devices(usb_headset_device *out, size_t capacity)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (out)
        for (size_t i = 0; i < std::min(capacity, g_status.size()); i++) out[i] = g_status[i];
    return g_status.size();
}
#endif // __PROSPERO__
