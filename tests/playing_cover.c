// SPDX-License-Identifier: AGPL-3.0-or-later
// Where a game's cover comes from (src/playing.c) with a made-up network: the order the
// setting asks for, what follows when a source has nothing, and when it is asked again. Then the
// homebrew files, the community's list and PS5SX2's state.
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>

// Every lookup's thread is kept, so that the test can wait for its end.
static pthread_t threads[32]; // the test's own thread only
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

static char meta[64], homebrew_db[128], homebrew_catalog[128], homebrew_stamp[128];
#define APPMETA meta
#define USER_APPMETA "/nonexistent"
#define HOMEBREW_DB homebrew_db
#define HOMEBREW_CATALOG homebrew_catalog
#define HOMEBREW_STAMP homebrew_stamp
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
static atomic_int sharing = 1, told_damaged;
static int catalog_status = 200;
static const unsigned char *catalog_gz;
static size_t catalog_gz_len;

static void called(const char *who)
{
    pthread_mutex_lock(&calls_lock);
    strcat(calls, who);
    pthread_mutex_unlock(&calls_lock);
}

int prefs_get(const char *key)
{ // the cover source is only asked on the test's own thread
    if (strcmp(key, "share_game") == 0)
        return atomic_load(&sharing);
    assert(strcmp(key, "game_cover_source") == 0);
    return source_pref;
}

#include <stdarg.h>
void log_printf(const char *fmt, ...)
{
    va_list ap;
    if (strstr(fmt, "nothing is used from it"))
        atomic_fetch_add(&told_damaged, 1);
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
                      : strstr(json, "cat.test")      ? "[{\"external_asset_path\":\"list\"}]"
                                                      : "[{\"external_asset_path\":\"store\"}]");
}

