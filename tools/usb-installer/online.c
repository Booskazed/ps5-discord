// SPDX-License-Identifier: AGPL-3.0-or-later
// Online installer: the signed update.txt, then the zip it names (online.h). No GitHub API:
// its hourly limit is per address, and "latest" in a link leaves prereleases out.
#include "online.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <mbedtls/sha256.h>

#include "../../src/http.h"
#include "../../src/log.h"
#include "../../src/tls.h"
#include "../../src/update_keys.h"

#define RELEASES "https://github.com/abhi245y/dcord/releases/"
#define MAX_ZIP (512ULL << 20) // as pkg.c
#define OLDEST "0.9.2" // the first release this installer came with: an older signed one put in place is refused

#ifndef KEY_COUNT // test_online.c has a key of its own
#define KEY_COUNT (int)(sizeof update_keys / sizeof *update_keys)
#endif

typedef struct {
    char data[4097];
    size_t len;
} small_file;

static int to_small(void *user, const void *data, size_t len)
{
    small_file *f = user;
    if (len >= sizeof f->data - f->len)
        return 0;
    memcpy(f->data + f->len, data, len);
    f->data[f->len += len] = 0;
    return 1;
}

typedef struct {
    int fd, error; // errno of a failed write
    uint64_t done, total;
    mbedtls_sha256_context sha;
    void (*progress)(uint64_t done, uint64_t total);
} zip_file;

static int to_zip(void *user, const void *data, size_t len)
{
    zip_file *z = user;
    mbedtls_sha256_update(&z->sha, data, len);
    for (const char *p = data; len;) {
        ssize_t n = write(z->fd, p, len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            z->error = n < 0 && errno ? errno : EIO;
            return 0;
        }
        p += n, len -= (size_t)n, z->done += (uint64_t)n;
    }
    if (z->progress)
        z->progress(z->done, z->total);
    return 1;
}

// http.h says only that a transfer failed; one more connection tells why.
static enum online_result unreachable(enum online_result reached)
{
    tls_conn c;
    int ok = tls_connect_deadline(&c, "github.com", "443", tls_now_ms() + 15000) == 0, date = c.cert_date_invalid;
    tls_close(&c);
    return ok ? reached : date ? ONLINE_CLOCK : ONLINE_NETWORK;
}

static enum online_result get_small(const char *url, small_file *f)
{
    int status = HTTP_CUT;
    for (int tries = 0; tries < 2 && status == HTTP_CUT; tries++) {
        memset(f, 0, sizeof *f);
        status = http_get_url(url, update_github_host, sizeof f->data - 1, to_small, f);
    }
    if (status == 200)
        return ONLINE_OK;
    LOG("%s: status %d", url, status);
    return status > 0 ? ONLINE_NOT_READY : status == HTTP_CUT ? ONLINE_STOPPED : unreachable(ONLINE_STOPPED);
}

static int from_fd(int fd, zip_file *z)
{
    static char buf[65536];
    const int64_t end = tls_now_ms() + 15 * 60 * 1000; // 70 MB at 80 KB/s
    while (z->done < z->total && tls_now_ms() < end) {
        // Nothing comes if the loader keeps the rest of the file to itself: the first wait is short.
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int ready = poll(&p, 1, z->done ? 30000 : 10000);
        if (ready < 0 && errno == EINTR)
            continue;
        const uint64_t left = z->total - z->done;
        ssize_t n = ready > 0 ? read(fd, buf, left < sizeof buf ? (size_t)left : sizeof buf) : 0;
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return HTTP_CUT;
        if (!to_zip(z, buf, (size_t)n))
            break;
    }
    return z->done < z->total && !z->error ? HTTP_CUT : 200;
}

