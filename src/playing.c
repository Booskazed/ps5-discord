// SPDX-License-Identifier: AGPL-3.0-or-later
#include "playing.h"
#include "prefs.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdatomic.h>
#include <time.h>

#ifdef __PROSPERO__
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#endif

#include <cJSON.h>
#include <zlib.h>

#include "http.h"
#include "log.h"
#include "notify.h"

#ifndef APPMETA // tests/playing_cover.c has its own
#define APPMETA "/system_data/priv/appmeta" // the console's copy of each title's param file
#define USER_APPMETA "/user/appmeta"
#endif
#ifndef HOMEBREW_DB // tests/playing_cover.c has its own
#define HOMEBREW_DB "/data/dcord/homebrew_metadata.json"
#endif
#define HOMEBREW_DB_MAX (256 * 1024)
#define HOMEBREW_CATALOG_URL "https://codeload.github.com/darkxex/ps5-homebrew-catalog/tar.gz/refs/heads/main"
#define HOMEBREW_TAR_MAX (16ULL * 1024 * 1024)
#define HOMEBREW_DECOMP_MAX (64ULL * 1024 * 1024)
#define HOMEBREW_APP_MAX 16384
#define OWN_TITLE "PPSA99072"
#define PS5SX2_TITLE "PPSA99203"
#define PS2_COVERS "https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/"
#define PS2_STATE_MAX (96 * 1024)

enum { GAME_COVER_DISCORD_FIRST, GAME_COVER_PATCHES_FIRST }; // the pref game_cover_source

static char *slurp_limit(const char *path, size_t max, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *buf = malloc(max + 1);
    size_t n = buf ? fread(buf, 1, max, f) : 0;
    fclose(f);
    if (buf)
        buf[n] = 0;
    *len = n;
    return buf;
}

static char *slurp(const char *path, size_t *len)
{
    return slurp_limit(path, 65536, len); // param files are a few KB
}

// A name cut at cap bytes may end inside a UTF-8 character, and Discord drops a frame with
// broken UTF-8: drop the partial character.
static void utf8_cut(char *s)
{
    size_t n = strlen(s), i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80)
        i--;
    if (i == 0)
        return;
    unsigned char lead = (unsigned char)s[i - 1];
    size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - (i - 1) < want)
        s[i - 1] = 0;
}

static int from_json(const char *data, char *name, size_t cap)
{
    cJSON *j = cJSON_Parse(data);
    cJSON *loc = cJSON_GetObjectItem(j, "localizedParameters");
    cJSON *lang = cJSON_GetObjectItem(loc, "en-US");
    const char *def = cJSON_GetStringValue(cJSON_GetObjectItem(loc, "defaultLanguage"));
    if (!lang && def)
        lang = cJSON_GetObjectItem(loc, def);
    const char *title = cJSON_GetStringValue(cJSON_GetObjectItem(lang, "titleName"));
    int ok = title && title[0];
    if (ok)
        snprintf(name, cap, "%s", title);
    cJSON_Delete(j);
    return ok ? 0 : -1;
}

static uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

// param.sfo: a header, 16-byte entries (key offset, format, length, max, data offset).
static int from_sfo(const unsigned char *b, size_t n, char *name, size_t cap)
{
    if (n < 20 || memcmp(b, "\0PSF", 4) != 0)
        return -1;
    size_t keys = le32(b + 8), data = le32(b + 12), count = le32(b + 16);
    for (size_t i = 0; i < count && 20 + 16 * (i + 1) <= n; i++) {
        const unsigned char *e = b + 20 + 16 * i;
        size_t key = keys + (e[0] | e[1] << 8), len = le32(e + 4), at = data + le32(e + 12);
        if (key > n - 6 || at > n || len > n - at)
            return -1;
        if (memcmp(b + key, "TITLE", 6) == 0) {
            snprintf(name, cap, "%.*s", (int)strnlen((const char *)b + at, len), (const char *)b + at);
            return name[0] ? 0 : -1;
        }
    }
    return -1;
}

int playing_title_name(const char *dir, const char *title, char *name, size_t cap)
{
    char path[256];
    size_t len;
    snprintf(path, sizeof path, "%s/%s/param.json", dir, title);
    char *buf = slurp(path, &len);
    int r = buf ? from_json(buf, name, cap) : -1;
    if (!buf) {
        snprintf(path, sizeof path, "%s/%s/param.sfo", dir, title);
        if ((buf = slurp(path, &len)))
            r = from_sfo((const unsigned char *)buf, len, name, cap);
    }
    free(buf);
    if (r == 0)
        utf8_cut(name);
    return r;
}

static int game_name(const char *title, char *name, size_t cap)
{
    if (playing_title_name(APPMETA, title, name, cap) == 0)
        return 0;
    return playing_title_name(USER_APPMETA, title, name, cap);
}

