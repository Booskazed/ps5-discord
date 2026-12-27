// SPDX-License-Identifier: AGPL-3.0-or-later
// Where a game's cover comes from (src/playing.c) with a made-up network: the order the
// setting asks for, what follows when a source has nothing, and when it is asked again.
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>

// Every lookup's thread is kept, so that the test can wait for its end.
static pthread_t threads[32];
static int thread_count, refuse_threads;

static int keep_thread(pthread_t *t, const pthread_attr_t *attr, void *(*run)(void *), void *arg)
{
    if (refuse_threads)
        return 11; // EAGAIN
    int r = pthread_create(t, attr, run, arg);
    assert(r == 0 && thread_count < 32);
    threads[thread_count++] = *t;
    return r;
}

static int keep_attached(pthread_t t)
{
    (void)t;
    return 0;
}

static char meta[64], homebrew_db[128];
#define APPMETA meta
#define USER_APPMETA "/nonexistent"
#define HOMEBREW_DB homebrew_db
#define pthread_create keep_thread
#define pthread_detach keep_attached
#include "../src/playing.c"
#undef pthread_create
#undef pthread_detach

static void finish(void)
{
    while (thread_count > 0)
        assert(pthread_join(threads[--thread_count], NULL) == 0);
}

static int discord_has, patches_has, store_has, source_pref;
static int bare, rpc_status = 200;  // bare: the list has the game without an icon
static int list_status = 200, patches_status = 404, proxy_status = 200;
static const char *rpc_body = "{\"id\":\"7\",\"icon\":\"fedcba9876543210fedcba9876543210\"}";
static atomic_int hold, waiting; // hold 1: the patch site's answer waits
static char calls[256];
static pthread_mutex_t calls_lock = PTHREAD_MUTEX_INITIALIZER;
static int notify_count;
static char notify_last[200];
static int catalog_status = 200;
static const unsigned char *catalog_gz;
static size_t catalog_gz_len;

void notify_system(const char *context, const char *text, const char *icon)
{
    assert(strcmp(context, "Dcord") == 0 && !icon);
    notify_count++;
    snprintf(notify_last, sizeof notify_last, "%s", text);
}

static void called(const char *who)
{
    pthread_mutex_lock(&calls_lock);
    strcat(calls, who);
    pthread_mutex_unlock(&calls_lock);
}

int prefs_get(const char *key)
{ // only playing_cover asks, on the test's own thread
    assert(strcmp(key, "game_cover_source") == 0);
    return source_pref;
}

#include <stdarg.h>
void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static http_response reply(int status, const char *body)
{
    return (http_response){.status = status, .body = body ? strdup(body) : NULL, .body_len = body ? strlen(body) : 0};
}

http_response http_get(const char *host, const char *path)
{
    if (strcmp(host, "store.playstation.com") == 0) {
        assert(strcmp(path, "/en-us/concept/123") == 0);
        called("S");
        return store_has ? reply(200, STORE_ROLE STORE_IMAGES "s.png\"") : reply(404, "");
    }
    called(strcmp(host, "orbispatches.com") == 0 ? "O" : "P");
    const int has = patches_has;
    while (atomic_load(&hold)) {
        atomic_store(&waiting, 1);
        usleep(1000);
    }
    return has ? reply(200, "{\"success\":true,\"metadata\":{\"icon\":\"https://patch/p.png\"}}") : reply(patches_status, "{}");
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    if (strcmp(method, "GET") == 0) { // the first entry of that name, and never with the sign-in
        assert(strcmp(path, "/applications/7/rpc") == 0 && !json && !token);
        called("R");
        return reply(rpc_status, rpc_status == 200 ? rpc_body : NULL);
    }
    assert(strcmp(method, "POST") == 0 && strstr(path, "/external-assets") && strcmp(token, "t") == 0);
    if (proxy_status != 200)
        return reply(proxy_status, NULL);
    return reply(200, strstr(json, "//patch/")        ? "[{\"external_asset_path\":\"patch\"}]"
                      : strstr(json, "app-icons/7/fedcba9876543210fedcba9876543210.png")
                                                      ? "[{\"external_asset_path\":\"rpc\"}]"
                      : strstr(json, "discordapp")    ? "[{\"external_asset_path\":\"discord\"}]"
                      : strstr(json, "ps2-covers")    ? "[{\"external_asset_path\":\"ps2\"}]"
                      : strstr(json, "homebrew.test") ? "[{\"external_asset_path\":\"homebrew\"}]"
                                                      : "[{\"external_asset_path\":\"store\"}]");
}

