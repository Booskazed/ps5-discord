// SPDX-License-Identifier: AGPL-3.0-or-later
#include "playing.h"
#include "prefs.h"

#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdatomic.h>
#include <time.h>

#ifdef __PROSPERO__
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#endif

#include <cJSON.h>
#include <zlib.h>

#include "capture_io.h"
#include "http.h"
#include "log.h"

#ifndef APPMETA // tests/playing_cover.c has its own
#define APPMETA "/system_data/priv/appmeta" // the console's copy of each title's param file
#define USER_APPMETA "/user/appmeta"
#endif
#ifndef HOMEBREW_DB // tests/playing_cover.c has its own
#define HOMEBREW_DB "/data/dcord/homebrew_metadata.json"     // the user's: only ever read
#define HOMEBREW_CATALOG "/data/dcord/homebrew_catalog.json" // ours: the downloaded list
#define HOMEBREW_STAMP "/data/dcord/homebrew_catalog.try"    // written before each download
#endif
#define HOMEBREW_DB_MAX (256 * 1024)
#define CATALOG_AGE (24 * 60 * 60) // seconds: a list we have is asked for again after a day
#define CATALOG_WAIT (60 * 60)     // and a failed download not before an hour, restarts included
#define HOMEBREW_CATALOG_URL "https://codeload.github.com/darkxex/ps5-homebrew-catalog/tar.gz/refs/heads/main"
#define HOMEBREW_TAR_MAX (16ULL * 1024 * 1024)
#define HOMEBREW_DECOMP_MAX (64ULL * 1024 * 1024)
#define HOMEBREW_APP_MAX 16384
#define OWN_TITLE "PPSA99072"
#define PS5SX2_TITLE "PPSA99203"
#define PS2_COVERS "https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/"
#define PS2_STATE_MAX (96 * 1024)
#define PS2_TRY_MS 1500 // for one of the emulator's addresses
#define PS2_ROUND_MS 4000 // for all of them together

enum { GAME_COVER_DISCORD_FIRST, GAME_COVER_PATCHES_FIRST }; // the pref game_cover_source

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *buf = malloc(65537); // param files are a few KB
    size_t n = buf ? fread(buf, 1, 65536, f) : 0;
    fclose(f);
    if (buf)
        buf[n] = 0;
    *len = n;
    return buf;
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

// Discord drops a frame with broken UTF-8, so text from outside is checked first.
static int utf8_ok(const char *text)
{
    const unsigned char *s = (const unsigned char *)text;
    while (*s) {
        const int more = *s < 0x80 ? 0 : *s >= 0xC2 && *s < 0xE0 ? 1 : (*s & 0xF0) == 0xE0 ? 2
                       : *s >= 0xF0 && *s < 0xF5 ? 3 : -1;
        if (more < 0 || (*s == 0xE0 && s[1] < 0xA0) || (*s == 0xED && s[1] > 0x9F) ||
            (*s == 0xF0 && s[1] < 0x90) || (*s == 0xF4 && s[1] > 0x8F))
            return 0;
        s++;
        for (int i = 0; i < more; i++, s++)
            if ((*s & 0xC0) != 0x80)
                return 0;
    }
    return 1;
}