// From url, or from fd if url is NULL.
static enum online_result get_zip(const char *url, int fd, const char *to, const update_manifest *m,
                                  void (*progress)(uint64_t, uint64_t))
{
    zip_file z = {.fd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600), .total = m->size, .progress = progress};
    if (z.fd < 0)
        return ONLINE_WRITE;
    mbedtls_sha256_init(&z.sha);
    mbedtls_sha256_starts(&z.sha, 0);
    int status = url ? http_get_url(url, update_github_host, m->size, to_zip, &z) : from_fd(fd, &z);
    unsigned char sha[32];
    mbedtls_sha256_finish(&z.sha, sha);
    mbedtls_sha256_free(&z.sha);
    if (fsync(z.fd) != 0 && !z.error)
        z.error = errno ? errno : EIO;
    if (close(z.fd) != 0 && !z.error)
        z.error = errno ? errno : EIO;
    LOG("%s: status %d, %llu of %llu bytes%s%s", m->asset, status, (unsigned long long)z.done,
        (unsigned long long)m->size, z.error ? ", " : "", z.error ? strerror(z.error) : "");
    if (z.error)
        return z.error == ENOSPC || z.error == EDQUOT ? ONLINE_SPACE : ONLINE_WRITE;
    if (status == HTTP_CUT)
        return ONLINE_STOPPED;
    if (status != 200)
        return status > 0 ? ONLINE_NOT_READY : unreachable(ONLINE_STOPPED);
    return z.done == m->size && memcmp(sha, m->sha256, sizeof sha) == 0 ? ONLINE_OK : ONLINE_CHECKSUM;
}

// Room for the zip and the unpacked app beside the installed one, as the updater asks for.
static int room_for(const char *file, uint64_t size)
{
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", file);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    struct statvfs fs;
    if (statvfs(slash && dir[0] ? dir : ".", &fs) != 0 || !fs.f_frsize)
        return 1; // not told: the download itself finds out
    const uint64_t blocks = 3 * size / fs.f_frsize;
    LOG("free space: %llu MB, needed %llu MB", (unsigned long long)fs.f_bavail * fs.f_frsize >> 20,
        (unsigned long long)(3 * size >> 20));
    return (uint64_t)fs.f_bavail > blocks;
}

enum online_result online_get(const char *version, const char *to, update_manifest *m,
                              void (*found)(const update_manifest *m),
                              void (*progress)(uint64_t done, uint64_t total))
{
    static int tls_ready;
    if (!tls_ready && tls_global_init() != 0)
        return ONLINE_NETWORK;
    tls_ready = 1;
    unlink(to);
    char url[512];
    small_file txt, sig;
    if (version)
        snprintf(url, sizeof url, RELEASES "download/v%s/update.txt", version);
    else
        snprintf(url, sizeof url, RELEASES "latest/download/update.txt");
    enum online_result r = get_small(url, &txt);
    if (r != ONLINE_OK)
        return r;
    // Not trusted yet, but it says which release the signature is in: "latest" asked again
    // could be a newer one by now.
    if (update_manifest_parse(txt.data, m) != 0 ||
        m->version[strspn(m->version, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")])
        return ONLINE_SIGNATURE;
    snprintf(url, sizeof url, RELEASES "download/v%s/update.sig", m->version);
    if ((r = get_small(url, &sig)) != ONLINE_OK)
        return r;
    if (!update_signature_ok(txt.data, txt.len, (const unsigned char *)sig.data, sig.len, update_keys, KEY_COUNT))
        return ONLINE_SIGNATURE;
    if (m->size > MAX_ZIP || (version ? strcmp(m->version, version) != 0 : update_version_cmp(m->version, OLDEST) < 0)) {
        LOG("signed release %s refused", m->version);
        return ONLINE_NOT_READY;
    }
    if (found)
        found(m);
    if (!room_for(to, m->size))
        return ONLINE_SPACE;
    snprintf(url, sizeof url, RELEASES "download/v%s/%s", m->version, m->asset);
    for (int tries = 0;; tries++) {
        r = get_zip(url, -1, to, m, progress);
        if (r == ONLINE_OK)
            return r;
        unlink(to);
        if (r != ONLINE_STOPPED || tries) // cut off: once more, at once
            return r;
    }
}

enum online_result online_read(int fd, const char *to, const update_manifest *m,
                               void (*progress)(uint64_t done, uint64_t total))
{
    unlink(to);
    if (!room_for(to, m->size))
        return ONLINE_SPACE;
    enum online_result r = get_zip(NULL, fd, to, m, progress);
    if (r != ONLINE_OK)
        unlink(to);
    return r;
}