int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink, void *user)
{
    (void)limit;
    if (strstr(url, "ps5-homebrew-catalog")) {
        assert(allowed("codeload.github.com") && allowed("github.com") && !allowed("example.com"));
        if (catalog_status != 200)
            return catalog_status;
        // Feed in small chunks to exercise streaming gzip + tar boundary handling.
        for (size_t at = 0; at < catalog_gz_len; at += 17) {
            size_t n = catalog_gz_len - at < 17 ? catalog_gz_len - at : 17;
            if (!sink(user, catalog_gz + at, n))
                return -1;
        }
        return 200;
    }
    assert(allowed("discord.com") && !allowed("example.com"));
    called("D");
#define BARE "{\"id\":\"7\",\"name\":\"Game\",\"icon_hash\":null},{\"id\":\"8\",\"name\":\"Game\"}"
#define FULL "{\"id\":\"1\",\"name\":\"Game\",\"icon_hash\":\"0123456789abcdef0123456789abcdef\"}"
    const char *list = bare && discord_has ? "[" BARE "," FULL "]" : bare ? "[" BARE "]" : discord_has ? "[" FULL "]" : "[]";
    return sink(user, list, strlen(list)) ? list_status : -1;
}

typedef struct {
    const char *path;
    const char *body;
} tar_item;

static void tar_put(unsigned char *buf, size_t *pos, const char *path, const char *body)
{
    unsigned char *hdr = buf + *pos;
    memset(hdr, 0, 512);
    snprintf((char *)hdr, 100, "%s", path);
    snprintf((char *)hdr + 100, 8, "%07o", 0644);
    snprintf((char *)hdr + 124, 12, "%011o", (unsigned)strlen(body));
    memset(hdr + 148, ' ', 8);
    hdr[156] = '0';
    memcpy(hdr + 257, "ustar", 5);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++)
        sum += hdr[i];
    snprintf((char *)hdr + 148, 8, "%06o", sum);
    hdr[155] = ' ';
    *pos += 512;
    size_t len = strlen(body);
    memcpy(buf + *pos, body, len);
    *pos += (len + 511) & ~511u;
}