// Reads iconUrl and/or customDetails for title from HOMEBREW_DB in a single parse.
// Returns 0 when at least one requested field was found.
static int homebrew_lookup(const char *title, char *icon, size_t icap, char *det, size_t dcap)
{
    const int log_err = icon && !det; // icon lookup runs once per title; avoid 15 s poll spam
    if (icon && icap)
        icon[0] = 0;
    if (det && dcap)
        det[0] = 0;
    if (!title[0])
        return -1;
    size_t len;
    char *buf = slurp_limit(HOMEBREW_DB, HOMEBREW_DB_MAX, &len);
    if (!buf) {
        if (log_err)
            LOG("playing: cannot open %s (%s)", HOMEBREW_DB, strerror(errno));
        return -1;
    }
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    if (!j) {
        if (log_err)
            LOG("playing: invalid JSON in %s", HOMEBREW_DB);
        return -1;
    }
    cJSON *entry = cJSON_GetObjectItem(j, title);
    int found = 0;
    if (icon && icap) {
        const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(entry, "iconUrl"));
        if (url && strncmp(url, "https://", 8) == 0 && (size_t)snprintf(icon, icap, "%s", url) < icap)
            found = 1;
        else
            icon[0] = 0;
    }
    if (det && dcap) {
        const char *val = cJSON_GetStringValue(cJSON_GetObjectItem(entry, "customDetails"));
        if (val && val[0]) {
            snprintf(det, dcap, "%s", val);
            utf8_cut(det);
            found = 1;
        }
    }
    if (log_err && !found)
        LOG("playing: no valid iconUrl for %s in %s", title, HOMEBREW_DB);
    cJSON_Delete(j); // NULL-safe
    return found ? 0 : -1;
}

typedef struct {
    cJSON *db;
    z_stream z;
    unsigned char hdr[512];
    size_t hdr_used;
    uint64_t data_left, pad_left, decomp_total;
    char app[HOMEBREW_APP_MAX + 1];
    size_t app_used;
    int in_entry, capture, tar_done, gz_done, err;
    int seen, added;
} homebrew_sync;

static int valid_title_id(const char *s)
{
    if (!s || strlen(s) != 9)
        return 0;
    for (int i = 0; i < 4; i++)
        if (s[i] < 'A' || s[i] > 'Z')
            return 0;
    for (int i = 4; i < 9; i++)
        if (s[i] < '0' || s[i] > '9')
            return 0;
    return 1;
}

static int tar_zero_block(const unsigned char hdr[512])
{
    for (int i = 0; i < 512; i++)
        if (hdr[i])
            return 0;
    return 1;
}

static int tar_octal(const char *p, size_t n, uint64_t *out)
{
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0))
        i++;
    uint64_t v = 0;
    int digits = 0;
    for (; i < n && p[i] != ' ' && p[i] != 0; i++) {
        if (p[i] < '0' || p[i] > '7')
            return -1;
        if (v > (UINT64_MAX >> 3))
            return -1;
        v = (v << 3) | (uint64_t)(p[i] - '0');
        digits = 1;
    }
    if (!digits)
        return -1;
    *out = v;
    return 0;
}

static int tar_chksum_ok(const unsigned char hdr[512])
{
    uint64_t want = 0;
    if (tar_octal((const char *)hdr + 148, 8, &want) != 0)
        return 0;
    uint64_t sum = 0;
    for (int i = 0; i < 512; i++)
        sum += (i >= 148 && i < 156) ? (unsigned char)' ' : hdr[i];
    return sum == want;
}

static int is_catalog_app_json(const char *path)
{
    const char *slash = strchr(path, '/');
    if (!slash || strncmp(slash + 1, "apps/", 5) != 0)
        return 0;
    const char *file = slash + 6;
    size_t n = strlen(file);
    return n > 5 && !strchr(file, '/') && strcmp(file + n - 5, ".json") == 0;
}

static void merge_catalog_app(homebrew_sync *s, const char *json)
{
    cJSON *app = cJSON_Parse(json);
    if (!cJSON_IsObject(app)) {
        cJSON_Delete(app);
        return;
    }
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(app, "titleid"));
    const char *icon = cJSON_GetStringValue(cJSON_GetObjectItem(app, "icon_url"));
    const char *page = cJSON_GetStringValue(cJSON_GetObjectItem(app, "source_repo"));
    if (valid_title_id(id) && icon && strncmp(icon, "https://", 8) == 0 && strlen(icon) < 400) {
        s->seen++;
        // Keep existing entries intact so local overrides and customDetails are never lost.
        if (!cJSON_GetObjectItemCaseSensitive(s->db, id)) {
            cJSON *entry = cJSON_CreateObject();
            if (entry) {
                cJSON_AddStringToObject(entry, "iconUrl", icon);
                if (page && strncmp(page, "https://", 8) == 0 && strlen(page) < 400)
                    cJSON_AddStringToObject(entry, "pageUrl", page);
                if (cJSON_AddItemToObject(s->db, id, entry))
                    s->added++;
                else
                    cJSON_Delete(entry);
            }
        }
    }
    cJSON_Delete(app);
}