int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink, void *user)
{
    (void)limit;
    if (strstr(url, "ps5-homebrew-catalog")) {
        called("C");
        assert(access(homebrew_stamp, F_OK) == 0); // noted before the download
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

// cut: how many bytes are missing at the end of the tar (its end mark is 1024) in a whole gzip.
static size_t make_tar_gz(const tar_item *items, size_t count, size_t cut, unsigned char *out, size_t cap)
{
    static unsigned char tar[32768];
    size_t pos = 0;
    for (size_t i = 0; i < count; i++)
        tar_put(tar, &pos, items[i].path, items[i].body);
    memset(tar + pos, 0, 1024);
    pos += 1024 - cut;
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
    pthread_mutex_lock(&extra_lock); // as the gateway thread's look leaves it (add_extra)
    snprintf(extra_wanted, sizeof extra_wanted, "%s", title);
    extra_looked = now_ms();
    pthread_mutex_unlock(&extra_lock);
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

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(text, 1, strlen(text), f) == strlen(text) && fclose(f) == 0);
}

static int holds(const char *path, const char *text)
{
    static char buf[4096];
    FILE *f = fopen(path, "rb");
    assert(f);
    buf[fread(buf, 1, sizeof buf - 1, f)] = 0;
    fclose(f);
    return strcmp(buf, text) == 0;
}

static void aged(const char *path, int64_t seconds)
{
    struct timespec t[2] = {{0}, {0}};
    t[0].tv_sec = t[1].tv_sec = time(NULL) - (time_t)seconds;
    assert(utimensat(AT_FDCWD, path, t, 0) == 0);
}

// The user's own file: read as it is, never written, and nothing is used from a damaged one.
static void homebrew_files(void)
{
    char icon[400], det[64], small[5];
    snprintf(homebrew_db, sizeof homebrew_db, "%s/homebrew_metadata.json", meta);
    put(homebrew_db, "{"
        "\"PPSA99000\":{\"iconUrl\":\"https://homebrew.test/icon0.png\",\"customDetails\":\"Browsing homebrew apps\"},"
        "\"PPSA99001\":{\"iconUrl\":\"http://homebrew.test/insecure.png\"},"
        "\"PPSA99002\":{\"customDetails\":\"\xe3\x81\x82\xe3\x81\x82\"}"
        "}");
    assert(homebrew_lookup(homebrew_db, "PPSA99000", icon, sizeof icon, det, sizeof det) == 0);
    assert(strcmp(icon, "https://homebrew.test/icon0.png") == 0);
    assert(strcmp(det, "Browsing homebrew apps") == 0);
    assert(homebrew_lookup(homebrew_db, "PPSA99001", icon, sizeof icon, det, sizeof det) != 0);
    assert(!icon[0] && !det[0]);
    assert(homebrew_lookup(homebrew_db, "PPSA99002", NULL, 0, small, sizeof small) == 0 && strlen(small) == 3);
    assert(homebrew_lookup(homebrew_db, "PPSA99999", icon, sizeof icon, det, sizeof det) != 0);
    assert(ps2_icon("SLUS-20312", icon, sizeof icon) == 0 &&
           strcmp(icon, PS2_COVERS "SLUS-20312.jpg") == 0);
    assert(ps2_icon("", icon, sizeof icon) != 0);
    assert(ps2_icon("../secret", icon, sizeof icon) != 0);
    assert(ps2_icon("SLUS/20312", icon, sizeof icon) != 0);
    assert(ps2_icon(".hidden", icon, sizeof icon) != 0);
    expect("PPSA99000", 0, 1, 1, 1, "", "mp:homebrew"); // the user's entry goes first
    expect("PS2:SLUS-20312", 0, 1, 1, 1, "", "mp:ps2");
    expect("PS2:../bad", 0, 1, 1, 1, "", "");

    // A comma too many, text after the end, no object, broken UTF-8, an empty file.
    static const char *const bad[] = {"{\"PPSA99000\":{\"iconUrl\":\"https://x/a.png\"},}",
                                      "{\"PPSA99000\":{\"iconUrl\":\"https://x/a.png\"}} x", "[1]",
                                      "{\"PPSA99000\":{\"customDetails\":\"caf\xe9\"}}", ""};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        put(homebrew_db, bad[i]);
        atomic_store(&told_damaged, 0);
        assert(homebrew_lookup(homebrew_db, "PPSA99000", icon, sizeof icon, det, sizeof det) != 0);
        assert(homebrew_lookup(homebrew_db, "PPSA99000", icon, sizeof icon, det, sizeof det) != 0);
        assert(atomic_load(&told_damaged) == 1); // one line, not one per look
        assert(holds(homebrew_db, bad[i]));
    }
    // One byte over the limit; at the limit it is read.
    static char big[HOMEBREW_DB_MAX + 2];
    memset(big, ' ', HOMEBREW_DB_MAX + 1);
    memcpy(big, "{\"PPSA99000\":{\"customDetails\":\"x\"}}", strlen("{\"PPSA99000\":{\"customDetails\":\"x\"}}"));
    put(homebrew_db, big);
    assert(homebrew_lookup(homebrew_db, "PPSA99000", NULL, 0, det, sizeof det) != 0);
    big[HOMEBREW_DB_MAX] = 0;
    put(homebrew_db, big);
    assert(homebrew_lookup(homebrew_db, "PPSA99000", NULL, 0, det, sizeof det) == 0);
    // Something that cannot be read (the tests may run as root, so not by its mode).
    assert(unlink(homebrew_db) == 0 && mkdir(homebrew_db, 0700) == 0);
    atomic_store(&told_damaged, 0);
    assert(homebrew_lookup(homebrew_db, "PPSA99000", NULL, 0, det, sizeof det) != 0);
    assert(atomic_load(&told_damaged) == 1);
    assert(rmdir(homebrew_db) == 0);
}

