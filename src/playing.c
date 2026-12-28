// SPDX-License-Identifier: AGPL-3.0-or-later
#include "playing.h"
#include "prefs.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __PROSPERO__
#include <sys/types.h>
#include <sys/sysctl.h>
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
#define OWN_TITLE "PPSA99072"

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

void playing_now(char title[16], char *name, size_t cap)
{
    name[0] = 0;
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
    // The store last: Sony's hosts are blocked by DNS on most jailbroken consoles.
    void (*const discord_first[])(lookup *) = {ask_discord, ask_patches, ask_store};
    void (*const patches_first[])(lookup *) = {ask_patches, ask_discord, ask_store};
    void (*const *ask)(lookup *) = l->source == GAME_COVER_PATCHES_FIRST ? patches_first : discord_first;
    for (int i = 0; i < 3 && !l->asset[0]; i++)
        ask[i](l);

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