static void tar_feed(homebrew_sync *s, const unsigned char *data, size_t len)
{
    while (len > 0 && !s->tar_done && !s->err) {
        if (!s->in_entry) {
            size_t need = 512 - s->hdr_used;
            size_t take = len < need ? len : need;
            memcpy(s->hdr + s->hdr_used, data, take);
            s->hdr_used += take;
            data += take;
            len -= take;
            if (s->hdr_used < 512)
                return;
            s->hdr_used = 0;
            if (tar_zero_block(s->hdr)) {
                s->tar_done = 1;
                return;
            }
            if (!tar_chksum_ok(s->hdr)) {
                s->err = 1;
                return;
            }
            uint64_t size = 0;
            if (tar_octal((const char *)s->hdr + 124, 12, &size) != 0) {
                s->err = 1;
                return;
            }
            unsigned char type = s->hdr[156];
            char path[260];
            if (memcmp(s->hdr + 257, "ustar", 5) == 0 && s->hdr[345])
                snprintf(path, sizeof path, "%.155s/%.100s", (const char *)s->hdr + 345, (const char *)s->hdr);
            else
                snprintf(path, sizeof path, "%.100s", (const char *)s->hdr);
            s->in_entry = 1;
            s->data_left = size;
            s->pad_left = (512 - (size & 511u)) & 511u;
            s->app_used = 0;
            s->capture = (type == '0' || type == 0) && is_catalog_app_json(path) &&
                         size > 0 && size <= HOMEBREW_APP_MAX;
            if (s->data_left == 0 && s->pad_left == 0)
                s->in_entry = 0;
            continue;
        }
        if (s->data_left > 0) {
            size_t take = len < s->data_left ? len : (size_t)s->data_left;
            if (s->capture) {
                memcpy(s->app + s->app_used, data, take);
                s->app_used += take;
            }
            data += take;
            len -= take;
            s->data_left -= take;
            if (s->data_left == 0 && s->capture) {
                s->app[s->app_used] = 0;
                merge_catalog_app(s, s->app);
                s->capture = 0;
            }
            if (s->data_left == 0 && s->pad_left == 0)
                s->in_entry = 0;
            continue;
        }
        size_t take = len < s->pad_left ? len : (size_t)s->pad_left;
        data += take;
        len -= take;
        s->pad_left -= take;
        if (s->pad_left == 0)
            s->in_entry = 0;
    }
}

static int catalog_repo_allowed(const char *host)
{
    return strcmp(host, "codeload.github.com") == 0 || strcmp(host, "github.com") == 0;
}

static int gzip_sink(void *user, const void *data, size_t len)
{
    homebrew_sync *s = user;
    if (s->err || s->gz_done)
        return !s->err;
    unsigned char out[16384];
    s->z.next_in = (Bytef *)data;
    s->z.avail_in = (uInt)len;
    while (s->z.avail_in > 0 && !s->err && !s->gz_done) {
        s->z.next_out = out;
        s->z.avail_out = sizeof out;
        int rc = inflate(&s->z, Z_NO_FLUSH);
        size_t produced = sizeof out - s->z.avail_out;
        if (produced) {
            s->decomp_total += produced;
            if (s->decomp_total > HOMEBREW_DECOMP_MAX) {
                s->err = 1;
                break;
            }
            tar_feed(s, out, produced);
        }
        if (rc == Z_STREAM_END) {
            s->gz_done = 1;
            break;
        }
        if (rc != Z_OK && rc != Z_BUF_ERROR) {
            s->err = 1;
            break;
        }
    }
    return !s->err;
}

static void reset_empty_covers(void);

// Fetches the upstream catalog and updates dst only when new apps are found.
// Returns 0 on success (including up-to-date), -1 on failure.
static int sync_homebrew_now(const char *dst)
{
    int had_file = 0;
    cJSON *db = NULL;
    size_t old_len = 0;
    char *old_buf = slurp_limit(dst, HOMEBREW_DB_MAX, &old_len);
    if (old_buf) {
        cJSON *parsed = cJSON_Parse(old_buf);
        free(old_buf);
        if (cJSON_IsObject(parsed)) {
            db = parsed;
            had_file = 1;
        } else {
            LOG("playing: replacing invalid JSON in %s", dst);
            cJSON_Delete(parsed);
        }
    }
    if (!db && !(db = cJSON_CreateObject()))
        return -1;

    homebrew_sync *s = calloc(1, sizeof *s);
    if (!s) {
        cJSON_Delete(db);
        return -1;
    }
    s->db = db;
    if (inflateInit2(&s->z, 16 + MAX_WBITS) != Z_OK) {
        free(s);
        cJSON_Delete(db);
        return -1;
    }
    int status = http_get_url(HOMEBREW_CATALOG_URL, catalog_repo_allowed, HOMEBREW_TAR_MAX, gzip_sink, s);
    inflateEnd(&s->z);

    if (status != 200 || !s->gz_done || s->err || s->seen == 0) {
        LOG("playing: homebrew catalog sync failed (status=%d gz=%d err=%d seen=%d)",
            status, s->gz_done, s->err, s->seen);
        cJSON_Delete(db);
        free(s);
        return -1;
    }
    if (s->added == 0) {
        LOG("playing: homebrew catalog up to date (%d apps)", s->seen);
        cJSON_Delete(db);
        free(s);
        return 0;
    }

    char *text = cJSON_Print(db);
    size_t text_len = text ? strlen(text) : 0;
    if (!text || text_len >= HOMEBREW_DB_MAX) {
        free(text);
        text = cJSON_PrintUnformatted(db);
        text_len = text ? strlen(text) : 0;
    }
    int ok = 0;
    char tmp[512];
    int tn = snprintf(tmp, sizeof tmp, "%s.tmp", dst);
    if (text && text_len > 0 && text_len < HOMEBREW_DB_MAX && tn > 0 && (size_t)tn < sizeof tmp) {
        FILE *f = fopen(tmp, "wb");
        if (f) {
            ok = fwrite(text, 1, text_len, f) == text_len && fputc('\n', f) == '\n' && fflush(f) == 0;
            if (fclose(f) != 0)
                ok = 0;
            if (!ok || rename(tmp, dst) != 0) {
                LOG("playing: failed to save %s (%s)", dst, strerror(errno));
                unlink(tmp);
                ok = 0;
            }
        }
    } else {
        LOG("playing: homebrew catalog too large (%zu bytes, max %d)", text_len, HOMEBREW_DB_MAX);
    }
    const int added = s->added;
    free(text);
    cJSON_Delete(db);
    free(s);
    if (!ok)
        return -1;

    reset_empty_covers();
    char note[128];
    if (!had_file)
        snprintf(note, sizeof note, "Homebrew metadata installed (%d %s).", added, added == 1 ? "app" : "apps");
    else
        snprintf(note, sizeof note, "Homebrew metadata updated (%d new %s).", added, added == 1 ? "app" : "apps");
    LOG("playing: %s (%zu bytes)", note, text_len + 1);
    notify_system("Dcord", note, NULL);
    return 0;
}