// A metadata file, or NULL when there is none. Nothing is used from a damaged, unreadable or too
// large one, and it is left as it is; the log says so once per state of the file.
static cJSON *read_metadata(const char *path)
{
    static _Atomic int64_t told[2]; // the user's file and our list
    FILE *f = fopen(path, "rb");
    if (!f && errno == ENOENT)
        return NULL;
    struct stat st = {0};
    const char *wrong = NULL;
    cJSON *j = NULL;
    char *buf = f && fstat(fileno(f), &st) == 0 ? malloc(HOMEBREW_DB_MAX + 1) : NULL;
    const size_t n = buf ? fread(buf, 1, HOMEBREW_DB_MAX + 1, f) : 0;
    if (!buf || ferror(f)) {
        wrong = "cannot be read";
    } else if (n > HOMEBREW_DB_MAX) {
        wrong = "is larger than 256 KiB";
    } else {
        buf[n] = 0;
        if (strlen(buf) == n && utf8_ok(buf))
            j = cJSON_ParseWithOpts(buf, NULL, 1);
        if (!cJSON_IsObject(j)) {
            cJSON_Delete(j);
            j = NULL;
            wrong = "is not a valid JSON object in UTF-8";
        }
    }
    free(buf);
    if (f)
        fclose(f);
    const int64_t state = (int64_t)st.st_mtime * 1000003 + (int64_t)st.st_size + 1;
    if (wrong && atomic_exchange(&told[strcmp(path, HOMEBREW_CATALOG) == 0], state) != state)
        LOG("playing: %s %s: nothing is used from it", path, wrong);
    return j;
}