// The community's list: when it is downloaded, what is kept, and that it comes last.
static void homebrew_list(void)
{
    static const tar_item v1[] = {
        {"ps5-homebrew-catalog-main/README.md", "ignored"},
        {"ps5-homebrew-catalog-main/apps/BAD.json", "{\"titleid\":\"BAD\",\"icon_url\":\"https://x/bad.png\"}"},
        {"ps5-homebrew-catalog-main/apps/PPSA99001.json", "{\"titleid\":\"PPSA99001\",\"icon_url\":\"http://x/http.png\"}"},
        {"ps5-homebrew-catalog-main/apps/PPSA99004.json", "{\"titleid\":\"PPSA99004\",\"icon_url\":\"https://cat.test/\xff.png\"}"},
        {"ps5-homebrew-catalog-main/apps/PPSA99100.json",
         "{\"titleid\":\"PPSA99100\",\"icon_url\":\"https://cat.test/prospero.png\",\"source_repo\":\"https://github.com/darkxex/ProsperoStore\"}"},
        {"ps5-homebrew-catalog-main/apps/PPSA99203.json",
         "{\"titleid\":\"PPSA99203\",\"icon_url\":\"https://cat.test/ps5sx2.png\"}"},
    };
    static const tar_item v2[] = {
        {"ps5-homebrew-catalog-main/apps/PPSA99100.json", "{\"titleid\":\"PPSA99100\",\"icon_url\":\"https://cat.test/new.png\"}"},
        {"ps5-homebrew-catalog-main/apps/PPSA99303.json", "{\"titleid\":\"PPSA99303\",\"icon_url\":\"https://cat.test/x3.png\"}"},
    };
    static const char mine[] = "{\"PPSA99100\":{\"iconUrl\":\"https://homebrew.test/mine.png\"},}";
    static unsigned char gz[16384];
    char tmp[160], icon[400];
    snprintf(homebrew_catalog, sizeof homebrew_catalog, "%s/homebrew_catalog.json", meta);
    snprintf(homebrew_stamp, sizeof homebrew_stamp, "%s/homebrew_catalog.try", meta);
    snprintf(tmp, sizeof tmp, "%s.tmp", homebrew_catalog);
    catalog_gz = gz;
    catalog_gz_len = make_tar_gz(v1, sizeof v1 / sizeof *v1, 0, gz, sizeof gz);
    put(homebrew_db, mine); // damaged: stays as it is through all of this

    // Not for a title that a source knows, not while a source could not be asked, not when
    // sharing is off. (These have no param file: only the patch site is asked.)
    expect("PPSA99010", 0, 0, 1, 0, "P", "mp:patch");
    patches_status = 503;
    expect("PPSA99012", 0, 0, 0, 0, "P", "");
    assert(access(homebrew_stamp, F_OK) != 0);
    patches_status = 404;
    atomic_store(&sharing, 0);
    calls[0] = 0;
    ask("PPSA99013");
    finish();
    assert(strcmp(calls, "P") == 0);
    atomic_store(&sharing, 1);
    // Not for one that Discord lists without an icon, nor when the title left, the account signed out
    // or nobody looks any more while the sources were asked. (If it returns, it is looked up again.)
    memset(covers, 0, sizeof covers);
    bare = 1;
    expect("PPSA00016", 0, 0, 0, 0, "DRPS", "");
    bare = 0;
    for (int i = 0; i < 3; i++) {
        memset(covers, 0, sizeof covers);
        calls[0] = 0;
        atomic_store(&waiting, 0);
        atomic_store(&hold, 1);
        ask("PPSA99013");
        while (!atomic_load(&waiting))
            usleep(1000);
        pthread_mutex_lock(&extra_lock);
        if (i == 0)
            strcpy(extra_wanted, "PPSA00001");
        else if (i == 1)
            extra_looked -= EXTRA_AGE_MS;
        pthread_mutex_unlock(&extra_lock);
        if (i == 2)
            playing_forget();
        atomic_store(&hold, 0);
        finish();
        assert(strcmp(calls, "P") == 0 && covers[slot_of("PPSA99013")].retry == 1);
    }
    assert(access(homebrew_stamp, F_OK) != 0 && access(homebrew_catalog, F_OK) != 0);

    // A failed download counts for an hour, in a list cut short nothing is taken.
    catalog_status = 500;
    expect("PPSA99014", 0, 0, 0, 0, "PC", "");
    catalog_status = 200;
    expect("PPSA99015", 0, 0, 0, 0, "P", "");
    aged(homebrew_stamp, CATALOG_WAIT - 60);
    expect("PPSA99016", 0, 0, 0, 0, "P", "");
    // All three are looked up again when the next try is allowed.
    for (int i = 0; i < 3; i++) {
        const char *const waiting[] = {"PPSA99014", "PPSA99015", "PPSA99016"};
        const int64_t wait = covers[slot_of(waiting[i])].retry - now_ms();
        assert(wait > (CATALOG_WAIT - 60) * 1000LL && wait <= CATALOG_WAIT * 1000LL);
    }
    static const size_t cuts[] = {1024, 1024 + 512, 1024 + 512 + 300}; // the end mark, an entry's text, half its header too
    for (size_t i = 0; i < sizeof cuts / sizeof *cuts; i++) {
        catalog_gz_len = make_tar_gz(v1, sizeof v1 / sizeof *v1, cuts[i], gz, sizeof gz);
        assert(sync_homebrew_now(homebrew_catalog, "") != 0);
        assert(access(homebrew_catalog, F_OK) != 0 && access(tmp, F_OK) != 0);
    }
    catalog_gz_len = make_tar_gz(v1, sizeof v1 / sizeof *v1, 0, gz, sizeof gz);

    // An hour later it works, and the list serves the title at once. Another title of the list that
    // had no cover is looked up again; one that is not in it is not.
    calls[0] = 0;
    ask("PPSA99203");
    finish();
    assert(strcmp(calls, "P") == 0 && !ask("PPSA99203")[0] && thread_count == 0);
    aged(homebrew_stamp, CATALOG_WAIT + 1);
    expect("PPSA99100", 0, 0, 0, 0, "PC", "mp:list");
    assert(access(tmp, F_OK) != 0);
    expect("PPSA99016", 0, 0, 0, 0, "", "");
    expect("PPSA99203", 0, 0, 0, 0, "P", "mp:list");
    assert(homebrew_lookup(homebrew_catalog, "PPSA99001", icon, sizeof icon, NULL, 0) != 0);
    assert(homebrew_lookup(homebrew_catalog, "PPSA99004", icon, sizeof icon, NULL, 0) != 0);

    // Not again for a day, whatever is asked; then once. A clock set back does not block it.
    aged(homebrew_stamp, CATALOG_WAIT + 1);
    expect("PPSA99017", 0, 0, 0, 0, "P", "");
    assert(!covers[slot_of("PPSA99017")].retry); // the list is fresh and does not know it
    aged(homebrew_catalog, -2); // written just now, by a clock a little ahead of time()
    expect("PPSA99020", 0, 0, 0, 0, "P", "");
    catalog_gz_len = make_tar_gz(v2, sizeof v2 / sizeof *v2, 0, gz, sizeof gz);
    aged(homebrew_catalog, CATALOG_AGE + 1);
    expect("PPSA99303", 0, 0, 0, 0, "PC", "mp:list");
    assert(homebrew_lookup(homebrew_catalog, "PPSA99100", icon, sizeof icon, NULL, 0) == 0 &&
           strcmp(icon, "https://cat.test/new.png") == 0);
    aged(homebrew_catalog, -1000000), aged(homebrew_stamp, -1000000);
    expect("PPSA99018", 0, 0, 0, 0, "PC", "");

    // The list never goes before a source that knows the title, nor before the user's own entry.
    source_pref = 0;
    memset(covers, 0, sizeof covers);
    expect("PPSA99100", 0, 0, 1, 0, "P", "mp:patch");
    memset(covers, 0, sizeof covers);
    assert(holds(homebrew_db, mine));
    put(homebrew_db, "{\"PPSA99100\":{\"iconUrl\":\"https://homebrew.test/mine.png\"}}");
    expect("PPSA99100", 0, 0, 0, 0, "", "mp:homebrew");

    // Both files damaged: one line for each.
    put(homebrew_db, "["), put(homebrew_catalog, "{");
    atomic_store(&told_damaged, 0);
    for (int i = 0; i < 3; i++) {
        assert(homebrew_lookup(homebrew_db, "PPSA99100", icon, sizeof icon, NULL, 0) != 0);
        assert(homebrew_lookup(homebrew_catalog, "PPSA99100", icon, sizeof icon, NULL, 0) != 0);
    }
    assert(atomic_load(&told_damaged) == 2);
    unlink(homebrew_db);
    assert(sync_homebrew_now(homebrew_catalog, "") == 0);

    // A source that never answers: after the last try the list we have may help.
    memset(covers, 0, sizeof covers);
    patches_status = -1;
    expect("PPSA99303", 0, 0, 0, 0, "P", "");
    covers[slot_of("PPSA99303")].tries = COVER_TRIES;
    covers[slot_of("PPSA99303")].retry = 1;
    expect("PPSA99303", 0, 0, 0, 0, "P", "mp:list");
    // But no new list is downloaded: who did not answer may know the title.
    aged(homebrew_catalog, CATALOG_AGE + 1), aged(homebrew_stamp, CATALOG_WAIT + 1);
    expect("PPSA99019", 0, 0, 0, 0, "P", "");
    covers[slot_of("PPSA99019")].tries = COVER_TRIES;
    covers[slot_of("PPSA99019")].retry = 1;
    expect("PPSA99019", 0, 0, 0, 0, "P", "");
    patches_status = 404;
    unlink(homebrew_db), unlink(homebrew_catalog), unlink(homebrew_stamp);
}