static _Atomic int sync_running, sync_done;

static void *sync_thread(void *arg)
{
    (void)arg;
    if (sync_homebrew_now(HOMEBREW_DB) == 0)
        sync_done = 1;
    sync_running = 0;
    return NULL;
}

void playing_sync_homebrew_db(void)
{
    if (sync_done)
        return;
    int expected = 0;
    if (!atomic_compare_exchange_strong(&sync_running, &expected, 1))
        return;
    pthread_t t;
    if (pthread_create(&t, NULL, sync_thread, NULL) != 0) {
        sync_running = 0;
        return;
    }
    pthread_detach(t);
}

static int ps2_icon(const char *serial, char *out, size_t cap)
{
    if (!serial[0] || serial[0] == '.' || strstr(serial, ".."))
        return -1;
    for (const char *p = serial; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.')
            return -1;
    return (size_t)snprintf(out, cap, PS2_COVERS "%s.jpg", serial) < cap ? 0 : -1;
}

int playing_app_info_title(const void *raw, size_t len, int app_id, char title[16])
{
    const unsigned char *p = raw;
    title[0] = 0;
    // The first word identifies the app. Never report a suspended game from another app.
    if (!p || len < 4 || app_id < 0 || le32(p) != (uint32_t)app_id)
        return -1;
    // Allow the title field to move between firmware versions.
    for (size_t i = 4; len - i >= 10; i++) {
        const char *s = (const char *)p + i;
        if (s[9] || (memcmp(s, "PPSA", 4) && memcmp(s, "CUSA", 4) &&
                     memcmp(s, "PPXA", 4) && memcmp(s, "CUSB", 4)))
            continue;
        if (strspn(s + 4, "0123456789") != 5)
            continue;
        if (!strcmp(s, OWN_TITLE))
            return 1;
        memcpy(title, s, 10);
        return 0;
    }
    return -1;
}

int playing_focus_status(int app_id, const int status[4])
{
    if (app_id < 0 || !status || status[0] < 0)
        return -1;
    return status[0] == app_id;
}

#ifdef __PROSPERO__
int sceSystemServiceGetAppIdOfRunningBigApp(void);
int sceSystemServiceGetAppTitleId(int app_id, char *title_id);
int sceKernelGetAppInfo(pid_t pid, void *raw);

static int process_title(int app_id, char title[16])
{
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    title[0] = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) || !len)
        return 0;
    len += len / 4 + 4096; // processes may start between the two sysctl calls
    unsigned char *buf = malloc(len);
    if (!buf)
        return 0;
    int own = 0;
    if (!sysctl(mib, 4, buf, &len, NULL, 0)) {
        const size_t pid_off = offsetof(struct kinfo_proc, ki_pid);
        for (size_t i = 0; len - i >= sizeof(int); ) {
            int size;
            pid_t pid;
            memcpy(&size, buf + i, sizeof size);
            if (size <= 0 || (size_t)size > len - i || (size_t)size < pid_off + sizeof pid)
                break;
            memcpy(&pid, buf + i + pid_off, sizeof pid);
            i += (size_t)size;
            uint64_t raw[32] = {0};
            if (pid <= 0 || sceKernelGetAppInfo(pid, raw) != 0)
                continue;
            int result = playing_app_info_title(raw, sizeof raw, app_id, title);
            if (result >= 0) {
                own = result;
                break;
            }
        }
    }
    free(buf);
    return own;
}

static int (*focused_status)(int status[4]);

static void resolve_focus(void)
{
    uint32_t handle;
    if (kernel_dynlib_handle(-1, "libSceSystemService.sprx", &handle) != 0)
        return;
    // sceSystemServiceGetAppFocusedAppStatus writes four words on 14.00.
    intptr_t addr = kernel_dynlib_resolve(-1, handle, "xjE7xLfrLUk");
    if (addr > 0)
        focused_status = (void *)addr;
}
#endif

int playing_game_focused(void)
{
#ifdef __PROSPERO__
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, resolve_focus);
    int status[4] = {-1};
    if (focused_status && focused_status(status) == 0)
        return playing_focus_status(sceSystemServiceGetAppIdOfRunningBigApp(), status);
#endif
    return -1;
}

int playing_title(char title[16])
{
    int own = 0;
    title[0] = 0;
#ifdef __PROSPERO__
    int id = sceSystemServiceGetAppIdOfRunningBigApp();
    if (id < 0)
        return 0;
    if (sceSystemServiceGetAppTitleId(id, title) != 0 || !title[0])
        return process_title(id, title);
    title[15] = 0;
    own = strcmp(title, OWN_TITLE) == 0;
    if (own || strncmp(title, "NPXS", 4) == 0)
        title[0] = 0;
#endif
    return own;
}