// Reads iconUrl and/or customDetails for title from a metadata file in a single parse.
// Returns 0 when at least one requested field was found.
static int homebrew_lookup(const char *path, const char *title, char *icon, size_t icap, char *det, size_t dcap)
{
    if (icon && icap)
        icon[0] = 0;
    if (det && dcap)
        det[0] = 0;
    cJSON *j = title[0] ? read_metadata(path) : NULL;
    cJSON *entry = cJSON_GetObjectItemCaseSensitive(j, title);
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
    int seen;
    unsigned char out[16384]; // not on the lookup thread's stack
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
    cJSON *app = utf8_ok(json) ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(app)) {
        cJSON_Delete(app);
        return;
    }
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(app, "titleid"));
    const char *icon = cJSON_GetStringValue(cJSON_GetObjectItem(app, "icon_url"));
    const char *page = cJSON_GetStringValue(cJSON_GetObjectItem(app, "source_repo"));
    if (valid_title_id(id) && icon && strncmp(icon, "https://", 8) == 0 && strlen(icon) < 400) {
        s->seen++;
        if (!cJSON_GetObjectItemCaseSensitive(s->db, id)) {
            cJSON *entry = cJSON_CreateObject();
            if (entry) {
                cJSON_AddStringToObject(entry, "iconUrl", icon);
                if (page && strncmp(page, "https://", 8) == 0 && strlen(page) < 400)
                    cJSON_AddStringToObject(entry, "pageUrl", page);
                if (!cJSON_AddItemToObject(s->db, id, entry))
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
    s->z.next_in = (Bytef *)data;
    s->z.avail_in = (uInt)len;
    while (s->z.avail_in > 0 && !s->err && !s->gz_done) {
        s->z.next_out = s->out;
        s->z.avail_out = sizeof s->out;
        int rc = inflate(&s->z, Z_NO_FLUSH);
        size_t produced = sizeof s->out - s->z.avail_out;
        if (produced) {
            s->decomp_total += produced;
            if (s->decomp_total > HOMEBREW_DECOMP_MAX) {
                s->err = 1;
                break;
            }
            tar_feed(s, s->out, produced);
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

static void retry_listed(const cJSON *db, const char *own);

// Downloads the community's list into dst, which is replaced only by a complete one. title is the
// one being looked up. 0, or -1 when nothing was saved.
static int sync_homebrew_now(const char *dst, const char *title)
{
    homebrew_sync *s = calloc(1, sizeof *s);
    cJSON *db = s ? cJSON_CreateObject() : NULL;
    if (!db || inflateInit2(&s->z, 16 + MAX_WBITS) != Z_OK) {
        cJSON_Delete(db);
        free(s);
        return -1;
    }
    s->db = db;
    int status = http_get_url(HOMEBREW_CATALOG_URL, catalog_repo_allowed, HOMEBREW_TAR_MAX, gzip_sink, s);
    inflateEnd(&s->z);
    const int whole = status == 200 && s->gz_done && s->tar_done && !s->err && s->seen > 0;
    if (!whole)
        LOG("playing: homebrew catalog sync failed (status=%d gz=%d tar=%d err=%d seen=%d)",
            status, s->gz_done, s->tar_done, s->err, s->seen);
    free(s);
    if (!whole) {
        cJSON_Delete(db);
        return -1;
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
            if (ok && rename(tmp, dst) != 0)
                ok = 0;
        }
        if (!ok) {
            LOG("playing: failed to save %s (%s)", dst, strerror(errno));
            unlink(tmp);
        }
    } else {
        LOG("playing: homebrew catalog too large (%zu bytes, max %d)", text_len, HOMEBREW_DB_MAX);
    }
    if (ok) {
        LOG("playing: homebrew catalog saved (%d apps, %zu bytes)", cJSON_GetArraySize(db), text_len + 1);
        retry_listed(db, title);
    }
    free(text);
    cJSON_Delete(db);
    return ok ? 0 : -1;
}

// Is path missing, or was it written at least age seconds ago (or later than now: the clock was set)?
// Up to two seconds later is a file just written: time() can be behind the clock that stamps files.
static int older_than(const char *path, int64_t age)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return errno == ENOENT;
    const int64_t since = (int64_t)time(NULL) - (int64_t)st.st_mtime;
    return since < -2 || since >= age;
}

// May the list be downloaded now? The try is noted first, so that it counts however it ends.
static int catalog_due(void)
{
    if (!older_than(HOMEBREW_CATALOG, CATALOG_AGE) || !older_than(HOMEBREW_STAMP, CATALOG_WAIT))
        return 0;
    FILE *f = fopen(HOMEBREW_STAMP, "wb");
    if (!f)
        return 0;
    const int wrote = fputs("Dcord wrote this before its last download of the homebrew list.\n", f) >= 0;
    return fclose(f) == 0 && wrote;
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
                     memcmp(s, "PPXA", 4) && memcmp(s, "CUSB", 4) &&
                     memcmp(s, "DCSI", 4))) // Dcord's sign-in browser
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

#else
static uint32_t own_ip(void)
{
    return 0;
}
#endif

static int go_on(void)
{
    return 1;
}

// Plain HTTP/1.0 GET of the emulator's state from the console itself, over by the deadline
// (cap_clock_ms). The JSON body replaces buf; 0 or -1.
static int local_get(uint32_t addr, int port, uint64_t deadline, char *buf, size_t cap)
{
    static const char ask[] = "GET /api/state HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = addr;
    size_t got = 0;
    if (cap_connect(fd, (struct sockaddr *)&sa, sizeof sa, deadline, go_on) == 0 &&
        cap_upload(fd, (const uint8_t *)ask, sizeof ask - 1, deadline, go_on) == 0) {
        // A server that does not hang up: what came by the deadline may be all of it.
        for (uint64_t now; got < cap - 1 && (now = cap_clock_ms()) < deadline;) {
            ssize_t r = recv(fd, buf + got, cap - 1 - got, 0);
            if (r > 0) {
                got += (size_t)r;
                continue;
            }
            if (r == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
                break;
            struct pollfd p = {.fd = fd, .events = POLLIN};
            poll(&p, 1, (int)(deadline - now));
        }
    }
    close(fd);
    buf[got] = 0;
    // Take the JSON itself, whatever surrounds it (headers or chunked framing).
    char *start = strchr(buf, '{'), *end = strrchr(buf, '}');
    if (!start || !end || end < start)
        return -1;
    end[1] = 0;
    memmove(buf, start, strlen(start) + 1);
    return utf8_ok(buf) ? 0 : -1;
}

static int ps2_ports[] = {8844, 8845}; // tests/playing_cover.c has its own

// The PS2 game PS5SX2 is running: 0 with its serial and title, 1 while browsing, -1 if unavailable.
// Takes PS2_ROUND_MS at most.
static int ps2_now(char *serial, size_t scap, char *name, size_t ncap)
{
    const uint32_t addrs[2] = {htonl(INADDR_LOOPBACK), own_ip()};
    const uint64_t end = cap_clock_ms() + PS2_ROUND_MS;
    char *buf = malloc(PS2_STATE_MAX);
    if (!buf)
        return -1;
    int result = -1;
    for (size_t i = 0; i < sizeof ps2_ports / sizeof *ps2_ports && result != 0; i++) {
        for (size_t k = 0; k < 2; k++) {
            uint64_t until = cap_clock_ms() + PS2_TRY_MS;
            if (until > end)
                until = end;
            if (!addrs[k] || local_get(addrs[k], ps2_ports[i], until, buf, PS2_STATE_MAX) != 0)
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
            if (mode && strcmp(mode, "game") == 0 && s && s[0] && t && t[0]) {
                snprintf(serial, scap, "%s", s);
                utf8_cut(serial);
                snprintf(name, ncap, "%s", t);
                utf8_cut(name);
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

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// What the running title adds to its name: the user's own detail line, and PS5SX2's game. Files and
// the emulator are asked on a thread of their own, one round at a time; the gateway thread starts a
// round at each look while a title runs, and shows what the last one found.
#define EXTRA_AGE_MS 40000 // two looks: older than that nobody asked (sharing was off)
typedef struct {
    char title[16];  // whose this is
    char ps2[16];    // "PS2:<serial>" and its name, while PS5SX2 runs a game
    char name[128], detail[64];
    int64_t at;      // when it was found (now_ms), 0 not yet
    int missed;      // the emulator did not answer the last round
    unsigned gen;    // extra_gen when its round began
} extra_info;
static pthread_mutex_t extra_lock = PTHREAD_MUTEX_INITIALIZER;
static char extra_wanted[16]; // the title in front at the last look
static int64_t extra_looked;  // and when that was
static unsigned extra_gen;    // counts the times that began anew: an older round's finding is dropped
static extra_info extra;
static atomic_int extra_busy; // one thread at a time

// The user's customDetails. The file is read again only for another title or after a change.
static void own_details(const char *title, char *out, size_t cap)
{
    static char last[16], text[64]; // only the one thread is here
    static struct stat was;
    struct stat st = {0};
    if (stat(HOMEBREW_DB, &st) != 0)
        memset(&st, 0, sizeof st);
    if (strcmp(title, last) != 0 || st.st_ctim.tv_sec != was.st_ctim.tv_sec ||
        st.st_ctim.tv_nsec != was.st_ctim.tv_nsec || st.st_size != was.st_size || st.st_ino != was.st_ino) {
        homebrew_lookup(HOMEBREW_DB, title, NULL, 0, text, sizeof text);
        snprintf(last, sizeof last, "%s", title);
        was = st;
    }
    snprintf(out, cap, "%s", text);
}

static void *extra_round(void *arg)
{
    extra_info *x = arg;
    int state = 1;
    own_details(x->title, x->detail, sizeof x->detail);
    if (strcmp(x->title, PS5SX2_TITLE) == 0) {
        char serial[16] = "";
        state = ps2_now(serial, sizeof serial, x->name, sizeof x->name);
        // In English like the game names: others read this on the profile, in any language.
        if (state == 0) {
            snprintf(x->ps2, sizeof x->ps2, "PS2:%.11s", serial);
            utf8_cut(x->ps2);
            snprintf(x->detail, sizeof x->detail, "Playing PS2 via PS5SX2");
        } else if (state == 1) {
            snprintf(x->detail, sizeof x->detail, "Browsing PS2 library");
        }
    }
    x->at = now_ms();
    pthread_mutex_lock(&extra_lock);
    if (x->gen == extra_gen) { // else another title is in front by now, or sharing was off
        if (state < 0 && extra.ps2[0] && !extra.missed) { // busy for once: the game goes on
            extra.at = x->at;
            extra.missed = 1;
        } else {
            if (strcmp(x->ps2, extra.ps2) != 0)
                LOG("playing: PS5SX2 runs %s", x->ps2[0] ? x->ps2 : state < 0 ? "?" : "no game");
            extra = *x;
        }
    }
    pthread_mutex_unlock(&extra_lock);
    free(x);
    atomic_store(&extra_busy, 0);
    return NULL;
}

void playing_forget(void)
{
    pthread_mutex_lock(&extra_lock);
    extra_gen++; // also when no title is in front at the next look
    extra_wanted[0] = 0; // so the next look begins anew
    memset(&extra, 0, sizeof extra);
    pthread_mutex_unlock(&extra_lock);
}

// Is title still what a signed-in account shares? Else the gateway thread looks no more, or at another.
static int still_shared(const char *title)
{
    pthread_mutex_lock(&extra_lock);
    const int yes = strcmp(extra_wanted, title) == 0 && now_ms() - extra_looked < EXTRA_AGE_MS;
    pthread_mutex_unlock(&extra_lock);
    return yes && prefs_get("share_game");
}

// Puts the last round's findings for title in place, and starts the next round. Never waits.
static void add_extra(char title[16], char *name, size_t cap, char *detail, size_t dcap)
{
    char front[16];
    snprintf(front, sizeof front, "%s", title);
    pthread_mutex_lock(&extra_lock);
    extra_looked = now_ms();
    if (strcmp(extra_wanted, front) != 0 || extra_looked - extra.at >= EXTRA_AGE_MS) {
        extra_gen += strcmp(extra_wanted, front) != 0;
        memcpy(extra_wanted, front, sizeof front);
        memset(&extra, 0, sizeof extra);
    }
    if (extra.at) {
        snprintf(detail, dcap, "%s", extra.detail);
        if (extra.ps2[0]) {
            memcpy(title, extra.ps2, sizeof extra.ps2);
            snprintf(name, cap, "%s", extra.name);
        }
    }
    const unsigned gen = extra_gen;
    pthread_mutex_unlock(&extra_lock);
    if (!front[0] || atomic_exchange(&extra_busy, 1))
        return;
    extra_info *x = calloc(1, sizeof *x);
    pthread_attr_t attr;
    pthread_t t;
    int started = 0;
    if (x && pthread_attr_init(&attr) == 0) {
        memcpy(x->title, front, sizeof front);
        x->gen = gen;
        pthread_attr_setstacksize(&attr, 256 * 1024);
        started = pthread_create(&t, &attr, extra_round, x) == 0;
        pthread_attr_destroy(&attr);
    }
    if (started) {
        pthread_detach(t);
    } else {
        free(x);
        atomic_store(&extra_busy, 0);
    }
}

void playing_now(char title[16], char *name, size_t cap, char *detail, size_t dcap)
{
    static char last_title[16], last_name[128];
    name[0] = detail[0] = 0;
    playing_title(title);
    if (title[0] && strcmp(title, last_title) != 0) {
        if (game_name(title, last_name, sizeof last_name) == 0) {
            snprintf(last_title, sizeof last_title, "%s", title);
        } else {
            last_title[0] = 0;
            last_name[0] = 0; // no "Playing PPSA01325"
        }
    }
    if (title[0])
        snprintf(name, cap, "%s", last_name);
    add_extra(title, name, cap, detail, dcap);
    if (!name[0]) // no game, no line
        detail[0] = 0;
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

// After a new list arrived: the titles in it that have no cover are looked up again. Not own, the
// one whose lookup fetched the list.
static void retry_listed(const cJSON *db, const char *own)
{
    pthread_mutex_lock(&cover_lock);
    for (int i = 0; i < COVERS; i++)
        if (covers[i].title[0] && !covers[i].cover[0] && strcmp(covers[i].title, own) != 0 &&
            cJSON_GetObjectItemCaseSensitive(db, covers[i].title))
            covers[i].source = -1;
    pthread_mutex_unlock(&cover_lock);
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
    int last;                   // and this is the last time they are asked
    int left;                   // the title went before the list was asked for: look again if it returns
    int later;                  // the list could not be downloaded: look again in an hour
    int known;                  // a source has the title, with or without a usable picture
    char icon[400], asset[512]; // the source's picture; what Discord made of it
} lookup;

// Discord's proxy turns an image URL into an asset ("mp:external/..."). 0 when it did.
static void to_asset(lookup *l)
{
    l->known = 1;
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
    l->known |= c->bare[0] != 0;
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
// consoles, so its failure alone is no reason to ask again, nor to leave the homebrew list out.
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

// The community's homebrew list, asked last. Downloaded only here, and only while a signed-in
// account shares the title and every other source answered that it does not know it. 1 with l->icon.
static int ask_homebrew_list(lookup *l)
{
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER; // a second lookup waits for the first's list
    pthread_mutex_lock(&one);
    int found = homebrew_lookup(HOMEBREW_CATALOG, l->title, l->icon, sizeof l->icon, NULL, 0) == 0;
    if (!found && !l->known && !l->failed && !(l->left = !still_shared(l->title)) && catalog_due() &&
        sync_homebrew_now(HOMEBREW_CATALOG, l->title) == 0)
        found = homebrew_lookup(HOMEBREW_CATALOG, l->title, l->icon, sizeof l->icon, NULL, 0) == 0;
    // No fresh list yet, its download failed: once more when the next try is allowed.
    l->later = !found && !l->known && !l->failed && !l->left && older_than(HOMEBREW_CATALOG, CATALOG_AGE);
    pthread_mutex_unlock(&one);
    return found;
}

static void *look_up(void *arg)
{
    lookup *l = arg;
    const int is_ps2 = strncmp(l->title, "PS2:", 4) == 0;

    // What the user wrote into their own file comes first.
    if (is_ps2) {
        if (ps2_icon(l->title + 4, l->icon, sizeof l->icon) == 0)
            to_asset(l);
    } else if (homebrew_lookup(HOMEBREW_DB, l->title, l->icon, sizeof l->icon, NULL, 0) == 0) {
        to_asset(l);
        if (!l->asset[0])
            LOG("playing: no asset for homebrew icon %s: %s", l->title, l->icon);
    }

    // A PS2 serial is not a PlayStation title ID; do not send it to the title databases.
    if (!is_ps2 && !l->asset[0]) {
        // The store last: Sony's hosts are blocked by DNS on most jailbroken consoles.
        void (*const discord_first[])(lookup *) = {ask_discord, ask_patches, ask_store};
        void (*const patches_first[])(lookup *) = {ask_patches, ask_discord, ask_store};
        void (*const *ask)(lookup *) = l->source == GAME_COVER_PATCHES_FIRST ? patches_first : discord_first;
        for (int i = 0; i < 3 && !l->asset[0]; i++)
            ask[i](l);
        // While a source could not be asked, it may still know the title.
        if (!l->asset[0] && (!l->failed || l->last) && ask_homebrew_list(l))
            to_asset(l);
    }

    pthread_mutex_lock(&cover_lock);
    for (int i = 0; i < COVERS; i++) {
        if (covers[i].gen != l->gen || strcmp(covers[i].title, l->title) != 0)
            continue;
        if (l->asset[0]) // nothing found: another source's cover stays
            snprintf(covers[i].cover, sizeof covers[i].cover, "%s", l->asset);
        else if (l->failed && covers[i].tries < COVER_TRIES)
            covers[i].retry = now_ms() + ((int64_t)COVER_RETRY_MS << covers[i].tries++);
        else if (l->left)
            covers[i].retry = 1;
        else if (l->later)
            covers[i].retry = now_ms() + CATALOG_WAIT * 1000LL;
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
    const int last = covers[slot].tries == COVER_TRIES;
    pthread_mutex_unlock(&cover_lock);
    if (!start)
        return;

    lookup *l = calloc(1, sizeof *l);
    pthread_t t;
    if (l) {
        snprintf(l->title, sizeof l->title, "%s", title);
        l->gen = gen;
        l->source = source;
        l->last = last;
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