// PS5SX2's state from a made-up emulator on this machine.
static atomic_int ps2_mode, ps2_asked; // 0 a game, 1 browsing, 2 never answers, 3 a letter now and then, 4 a game, but late
static int ps2_socket;

static void *ps2_server(void *arg)
{
    (void)arg;
    int kept[64], n = 0, fd;
    while ((fd = accept(ps2_socket, NULL, NULL)) >= 0) {
        char req[512];
        const int mode = atomic_load(&ps2_mode);
        atomic_fetch_add(&ps2_asked, 1);
        if (mode == 9) {
            close(fd);
            break;
        }
        assert(recv(fd, req, sizeof req, 0) > 0 && strncmp(req, "GET /api/state ", 15) == 0);
        if (mode == 4)
            usleep(400000);
        const char *body = mode == 0 || mode == 4 ? "HTTP/1.0 200 OK\r\n\r\n{\"app\":\"PS5SX2\",\"mode\":\"game\",\"playing\":"
                                       "{\"serial\":\"SLUS-20312\",\"title\":\"Final Fantasy X\"}}"
                                     : "HTTP/1.0 200 OK\r\n\r\n{\"app\":\"PS5SX2\",\"mode\":\"menu\"}";
        if ((mode < 2 || mode == 4) && send(fd, body, strlen(body), MSG_NOSIGNAL) != (ssize_t)strlen(body))
            perror("ps2 server"); // the look that waited is over
        for (int i = 0; mode == 3 && i < 100 && send(fd, "x", 1, MSG_NOSIGNAL) == 1; i++)
            usleep(100000);
        if (mode == 2) { // stays open
            assert(n < 64);
            kept[n++] = fd;
        } else {
            close(fd);
        }
    }
    while (n > 0)
        close(kept[--n]);
    return NULL;
}