#ifdef __PROSPERO__
// The console's own LAN address (network order), or 0.
static uint32_t own_ip(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    uint32_t ip = 0;
    if (fd < 0)
        return 0;
    struct sockaddr_in d = {0}, me = {0};
    socklen_t len = sizeof me;
    d.sin_family = AF_INET;
    d.sin_port = htons(53);
    d.sin_addr.s_addr = htonl(0x08080808); // never contacted, only used to pick the interface
    if (connect(fd, (struct sockaddr *)&d, sizeof d) == 0 && getsockname(fd, (struct sockaddr *)&me, &len) == 0)
        ip = me.sin_addr.s_addr;
    close(fd);
    return ip;
}

// Plain HTTP/1.0 GET to the console itself. The JSON body replaces buf; 0 or -1.
static int local_get(uint32_t addr, int port, const char *path, char *buf, size_t cap)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = addr;
    char req[128];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", path);
    if (n < 0 || (size_t)n >= sizeof req) {
        close(fd);
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
        LOG("playing: ps2 connect to port %d failed: %s", port, strerror(errno));
        close(fd);
        return -1;
    }
    if (send(fd, req, (size_t)n, 0) != n) {
        LOG("playing: ps2 send to port %d failed: %s", port, strerror(errno));
        close(fd);
        return -1;
    }
    size_t got = 0;
    ssize_t r;
    while (got < cap - 1 && (r = recv(fd, buf + got, cap - 1 - got, 0)) > 0)
        got += (size_t)r;
    close(fd);
    buf[got] = 0;
    // Take the JSON itself, whatever surrounds it (headers or chunked framing).
    char *start = strchr(buf, '{'), *end = strrchr(buf, '}');
    if (!start || !end || end < start) {
        LOG("playing: ps2 port %d: no JSON in %zu bytes", port, got);
        return -1;
    }
    end[1] = 0;
    memmove(buf, start, strlen(start) + 1);
    return 0;
}

// The PS2 game PS5SX2 is running: 0 with its serial and title, 1 while browsing, -1 if unavailable.
static int ps2_now(char *serial, size_t scap, char *name, size_t ncap)
{
    static const int ports[] = {8844, 8845};
    uint32_t addrs[2] = {htonl(INADDR_LOOPBACK), own_ip()};
    char *buf = malloc(PS2_STATE_MAX);
    if (!buf)
        return -1;
    int result = -1;
    for (size_t i = 0; i < sizeof ports / sizeof *ports && result != 0; i++) {
        for (size_t k = 0; k < 2; k++) {
            if (!addrs[k] || local_get(addrs[k], ports[i], "/api/state", buf, PS2_STATE_MAX) != 0)
                continue;
            cJSON *j = cJSON_Parse(buf);
            const char *app = cJSON_GetStringValue(cJSON_GetObjectItem(j, "app"));
            if (!app || strcmp(app, "PS5SX2") != 0) {
                cJSON_Delete(j);
                continue;
            }
            const char *mode = cJSON_GetStringValue(cJSON_GetObjectItem(j, "mode"));
            cJSON *p = cJSON_GetObjectItem(j, "playing");
            const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(p, "serial"));
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(p, "title"));
            int ok = mode && strcmp(mode, "game") == 0 && cJSON_IsObject(p) && s && s[0] && t && t[0];
            LOG("playing: ps2 state mode=%s serial=%s -> %s", mode ? mode : "?", s ? s : "?",
                ok ? "game" : "not a game");
            if (ok) {
                snprintf(serial, scap, "%s", s);
                snprintf(name, ncap, "%s", t);
                result = 0;
            } else {
                result = 1; // answered, but nothing is playing
            }
            cJSON_Delete(j);
            break; // the emulator answered; no need to try its other address
        }
    }
    free(buf);
    return result;
}
#endif

static char detail[64];
static int custom_activity;

const char *playing_detail(void)
{
    return detail;
}

int playing_custom_activity(void)
{
    return custom_activity;
}

void playing_now(char title[16], char *name, size_t cap)
{
    name[0] = 0;
    detail[0] = 0;
    custom_activity = 0;
    playing_title(title);
#ifdef __PROSPERO__
    static char last_title[16], last_name[128];
    if (!title[0])
        return;
    if (strcmp(title, last_title) != 0) {
        if (game_name(title, last_name, sizeof last_name) == 0) {
            snprintf(last_title, sizeof last_title, "%s", title);
        } else {
            last_title[0] = 0;
            last_name[0] = 0; // no "Playing PPSA01325"
        }
    }
    snprintf(name, cap, "%s", last_name);

    char homebrew[400];
    if (homebrew_lookup(title, homebrew, sizeof homebrew, detail, sizeof detail) == 0)
        custom_activity = 1;

    if (strcmp(title, PS5SX2_TITLE) == 0) {
        char serial[16] = "", game[128] = "";
        int st = ps2_now(serial, sizeof serial, game, sizeof game);
        if (st == 0) {
            snprintf(title, 16, "PS2:%.11s", serial);
            snprintf(name, cap, "%s", game);
            utf8_cut(name);
            snprintf(detail, sizeof detail, "Playing PS2 via PS5SX2");
            custom_activity = 1;
        } else if (st == 1) {
            snprintf(detail, sizeof detail, "Browsing PS2 library");
            custom_activity = 1;
        }
    }
#else
    (void)cap;
#endif
}

