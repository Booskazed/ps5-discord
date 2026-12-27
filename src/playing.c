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

#include "http.h"
#include "log.h"

#ifndef APPMETA // tests/playing_cover.c has its own
#define APPMETA "/system_data/priv/appmeta" // the console's copy of each title's param file
#define USER_APPMETA "/user/appmeta"
#endif
#ifndef HOMEBREW_DB // tests/playing_cover.c has its own
#define HOMEBREW_DB "/data/dcord/homebrew_metadata.json"
#endif
#define HOMEBREW_DB_MAX (256 * 1024)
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

int playing_install_homebrew_db(const char *dst, const char *src)
{
    if (!dst || !dst[0] || !src || !src[0])
        return -1;
    struct stat st;
    if (stat(dst, &st) == 0)
        return 0; // keep existing user file
    if (errno != ENOENT) {
        LOG("playing: cannot stat %s (%s)", dst, strerror(errno));
        return -1;
    }
    size_t len = 0;
    char *buf = slurp_limit(src, HOMEBREW_DB_MAX, &len);
    if (!buf || !len) {
        LOG("playing: bundled %s unavailable (%s)", src, buf ? "empty" : strerror(errno));
        free(buf);
        return -1;
    }
    if (len >= HOMEBREW_DB_MAX) {
        LOG("playing: bundled %s exceeds %d bytes", src, HOMEBREW_DB_MAX);
        free(buf);
        return -1;
    }
    cJSON *j = cJSON_Parse(buf);
    if (!cJSON_IsObject(j)) {
        LOG("playing: bundled %s is not a valid JSON object", src);
        cJSON_Delete(j);
        free(buf);
        return -1;
    }
    cJSON_Delete(j);

    char tmp[512];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", dst);
    if (n < 0 || (size_t)n >= sizeof tmp) {
        free(buf);
        return -1;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        LOG("playing: cannot create %s (%s)", tmp, strerror(errno));
        free(buf);
        return -1;
    }
    int ok = fwrite(buf, 1, len, f) == len && fflush(f) == 0;
    if (fclose(f) != 0)
        ok = 0;
    free(buf);
    if (!ok || rename(tmp, dst) != 0) {
        LOG("playing: failed to install %s (%s)", dst, strerror(errno));
        unlink(tmp);
        return -1;
    }
    LOG("playing: installed %s (%zu bytes)", dst, len);
    return 0;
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
    if (match && id && id[0] && strlen(id) < sizeof c->id && strspn(id, "0123456789") == strlen(id) &&
        hash && strlen(hash) == 32 && strspn(hash, "0123456789abcdef") == 32) {
        memcpy(c->id, id, strlen(id) + 1);
        memcpy(c->hash, hash, sizeof c->hash);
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
static struct {
    char title[16], cover[512];
    unsigned used, gen; // gen: which lookup owns the entry (a stale one never writes)
    int source;         // the pref game_cover_source it was looked up with
} covers[COVERS];
static unsigned cover_clock;

typedef struct {
    char title[16];
    char *token;
    unsigned gen;
    int source;
    char icon[400], asset[512]; // the source's picture; what Discord made of it
} lookup;

// Discord's proxy turns an image URL into an asset ("mp:external/..."). 0 when it did.
static int to_asset(const char *icon, const char *token, char *asset, size_t cap)
{
    cJSON *urls = cJSON_CreateObject();
    cJSON_AddItemToArray(cJSON_AddArrayToObject(urls, "urls"), cJSON_CreateString(icon));
    char *body = cJSON_PrintUnformatted(urls);
    cJSON_Delete(urls);
    http_response a = body ? http_post_json("/applications/" PLAYING_APP_ID "/external-assets", body, token)
                           : (http_response){.status = -1};
    int ok = a.status == 200 && playing_asset(a.body, asset, cap) == 0;
    if (!ok) {
        asset[0] = 0;
        LOG("playing: no cover from Discord (%d)", a.status);
    }
    free(a.body);
    free(body);
    return ok ? 0 : -1;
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
    if (playing_catalog_url(c, l->icon, sizeof l->icon) == 0)
        to_asset(l->icon, l->token, l->asset, sizeof l->asset);
    else // started=0: the reply was not the list (an error page, a timeout)
        LOG("playing: not in Discord catalog: %s (%d, started=%d)", name, status, c->started);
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
        to_asset(l->icon, l->token, l->asset, sizeof l->asset);
    else
        LOG("playing: no cover for %s (%d)", l->title, r.status);
    free(r.body);
}

// Sony's own store: the console's param file names the game's store page (PS5).
static void ask_store(lookup *l)
{
    char concept[16], path[64];
    if (playing_concept_id(APPMETA, l->title, concept) != 0 &&
        playing_concept_id(USER_APPMETA, l->title, concept) != 0)
        return;
    snprintf(path, sizeof path, "/en-us/concept/%s", concept);
    http_response s = http_get("store.playstation.com", path);
    if (s.status == 200 && playing_store_icon(s.body, l->icon, sizeof l->icon) == 0)
        to_asset(l->icon, l->token, l->asset, sizeof l->asset);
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
    for (int i = 0; i < COVERS && l->asset[0]; i++) // nothing found: another source's cover stays
        if (covers[i].gen == l->gen && strcmp(covers[i].title, l->title) == 0)
            snprintf(covers[i].cover, sizeof covers[i].cover, "%s", l->asset);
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
    const int start = slot < 0 || covers[slot].source != source;
    if (slot < 0) { // the least recently asked title makes room
        slot = oldest;
        snprintf(covers[slot].title, sizeof covers[slot].title, "%s", title);
        covers[slot].cover[0] = 0;
    }
    if (start) {
        covers[slot].source = source;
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
            covers[slot].source = -1; // asked again at the next look
        pthread_mutex_unlock(&cover_lock);
        return;
    }
    pthread_detach(t);
}