// One look of the gateway thread, which must never wait, and then the round it started.
static int64_t look(const char *front, const char *title, const char *name, const char *detail)
{
    char t[16], n[128] = "PS5SX2", d[64] = "";
    snprintf(t, sizeof t, "%s", front);
    const int64_t before = now_ms();
    add_extra(t, n, sizeof n, d, sizeof d);
    assert(now_ms() - before < 500);
    if (strcmp(t, title) != 0 || strcmp(n, name) != 0 || strcmp(d, detail) != 0) {
        fprintf(stderr, "look: %s, %s, \"%s\" instead of %s, %s, \"%s\"\n", t, n, d, title, name, detail);
        assert(!"what the look shows");
    }
    finish();
    return now_ms() - before;
}

static void ps2_state(void)
{
    static const char browsing[] = "Browsing PS2 library", playing[] = "Playing PS2 via PS5SX2";
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof a;
    pthread_t server;
    ps2_socket = socket(AF_INET, SOCK_STREAM, 0);
    assert(ps2_socket >= 0 && bind(ps2_socket, (struct sockaddr *)&a, len) == 0 && listen(ps2_socket, 16) == 0);
    assert(getsockname(ps2_socket, (struct sockaddr *)&a, &len) == 0);
    ps2_ports[0] = ps2_ports[1] = ntohs(a.sin_port);
    assert(pthread_create(&server, NULL, ps2_server, NULL) == 0);

    // Only while PS5SX2 is in front, and what was found is there at the next look.
    look("PPSA00001", "PPSA00001", "PS5SX2", "");
    look("", "", "PS5SX2", "");
    assert(atomic_load(&ps2_asked) == 0);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    assert(atomic_load(&ps2_asked) == 1);
    atomic_store(&ps2_mode, 1);
    look(PS5SX2_TITLE, "PS2:SLUS-20312", "Final Fantasy X", playing);
    atomic_store(&ps2_mode, 0);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", browsing);
    // Another title in between: nothing of the old one comes back.
    look("PPSA00001", "PPSA00001", "PS5SX2", "");
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    // Silence, and a letter now and then: the round ends in time. One missed round is forgiven.
    atomic_store(&ps2_mode, 2);
    assert(look(PS5SX2_TITLE, "PS2:SLUS-20312", "Final Fantasy X", playing) < PS2_ROUND_MS + 1000);
    look(PS5SX2_TITLE, "PS2:SLUS-20312", "Final Fantasy X", playing);
    atomic_store(&ps2_mode, 3);
    assert(look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "") < PS2_ROUND_MS + 1000);
    // What was found long ago (sharing was off meanwhile) is not shown.
    atomic_store(&ps2_mode, 0);
    usleep(300000);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    extra.at -= EXTRA_AGE_MS;
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    look(PS5SX2_TITLE, "PS2:SLUS-20312", "Final Fantasy X", playing);
    // Nor does a round without an answer bring it back.
    extra.at -= EXTRA_AGE_MS;
    atomic_store(&ps2_mode, 2);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    atomic_store(&ps2_mode, 0);
    usleep(300000);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    playing_forget(); // another account starts without it
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    // Another look meanwhile does not make a slow round useless.
    playing_forget();
    atomic_store(&ps2_mode, 4);
    for (int i = 0; i < 2; i++) {
        char t[16] = PS5SX2_TITLE, n[128] = "PS5SX2", d[64] = "";
        add_extra(t, n, sizeof n, d, sizeof d);
    }
    finish();
    look(PS5SX2_TITLE, "PS2:SLUS-20312", "Final Fantasy X", playing);
    // Nor does a round that began before, though the same title is looked at again meanwhile.
    playing_forget();
    atomic_store(&ps2_mode, 4);
    for (int i = 0; i < 2; i++) {
        char t[16] = PS5SX2_TITLE, n[128] = "PS5SX2", d[64] = "";
        add_extra(t, n, sizeof n, d, sizeof d);
        assert(thread_count == 1);
        if (i == 0)
            playing_forget();
    }
    finish();
    assert(!extra.at);
    // Nor one that ends before the next look, when nothing is in front by then.
    {
        char t[16] = PS5SX2_TITLE, n[128] = "PS5SX2", d[64] = "";
        add_extra(t, n, sizeof n, d, sizeof d);
        assert(thread_count == 1);
        playing_forget();
        finish();
    }
    look("", "", "PS5SX2", "");
    atomic_store(&ps2_mode, 0);
    look(PS5SX2_TITLE, PS5SX2_TITLE, "PS5SX2", "");
    // While a round runs no second one starts, and a round for a title that left changes nothing.
    atomic_store(&ps2_mode, 2);
    char t[16] = PS5SX2_TITLE, n[128] = "PS5SX2", d[64] = "";
    add_extra(t, n, sizeof n, d, sizeof d);
    assert(thread_count == 1 && strcmp(t, "PS2:SLUS-20312") == 0);
    strcpy(t, "PPSA00001"), n[0] = d[0] = 0;
    add_extra(t, n, sizeof n, d, sizeof d);
    assert(thread_count == 1 && !d[0]);
    finish();
    assert(!extra.at);
    atomic_store(&ps2_mode, 9);
    int last = socket(AF_INET, SOCK_STREAM, 0);
    assert(last >= 0 && connect(last, (struct sockaddr *)&a, sizeof a) == 0);
    assert(pthread_join(server, NULL) == 0);
    close(last), close(ps2_socket);

    // The user's own line, read again only after a change.
    put(homebrew_db, "{\"PPSA99000\":{\"customDetails\":\"Browsing homebrew apps\"}}");
    look("PPSA99000", "PPSA99000", "PS5SX2", "");
    look("PPSA99000", "PPSA99000", "PS5SX2", "Browsing homebrew apps");
    put(homebrew_db, "{\"PPSA99000\":{\"customDetails\":\"Shopping\"}}");
    look("PPSA99000", "PPSA99000", "PS5SX2", "Browsing homebrew apps");
    look("PPSA99000", "PPSA99000", "PS5SX2", "Shopping");
    usleep(20000); // the file system's clock may be coarse
    put(homebrew_db, "{\"PPSA99000\":{\"customDetails\":\"Drifting\"}}"); // as long as before
    look("PPSA99000", "PPSA99000", "PS5SX2", "Shopping");
    look("PPSA99000", "PPSA99000", "PS5SX2", "Drifting");
    unlink(homebrew_db);
    look("PPSA99000", "PPSA99000", "PS5SX2", "Drifting");
    look("PPSA99000", "PPSA99000", "PS5SX2", "");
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

    homebrew_files();
    homebrew_list();
    ps2_state();
    { // nothing runs on this machine: every call starts empty
        char title[16], name[128] = "stale", line[64] = "stale";
        playing_now(title, name, sizeof name, line, sizeof line);
        assert(!title[0] && !name[0] && !line[0]);
        finish();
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