int playing_concept_id(const char *dir, const char *title, char out[16])
{
    char path[256];
    size_t len;
    snprintf(path, sizeof path, "%s/%s/param.json", dir, title);
    char *buf = slurp(path, &len);
    cJSON *j = buf ? cJSON_Parse(buf) : NULL;
    cJSON *v = cJSON_GetObjectItem(j, "conceptId");
    char id[32] = "";
    if (cJSON_IsString(v))
        snprintf(id, sizeof id, "%s", v->valuestring);
    else if (cJSON_IsNumber(v) && v->valuedouble > 0 && v->valuedouble < 1e15)
        snprintf(id, sizeof id, "%.0f", v->valuedouble);
    size_t n = strlen(id);
    int ok = n > 0 && n < 16 && strspn(id, "0123456789") == n;
    memcpy(out, id, ok ? n + 1 : 1); // n < 16 when ok
    if (!ok)
        out[0] = 0;
    cJSON_Delete(j);
    free(buf);
    return ok ? 0 : -1;
}

#define STORE_ROLE "\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\""
#define STORE_IMAGES "https://image.api.playstation.com/"

int playing_store_icon(const char *page, char *out, size_t cap)
{
    // ponytail: text search in the store page; it breaks if Sony changes the page, and the
    // lookup then falls back to prosperopatches.
    const char *p = page ? strstr(page, STORE_ROLE STORE_IMAGES) : NULL;
    if (!p)
        return -1;
    p += strlen(STORE_ROLE);
    size_t n = strspn(p, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:/._-");
    if (p[n] != '"' || n <= strlen(STORE_IMAGES) || n >= cap)
        return -1;
    memcpy(out, p, n);
    out[n] = 0;
    return 0;
}

// ASCII case folding, ignoring trademark signs (also after cJSON decodes \u escapes).
static unsigned char catalog_char(const unsigned char **p)
{
    while (strncmp((const char *)*p, "\xe2\x84\xa2", 3) == 0 ||
           strncmp((const char *)*p, "\xc2\xae", 2) == 0)
        *p += **p == 0xe2 ? 3 : 2;
    unsigned char ch = **p;
    if (ch)
        (*p)++;
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

static int catalog_name(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    unsigned char x, y;
    do {
        x = catalog_char(&p);
    } while (x == ' ');
    do {
        y = catalog_char(&q);
    } while (y == ' ');
    while (x && x == y) {
        x = catalog_char(&p);
        y = catalog_char(&q);
    }
    while (x == ' ')
        x = catalog_char(&p);
    while (y == ' ')
        y = catalog_char(&q);
    return !x && !y;
}

static int icon_hash(const char *hash)
{
    return hash && strlen(hash) == 32 && strspn(hash, "0123456789abcdef") == 32;
}

static void catalog_object(playing_catalog *c)
{
    c->object[c->used] = 0;
    cJSON *j = cJSON_Parse(c->object);
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(j, "id"));
    const char *hash = cJSON_GetStringValue(cJSON_GetObjectItem(j, "icon_hash"));
    int match = catalog_name(c->name, cJSON_GetStringValue(cJSON_GetObjectItem(j, "name")));
    cJSON *alias, *aliases = cJSON_GetObjectItem(j, "aliases");
    if (cJSON_IsArray(aliases))
        cJSON_ArrayForEach(alias, aliases)
            match |= catalog_name(c->name, cJSON_GetStringValue(alias));
    if (match && id && id[0] && strlen(id) < sizeof c->id && strspn(id, "0123456789") == strlen(id)) {
        if (icon_hash(hash)) {
            memcpy(c->id, id, strlen(id) + 1);
            memcpy(c->hash, hash, sizeof c->hash);
        } else if (!c->bare[0]) { // the list goes on: another entry of that name may have one
            memcpy(c->bare, id, strlen(id) + 1);
        }
    }
    cJSON_Delete(j);
}

int playing_catalog_feed(playing_catalog *c, const void *data, size_t len)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < len && !c->id[0]; i++) {
        unsigned char ch = p[i];
        if (!c->started) {
            if (ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
                continue;
            c->started = 1;
            if (ch != '[')
                return 0;
            c->depth = 1;
            continue;
        }
        if (!c->depth)
            continue;
        if (!c->string && ch == '{' && c->depth == 1) {
            c->collecting = 1;
            c->used = 0;
            c->oversized = 0;
        }
        if (c->collecting && !c->oversized) {
            if (c->used < sizeof c->object - 1)
                c->object[c->used++] = (char)ch;
            else
                c->oversized = 1;
        }
        if (c->string) {
            if (c->escape)
                c->escape = 0;
            else if (ch == '\\')
                c->escape = 1;
            else if (ch == '"')
                c->string = 0;
        } else if (ch == '"') {
            c->string = 1;
        } else if (ch == '{' || ch == '[') {
            c->depth++;
        } else if (ch == '}' || ch == ']') {
            c->depth--;
            if (c->collecting && c->depth == 1) {
                if (!c->oversized)
                    catalog_object(c);
                c->collecting = 0;
            }
        }
    }
    return !c->id[0];
}

int playing_catalog_url(const playing_catalog *c, char *out, size_t cap)
{
    static const char prefix[] = "https://cdn.discordapp.com/app-icons/", suffix[] = ".png?size=512";
    size_t n = strlen(c->id);
    if (!n || sizeof prefix + n + 1 + 32 + sizeof suffix - 1 > cap)
        return -1;
    memcpy(out, prefix, sizeof prefix - 1);
    size_t at = sizeof prefix - 1;
    memcpy(out + at, c->id, n);
    at += n;
    out[at++] = '/';
    memcpy(out + at, c->hash, 32);
    memcpy(out + at + 32, suffix, sizeof suffix);
    return 0;
}

