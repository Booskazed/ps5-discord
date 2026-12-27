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
static atomic_int hold, waiting; // hold 1: the patch site's answer waits
static char calls[256];
static pthread_mutex_t calls_lock = PTHREAD_MUTEX_INITIALIZER;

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

void log_printf(const char *fmt, ...)
{
    (void)fmt;
}

static http_response reply(int status, const char *body)
{
    return (http_response){.status = status, .body = strdup(body), .body_len = strlen(body)};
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
    return has ? reply(200, "{\"success\":true,\"metadata\":{\"icon\":\"https://patch/p.png\"}}") : reply(404, "{}");
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    assert(strcmp(method, "POST") == 0 && strstr(path, "/external-assets") && strcmp(token, "t") == 0);
    return reply(200, strstr(json, "//patch/")        ? "[{\"external_asset_path\":\"patch\"}]"
                      : strstr(json, "discordapp")    ? "[{\"external_asset_path\":\"discord\"}]"
                      : strstr(json, "ps2-covers")    ? "[{\"external_asset_path\":\"ps2\"}]"
                      : strstr(json, "homebrew.test") ? "[{\"external_asset_path\":\"homebrew\"}]"
                                                      : "[{\"external_asset_path\":\"store\"}]");
}

int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink, void *user)
{
    (void)url, (void)limit;
    assert(allowed("discord.com") && !allowed("example.com"));
    called("D");
    const char *list = discord_has ? "[{\"id\":\"1\",\"name\":\"Game\",\"icon_hash\":\"0123456789abcdef0123456789abcdef\"}]" : "[]";
    return sink(user, list, strlen(list)) ? 200 : -1;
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

int main(void)
{
    static const char *const titles[] = {"PPSA00001", "PPSA00002", "PPSA00003", "PPSA00004", "PPSA00005",
                                         "PPSA00006", "PPSA00007", "CUSA00001"};
    char path[128];
    strcpy(meta, "/tmp/playing-cover-XXXXXX");
    assert(mkdtemp(meta));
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
    // playing_now clears detail and custom_activity on every call.
    {
        char title[16], name[128];
        snprintf(detail, sizeof detail, "stale");
        custom_activity = 1;
        playing_now(title, name, sizeof name);
        assert(!playing_detail()[0] && playing_custom_activity() == 0);
    }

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
