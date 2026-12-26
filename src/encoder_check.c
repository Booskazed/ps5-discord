// SPDX-License-Identifier: AGPL-3.0-or-later
#include "encoder_check.h"
#include "capture_layout_file.h"
#include "capture_proto.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void encoder_check_init(encoder_check *s, uint32_t firmware, uint64_t key)
{
    *s = (encoder_check){.firmware = firmware, .key = key};
}

// Losing a download adds no new candidate. Keep the previous fingerprint so
// downloading that same layout again cannot clear a refusal either.
static int same_layout(uint64_t old, uint64_t key)
{
    return old == key || (!(uint32_t)key && (old >> 32) == (key >> 32));
}

int encoder_check_refresh(encoder_check *s, uint64_t key)
{
    if (same_layout(s->key, key)) return 0;
    s->key = key;
    if (s->state != ENCODER_WORKS) s->state = ENCODER_NONE;
    s->refusals = s->refused_current = 0;
    s->last_refusal = 0;
    return 1;
}

static uint32_t profile_key(const cap_layout_profile *p)
{
    if (!p) return 0;
    // Ignore name, range and verification (priority relative to a cached winner).
    uint8_t wire[CAP_LAYOUT_PROFILE_WIRE_BYTES];
    cap_layout_pack_profile(wire, p);
    const size_t skip = CAP_LAYOUT_ID_LEN + 8;
    cap_le_put32(wire + skip, p->flags & ~CAP_LAYOUT_VERIFIED);
    uint32_t crc = cap_layout_crc32(wire + skip, sizeof wire - skip);
    return crc ? crc : 1;
}

encoder_keys encoder_check_keys(uint32_t fw, const char *layouts_path)
{
    static const int shifts[] = CAP_AVC_SHIFTS;
    const int plan[] = {CAP_AVC_REVISION, cap_layout_shift(fw), cap_layout_measured(fw)};
    uint32_t avc = cap_layout_crc32((const uint8_t *)plan, sizeof plan) ^
                   cap_layout_crc32((const uint8_t *)shifts, sizeof shifts);
    uint32_t hevc = cap_hardware_h265(fw) ? CAP_HEVC_REVISION : 0;
    uint32_t count;
    cap_layout_profile *profiles = capture_layouts_read(layouts_path, &count);
    encoder_keys keys = {
        (uint64_t)avc << 32 | profile_key(cap_layout_find(profiles, count, fw, 0)),
        (uint64_t)hevc << 32 | profile_key(cap_layout_find(profiles, count, fw, 1)),
    };
    free(profiles);
    return keys;
}

int encoder_check_paired(encoder_check *s)
{
    if (s->state != ENCODER_NONE || !s->refusals) return 0;
    s->state = ENCODER_FAILED;
    return 1;
}

int encoder_check_load(encoder_check *s, const char *path)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    char buf[128];
    struct stat st;
    ssize_t n = !fstat(fd, &st) && S_ISREG(st.st_mode) ? read(fd, buf, sizeof buf - 1) : -1;
    close(fd);
    if (n <= 0 || n == (ssize_t)(sizeof buf - 1) || memchr(buf, 0, (size_t)n)) return -1;
    buf[n] = 0;
    unsigned format, fw, state, refusals;
    unsigned long long key;
    char tail;
    if (sscanf(buf, "encoder-check %u %x %llx %u %u %c", &format, &fw, &key, &state,
               &refusals, &tail) != 5 || (format != 2 && format != 3) ||
        state > ENCODER_FAILED || refusals > 2 ||
        (state == ENCODER_FAILED ? refusals < (format == 2 ? 2u : 1u) : refusals == 2)) return -1;
    if (!s->firmware || fw != s->firmware) return 0;
    if (format == 3 && same_layout(key, s->key)) {
        s->key = key;
        s->state = (enum encoder_state)state;
        s->refusals = refusals;
    } else if (state == ENCODER_WORKS) {
        s->state = ENCODER_WORKS; // A real picture remains proof across layout/core changes.
    }
    return 0;
}

int encoder_check_save(const encoder_check *s, const char *path)
{
    if (!s->firmware) return 0;
    char tmp[1024], buf[128];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    int n = snprintf(buf, sizeof buf, "encoder-check 3 %08x %016llx %u %u\n", s->firmware,
                     (unsigned long long)s->key, (unsigned)s->state, s->refusals);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    struct stat st;
    int ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && !fchmod(fd, 0600) && !ftruncate(fd, 0);
    size_t off = 0;
    while (ok && off < (size_t)n) {
        ssize_t wrote = write(fd, buf + off, (size_t)n - off);
        if (wrote < 0 && errno == EINTR) continue;
        if (wrote <= 0) ok = 0;
        else off += (size_t)wrote;
    }
    if (ok && fsync(fd)) ok = 0;
    if (close(fd)) ok = 0;
    if (ok && !rename(tmp, path)) return 0;
    unlink(tmp);
    return -1;
}

const char *encoder_check_status(const encoder_check *s)
{
    return s->state == ENCODER_WORKS ? "ok" : s->state == ENCODER_FAILED ? "failed" : "";
}

int encoder_check_again(encoder_check *s)
{
    if (!s->firmware || s->stuck_current) return 0;
    if (s->state == ENCODER_WORKS && !s->refusals) return 0; // once is enough; the button reruns every check
    s->manual = 1;
    return 1;
}

void encoder_check_result(encoder_check *s, enum encoder_result result, uint64_t now)
{
    if (!s->firmware) return;
    if (result == ENCODER_OK) {
        s->state = ENCODER_WORKS;
        s->refusals = s->stuck_current = s->refused_current = 0;
    } else if (result == ENCODER_STUCK) {
        s->stuck_current = 1;
    } else if (result == ENCODER_REFUSED &&
               (!s->refusals || !s->refused_current ||
                (now >= s->last_refusal && now - s->last_refusal >= 600))) {
        if (s->refusals < 2) ++s->refusals;
        s->last_refusal = now;
        s->refused_current = 1;
        if (s->refusals == 2) s->state = ENCODER_FAILED;
    }
}