int playing_catalog_icon(playing_catalog *c, const char *app_json)
{
    cJSON *j = cJSON_Parse(app_json);
    const char *hash = cJSON_GetStringValue(cJSON_GetObjectItem(j, "icon"));
    const int ok = c->bare[0] && icon_hash(hash);
    if (ok) {
        memcpy(c->id, c->bare, sizeof c->id);
        memcpy(c->hash, hash, sizeof c->hash);
    }
    cJSON_Delete(j);
    return ok ? 0 : -1;
}

int playing_icon_url(const char *lookup_json, char *out, size_t cap)
{
    cJSON *j = cJSON_Parse(lookup_json);
    const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "metadata"), "icon"));
    int ok = cJSON_IsTrue(cJSON_GetObjectItem(j, "success")) && url && strncmp(url, "https://", 8) == 0 &&
             (size_t)snprintf(out, cap, "%s", url) < cap;
    cJSON_Delete(j);
    return ok ? 0 : -1;
}

int playing_asset(const char *assets_json, char *out, size_t cap)
{
    cJSON *j = cJSON_Parse(assets_json);
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(j, 0), "external_asset_path"));
    int ok = path && path[0] && (size_t)snprintf(out, cap, "mp:%s", path) < cap;
    cJSON_Delete(j);
    return ok ? 0 : -1;
}

static pthread_mutex_t cover_lock = PTHREAD_MUTEX_INITIALIZER;
// The last few titles' covers: a title in the table was looked up or is being looked up.
#define COVERS 4
// After a passing failure (no network, a busy server) the sources are asked again: after 1, 2,
// 4, 8 and 16 minutes. Not for ever: Discord's list is 13 MB.
#define COVER_TRIES 5
#define COVER_RETRY_MS 60000
static struct {
    char title[16], cover[512];
    unsigned used, gen; // gen: which lookup owns the entry (a stale one never writes)
    int source;         // the pref game_cover_source it was looked up with
    int tries;          // how often it was asked again after a passing failure
    int64_t retry;      // when to ask again (now_ms), or 0
} covers[COVERS];
static unsigned cover_clock;