static size_t make_tar_gz(const tar_item *items, size_t count, unsigned char *out, size_t cap)
{
    static unsigned char tar[32768];
    size_t pos = 0;
    for (size_t i = 0; i < count; i++)
        tar_put(tar, &pos, items[i].path, items[i].body);
    memset(tar + pos, 0, 1024);
    pos += 1024;
    z_stream z = {0};
    assert(deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    z.next_in = tar;
    z.avail_in = (uInt)pos;
    z.next_out = out;
    z.avail_out = (uInt)cap;
    assert(deflate(&z, Z_FINISH) == Z_STREAM_END);
    size_t produced = z.total_out;
    deflateEnd(&z);
    return produced;
}

static const char *ask(const char *title)
{
    static char out[512];
    playing_cover(title, "t", out, sizeof out);
    return out;
}

static void expect(const char *title, int source, int d, int p, int s, const char *order, const char *cover)
{
    calls[0] = 0;
    source_pref = source, discord_has = d, patches_has = p, store_has = s;
    ask(title);
    finish();
    assert(strcmp(calls, order) == 0);
    assert(strcmp(ask(title), cover) == 0 && strcmp(ask(title), cover) == 0);
    assert(thread_count == 0); // nobody is asked again
}

static int slot_of(const char *title)
{
    for (int i = 0; i < COVERS; i++)
        if (strcmp(covers[i].title, title) == 0)
            return i;
    assert(!"in the table");
    return 0;
}

int main(void)
{
    static const char *const titles[] = {"PPSA00001", "PPSA00002", "PPSA00003", "PPSA00004", "PPSA00005",
                                         "PPSA00006", "PPSA00007", "PPSA00008", "PPSA00009", "PPSA00010",
                                         "PPSA00011", "PPSA00012", "PPSA00013", "PPSA00014", "PPSA00015", "PPSA00016",
                                         "CUSA00001"};
    char path[128];
    strcpy(meta, "/tmp/playing-cover-XXXXXX");
    assert(mkdtemp(meta));
    for (size_t i = 0; i < sizeof titles / sizeof *titles; i++) {
        snprintf(path, sizeof path, "%s/%s", meta, titles[i]);
        assert(mkdir(path, 0700) == 0);
        strcat(path, "/param.json");
        FILE *f = fopen(path, "w");
        assert(f);
        fputs("{\"conceptId\":\"123\",\"localizedParameters\":{\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\"Game\"}}}", f);
        fclose(f);
    }

    // Each order, and what follows when a source has nothing.
    expect("PPSA00001", 0, 1, 1, 1, "D", "mp:discord");
    expect("PPSA00002", 1, 1, 0, 1, "PD", "mp:discord");
    expect("PPSA00003", 1, 0, 0, 1, "PDS", "mp:store");
    expect("PPSA00004", 0, 0, 1, 1, "DP", "mp:patch");
    expect("PPSA00005", 0, 0, 0, 1, "DPS", "mp:store");
    expect("CUSA00001", 1, 1, 1, 1, "O", "mp:patch");
    expect("PPSA00006", 1, 0, 0, 0, "PDS", "");

    // Another choice asks again; the old cover shows meanwhile, and stays when nothing is found.
    expect("PPSA00001", 0, 1, 1, 1, "D", "mp:discord");
    source_pref = 1;
    assert(strcmp(ask("PPSA00001"), "mp:discord") == 0);
    finish();
    assert(strcmp(ask("PPSA00001"), "mp:patch") == 0);
    expect("PPSA00001", 0, 0, 0, 0, "DPS", "mp:patch");

    // A lookup that could not start is tried again at the next look.
    calls[0] = 0;
    patches_has = 1;
    source_pref = 1;
    refuse_threads = 1;
    assert(strcmp(ask("PPSA00001"), "mp:patch") == 0 && thread_count == 0);
    refuse_threads = 0;
    ask("PPSA00001");
    assert(thread_count == 1);
    finish();
    assert(strcmp(calls, "P") == 0);

    // Listed without an icon: its application's own, unless another entry of the name has one.
    bare = 1;
    expect("PPSA00008", 0, 0, 1, 1, "DR", "mp:rpc");
    expect("PPSA00009", 0, 1, 1, 1, "D", "mp:discord");
    rpc_body = "{\"icon\":\"../../x\"}";
    expect("PPSA00010", 0, 0, 1, 1, "DRP", "mp:patch");
    rpc_body = "{\"icon\":null}";
    expect("PPSA00011", 0, 0, 0, 0, "DRPS", "");
    assert(!covers[slot_of("PPSA00011")].retry); // everyone answered: not asked again
    bare = 0;

    // A passing failure: asked again later, a few times, and again after another choice.
    list_status = -1, patches_status = -1;
    expect("PPSA00012", 0, 0, 0, 0, "DPS", "");
    const int s = slot_of("PPSA00012");
    for (int i = 1; i <= COVER_TRIES; i++) {
        const int64_t wait = covers[s].retry - now_ms();
        assert(covers[s].tries == i && wait > (COVER_RETRY_MS << (i - 1)) - 5000 && wait <= COVER_RETRY_MS << (i - 1));
        covers[s].retry = 1; // the time has come
        expect("PPSA00012", 0, 0, 0, 0, "DPS", "");
    }
    assert(!covers[s].retry);
    // A repeat that could not start is no new beginning.
    covers[s].retry = refuse_threads = 1;
    ask("PPSA00012");
    assert(covers[s].retry == 1 && covers[s].tries == COVER_TRIES);
    refuse_threads = 0;
    expect("PPSA00012", 0, 0, 0, 0, "DPS", "");
    assert(!covers[s].retry);
    expect("PPSA00012", 1, 0, 0, 0, "PDS", "");
    assert(covers[s].tries == 1 && covers[s].retry);
    covers[s].retry = 1;
    expect("PPSA00012", 1, 0, 1, 0, "P", "mp:patch"); // the site is back
    assert(!covers[s].retry);
    list_status = 200, patches_status = 404;

    // The icon's page could not be asked: that passes too.
    bare = 1, rpc_status = 503;
    expect("PPSA00013", 0, 0, 0, 0, "DRPS", "");
    assert(covers[slot_of("PPSA00013")].retry);
    // Nor could the rest of the list, where another entry of the name may have one.
    rpc_status = 200, list_status = HTTP_CUT;
    expect("PPSA00014", 0, 0, 0, 0, "DRPS", "");
    assert(covers[slot_of("PPSA00014")].retry);
    bare = 0, list_status = 200;

    // Only the patch site, or only Discord's image proxy, could not be asked.
    patches_status = 429;
    expect("PPSA00015", 0, 0, 0, 0, "DPS", "");
    assert(covers[slot_of("PPSA00015")].retry);
    patches_status = 404, proxy_status = 502;
    expect("PPSA00016", 0, 1, 0, 0, "DPS", "");
    assert(covers[slot_of("PPSA00016")].retry);
    proxy_status = 200;

    // The late answer of an old choice never wins.
    discord_has = patches_has = 1;
    source_pref = 1;
    atomic_store(&hold, 1);
    assert(!ask("PPSA00007")[0]);
    while (!atomic_load(&waiting))
        usleep(1000);
    source_pref = 0;
    ask("PPSA00007");
    assert(thread_count == 2);
    assert(pthread_join(threads[--thread_count], NULL) == 0); // the new one
    assert(strcmp(ask("PPSA00007"), "mp:discord") == 0);
    atomic_store(&hold, 0);
    finish();
    assert(strcmp(ask("PPSA00007"), "mp:discord") == 0);

    // Homebrew metadata and PS2 serial covers take priority over remote databases.
    snprintf(homebrew_db, sizeof homebrew_db, "%s/homebrew_metadata.json", meta);
    {
        FILE *f = fopen(homebrew_db, "w");
        assert(f);
        fputs("{"
              "\"PPSA99000\":{\"iconUrl\":\"https://homebrew.test/icon0.png\",\"customDetails\":\"Browsing homebrew apps\"},"
              "\"PPSA99001\":{\"iconUrl\":\"http://homebrew.test/insecure.png\"},"
              "\"PPSA99002\":{\"customDetails\":\"\xe3\x81\x82\xe3\x81\x82\"}"
              "}", f);
        fclose(f);
        char icon[400], det[64], small[5];
        assert(homebrew_lookup("PPSA99000", icon, sizeof icon, det, sizeof det) == 0);
        assert(strcmp(icon, "https://homebrew.test/icon0.png") == 0);
        assert(strcmp(det, "Browsing homebrew apps") == 0);
        assert(homebrew_lookup("PPSA99001", icon, sizeof icon, det, sizeof det) != 0);
        assert(!icon[0] && !det[0]);
        assert(homebrew_lookup("PPSA99002", NULL, 0, small, sizeof small) == 0 && strlen(small) == 3);
        assert(homebrew_lookup("PPSA99999", icon, sizeof icon, det, sizeof det) != 0);
        assert(ps2_icon("SLUS-20312", icon, sizeof icon) == 0 &&
               strcmp(icon, PS2_COVERS "SLUS-20312.jpg") == 0);
        assert(ps2_icon("", icon, sizeof icon) != 0);
        assert(ps2_icon("../secret", icon, sizeof icon) != 0);
        assert(ps2_icon("SLUS/20312", icon, sizeof icon) != 0);
        assert(ps2_icon(".hidden", icon, sizeof icon) != 0);
    }
    expect("PPSA99000", 0, 1, 1, 1, "", "mp:homebrew");
    expect("PS2:SLUS-20312", 0, 1, 1, 1, "", "mp:ps2");
    expect("PS2:../bad", 0, 1, 1, 1, "", "");
    unlink(homebrew_db);
    // Remote catalog sync: install on first run, skip when unchanged, merge only new apps,
    // preserve local overrides, notify on install/update, and heal invalid local JSON.
    {
        unsigned char gz[16384];
        char tmp_dst[136], icon[400], det[64];
        snprintf(tmp_dst, sizeof tmp_dst, "%s.tmp", homebrew_db);
        static const tar_item v1[] = {
            {"ps5-homebrew-catalog-main/README.md", "ignored"},
            {"ps5-homebrew-catalog-main/apps/BAD.json", "{\"titleid\":\"BAD\",\"icon_url\":\"https://x/bad.png\"}"},
            {"ps5-homebrew-catalog-main/apps/PPSA99001.json", "{\"titleid\":\"PPSA99001\",\"icon_url\":\"http://x/http.png\"}"},
            {"ps5-homebrew-catalog-main/apps/PPSA99000.json",
             "{\"titleid\":\"PPSA99000\",\"icon_url\":\"https://cat.test/prospero.png\",\"source_repo\":\"https://github.com/darkxex/ProsperoStore\"}"},
            {"ps5-homebrew-catalog-main/apps/PPSA99203.json",
             "{\"titleid\":\"PPSA99203\",\"icon_url\":\"https://cat.test/ps5sx2.png\",\"source_repo\":\"https://github.com/Swordpdf/PS5SX2\"}"},
        };
        static const tar_item v2[] = {
            {"ps5-homebrew-catalog-main/apps/PPSA99000.json",
             "{\"titleid\":\"PPSA99000\",\"icon_url\":\"https://cat.test/changed.png\"}"},
            {"ps5-homebrew-catalog-main/apps/PPSA99203.json",
             "{\"titleid\":\"PPSA99203\",\"icon_url\":\"https://cat.test/ps5sx2.png\"}"},
            {"ps5-homebrew-catalog-main/apps/PPSA99303.json",
             "{\"titleid\":\"PPSA99303\",\"icon_url\":\"https://cat.test/ps5sx3.png\",\"source_repo\":\"https://github.com/Swordpdf/PS5SX3\"}"},
        };

        // 1. Fresh install notifies with total count.
        catalog_status = 200;
        catalog_gz = gz;
        catalog_gz_len = make_tar_gz(v1, sizeof v1 / sizeof *v1, gz, sizeof gz);
        notify_count = 0;
        assert(sync_homebrew_now(homebrew_db) == 0);
        assert(access(tmp_dst, F_OK) != 0);
        assert(notify_count == 1 && strcmp(notify_last, "Homebrew metadata installed (2 apps).") == 0);
        assert(homebrew_lookup("PPSA99000", icon, sizeof icon, det, sizeof det) == 0 &&
               strcmp(icon, "https://cat.test/prospero.png") == 0);
        assert(homebrew_lookup("PPSA99203", icon, sizeof icon, det, sizeof det) == 0 &&
               strcmp(icon, "https://cat.test/ps5sx2.png") == 0);

        // 2. Unchanged catalog does not notify or rewrite.
        assert(sync_homebrew_now(homebrew_db) == 0);
        assert(notify_count == 1);

        // 3. Customize PPSA99000 locally, then sync v2 with 1 new app: override survives.
        FILE *f = fopen(homebrew_db, "w");
        assert(f);
        fputs("{\"PPSA99000\":{\"iconUrl\":\"https://custom.test/p.png\",\"customDetails\":\"Browsing\"},"
              "\"PPSA99203\":{\"iconUrl\":\"https://cat.test/ps5sx2.png\"}}", f);
        fclose(f);
        catalog_gz_len = make_tar_gz(v2, sizeof v2 / sizeof *v2, gz, sizeof gz);
        assert(sync_homebrew_now(homebrew_db) == 0);
        assert(notify_count == 2 && strcmp(notify_last, "Homebrew metadata updated (1 new app).") == 0);
        assert(homebrew_lookup("PPSA99000", icon, sizeof icon, det, sizeof det) == 0 &&
               strcmp(icon, "https://custom.test/p.png") == 0 && strcmp(det, "Browsing") == 0);
        assert(homebrew_lookup("PPSA99303", icon, sizeof icon, det, sizeof det) == 0 &&
               strcmp(icon, "https://cat.test/ps5sx3.png") == 0);

        // 4. Failed download keeps local file and does not notify.
        catalog_status = 500;
        assert(sync_homebrew_now(homebrew_db) != 0);
        assert(notify_count == 2);
        assert(homebrew_lookup("PPSA99303", icon, sizeof icon, det, sizeof det) == 0);

        // 5. Invalid local JSON (trailing comma) is healed on the next successful sync.
        f = fopen(homebrew_db, "w");
        assert(f);
        fputs("{\"PPSA99000\":{\"iconUrl\":\"https://x/a.png\"},}", f);
        fclose(f);
        catalog_status = 200;
        assert(sync_homebrew_now(homebrew_db) == 0);
        assert(notify_count == 3 && strcmp(notify_last, "Homebrew metadata installed (3 apps).") == 0);
        assert(homebrew_lookup("PPSA99303", icon, sizeof icon, det, sizeof det) == 0);
        unlink(homebrew_db);
    }
    // playing_now clears detail and custom_activity on every call.
    {
        char title[16], name[128];
        snprintf(detail, sizeof detail, "stale");
        custom_activity = 1;
        playing_now(title, name, sizeof name);
        assert(!playing_detail()[0] && playing_custom_activity() == 0);
    }

    for (size_t i = 0; i < sizeof titles / sizeof *titles; i++) {
        snprintf(path, sizeof path, "%s/%s/param.json", meta, titles[i]);
        unlink(path);
        *strrchr(path, '/') = 0;
        rmdir(path);
    }
    rmdir(meta);
    puts("playing cover: ok");
    return 0;
}