// After new homebrew metadata arrives, retry titles that previously had no cover.
static void reset_empty_covers(void)
{
    pthread_mutex_lock(&cover_lock);
    for (int i = 0; i < COVERS; i++)
        if (covers[i].title[0] && !covers[i].cover[0])
            covers[i].source = -1;
    pthread_mutex_unlock(&cover_lock);
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int passing(int status)
{
    return status < 0 || status == 429 || status >= 500;
}

typedef struct {
    char title[16];
    char *token;
    unsigned gen;
    int source;
    int failed;                 // a source could not be asked, but may answer later
    char icon[400], asset[512]; // the source's picture; what Discord made of it
} lookup;

// Discord's proxy turns an image URL into an asset ("mp:external/..."). 0 when it did.
static void to_asset(lookup *l)
{
    cJSON *urls = cJSON_CreateObject();
    cJSON_AddItemToArray(cJSON_AddArrayToObject(urls, "urls"), cJSON_CreateString(l->icon));
    char *body = cJSON_PrintUnformatted(urls);
    cJSON_Delete(urls);
    http_response a = body ? http_post_json("/applications/" PLAYING_APP_ID "/external-assets", body, l->token)
                           : (http_response){.status = -1};
    int ok = a.status == 200 && playing_asset(a.body, l->asset, sizeof l->asset) == 0;
    if (!ok) {
        l->asset[0] = 0;
        l->failed |= passing(a.status);
        LOG("playing: no cover from Discord (%d)", a.status);
    }
    free(a.body);
    free(body);
}

static int catalog_allowed(const char *host)
{
    return strcmp(host, "discord.com") == 0;
}

static int catalog_sink(void *user, const void *data, size_t len)
{
    return playing_catalog_feed(user, data, len);
}

// Discord's own game list.
static void ask_discord(lookup *l)
{
    char name[128] = "";
    playing_catalog *c = game_name(l->title, name, sizeof name) == 0 && name[0]
                             ? calloc(1, sizeof *c) : NULL; // 64 KiB: not on this thread's stack
    if (!c)
        return;
    c->name = name;
    // A matched sink deliberately stops http_get_url (which then returns -1).
    int status = http_get_url("https://discord.com/api/v9/applications/detectable", catalog_allowed,
                              32ULL * 1024 * 1024, catalog_sink, c);
    if (!c->id[0]) // a match with an icon ends the list on purpose
        l->failed |= passing(status);
    if (!c->id[0] && c->bare[0]) { // listed without an icon (GTA VI), but its application may have one
        char path[64];
        snprintf(path, sizeof path, "/applications/%s/rpc", c->bare);
        http_response r = http_request("GET", path, NULL, NULL);
        if (r.status != 200 || playing_catalog_icon(c, r.body) != 0)
            LOG("playing: no icon in Discord for %s (%d)", name, r.status);
        l->failed |= passing(r.status);
        free(r.body);
    }
    if (playing_catalog_url(c, l->icon, sizeof l->icon) == 0) {
        to_asset(l);
    } else if (!c->bare[0]) { // started=0: the reply was not the list (an error page, a timeout)
        LOG("playing: not in Discord catalog: %s (%d, started=%d)", name, status, c->started);
    }
    free(c);
}

// PS5 titles on prosperopatches, PS4 on orbispatches: the same API. orbispatches refuses
// CUSB titles as invalid, so only CUSA goes there.
static void ask_patches(lookup *l)
{
    const char *host = strncmp(l->title, "CUSA", 4) == 0 ? "orbispatches.com" : "prosperopatches.com";
    char path[64];
    snprintf(path, sizeof path, "/api/lookup?titleid=%s", l->title);
    http_response r = http_get(host, path);
    if (r.status == 200 && playing_icon_url(r.body, l->icon, sizeof l->icon) == 0)
        to_asset(l);
    else
        LOG("playing: no cover for %s (%d)", l->title, r.status);
    l->failed |= passing(r.status);
    free(r.body);
}

// Sony's own store: the console's param file names the game's store page (PS5). Blocked on most
// consoles, so its failure alone is no reason to ask again.
static void ask_store(lookup *l)
{
    char concept[16], path[64];
    if (playing_concept_id(APPMETA, l->title, concept) != 0 &&
        playing_concept_id(USER_APPMETA, l->title, concept) != 0)
        return;
    snprintf(path, sizeof path, "/en-us/concept/%s", concept);
    http_response s = http_get("store.playstation.com", path);
    if (s.status == 200 && playing_store_icon(s.body, l->icon, sizeof l->icon) == 0)
        to_asset(l);
    else
        LOG("playing: no store icon for %s (%d)", l->title, s.status);
    free(s.body);
}

static void *look_up(void *arg)
{
    lookup *l = arg;
    const int is_ps2 = strncmp(l->title, "PS2:", 4) == 0;

    // Homebrew metadata and PS2 serial covers take priority over remote game databases.
    if (is_ps2) {
        if (ps2_icon(l->title + 4, l->icon, sizeof l->icon) == 0)
            to_asset(l->icon, l->token, l->asset, sizeof l->asset);
    } else if (homebrew_lookup(l->title, l->icon, sizeof l->icon, NULL, 0) == 0) {
        if (to_asset(l->icon, l->token, l->asset, sizeof l->asset) != 0)
            LOG("playing: Discord rejected homebrew icon for %s: %s", l->title, l->icon);
    }

    // A PS2 serial is not a PlayStation title ID; do not send it to the title databases.
    if (!is_ps2 && !l->asset[0]) {
        // The store last: Sony's hosts are blocked by DNS on most jailbroken consoles.
        void (*const discord_first[])(lookup *) = {ask_discord, ask_patches, ask_store};
        void (*const patches_first[])(lookup *) = {ask_patches, ask_discord, ask_store};
        void (*const *ask)(lookup *) = l->source == GAME_COVER_PATCHES_FIRST ? patches_first : discord_first;
        for (int i = 0; i < 3 && !l->asset[0]; i++)
            ask[i](l);
    }

    pthread_mutex_lock(&cover_lock);
    for (int i = 0; i < COVERS; i++) {
        if (covers[i].gen != l->gen || strcmp(covers[i].title, l->title) != 0)
            continue;
        if (l->asset[0]) // nothing found: another source's cover stays
            snprintf(covers[i].cover, sizeof covers[i].cover, "%s", l->asset);
        else if (l->failed && covers[i].tries < COVER_TRIES)
            covers[i].retry = now_ms() + ((int64_t)COVER_RETRY_MS << covers[i].tries++);
    }
    pthread_mutex_unlock(&cover_lock);
    free(l->token);
    free(l);
    return NULL;
}

void playing_cover(const char *title, const char *token, char *out, size_t cap)
{
    out[0] = 0;
    if (!PLAYING_APP_ID[0] || !title[0])
        return;
    const int source = prefs_get("game_cover_source");
    pthread_mutex_lock(&cover_lock);
    int slot = -1, oldest = 0;
    for (int i = 0; i < COVERS; i++) {
        if (strcmp(covers[i].title, title) == 0)
            slot = i;
        if (covers[i].used < covers[oldest].used)
            oldest = i;
    }
    // A new title, or the user chose another source: its old cover shows until the new one is there.
    const int other = slot < 0 || covers[slot].source != source;
    const int start = other || (covers[slot].retry && now_ms() >= covers[slot].retry);
    if (slot < 0) { // the least recently asked title makes room
        slot = oldest;
        snprintf(covers[slot].title, sizeof covers[slot].title, "%s", title);
        covers[slot].cover[0] = 0;
    }
    if (other)
        covers[slot].tries = 0;
    if (start) {
        covers[slot].source = source;
        covers[slot].retry = 0;
        covers[slot].gen = ++cover_clock; // a lookup still under way never writes
    }
    snprintf(out, cap, "%s", covers[slot].cover);
    covers[slot].used = ++cover_clock;
    const unsigned gen = covers[slot].gen;
    pthread_mutex_unlock(&cover_lock);
    if (!start)
        return;

    lookup *l = calloc(1, sizeof *l);
    pthread_t t;
    if (l) {
        snprintf(l->title, sizeof l->title, "%s", title);
        l->gen = gen;
        l->source = source;
        l->token = strdup(token);
    }
    if (!l || !l->token || pthread_create(&t, NULL, look_up, l) != 0) {
        if (l)
            free(l->token);
        free(l);
        pthread_mutex_lock(&cover_lock);
        if (covers[slot].gen == gen)
            covers[slot].retry = 1; // asked again at the next look
        pthread_mutex_unlock(&cover_lock);
        return;
    }
    pthread_detach(t);
}
