// SPDX-License-Identifier: AGPL-3.0-or-later
// The online installer's download against a made-up GitHub: only tls.c is replaced, so the
// real requests, redirects, host rule, signature and checksum run. No network.
#include <mbedtls/ecdsa.h>
#include <mbedtls/private_access.h>
#include <mbedtls/sha512.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>

#include "../../src/update_keys.h"
#include <sys/statvfs.h>
#include <unistd.h>

static unsigned char test_keys[1][65];
static ssize_t test_write(int fd, const void *data, size_t len);
static int test_statvfs(const char *path, struct statvfs *fs);
#define update_keys ((const unsigned char(*)[65])test_keys)
#define KEY_COUNT 1
#define write test_write
#define statvfs(path, fs) test_statvfs(path, fs)
#include "online.c"
#undef write

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "test_online:%d: failed: %s\n", __LINE__, #c); exit(1); } } while (0)

// ---- The made-up GitHub ----

typedef struct {
    const char *host, *path;
    int status;
    const char *location; // a redirect
    const void *body;
    size_t len, cut; // cut: bytes of the body sent before the connection ends; 0: all
    int cuts;        // how many answers are cut (then whole)
    int stall;       // no byte after the cut: a read that times out
} route;

static route routes[12];
static int route_count, connects, no_network, bad_clock;
static char asked[16][400]; // host and path of every request
static int asked_count;
static struct { char *data; size_t len, at; int stall; } answer;
static char host_now[256];
static int64_t clock_ms = 1000;

int tls_global_init(void) { return 0; }
int64_t tls_now_ms(void) { return clock_ms; }
void tls_set_deadline(tls_conn *c, int64_t deadline_ms) { c->deadline_ms = deadline_ms; }
int tls_connect_deadline(tls_conn *c, const char *host, const char *port, int64_t deadline_ms)
{
    memset(c, 0, sizeof *c);
    c->deadline_ms = deadline_ms;
    CHECK(strcmp(port, "443") == 0);
    snprintf(host_now, sizeof host_now, "%s", host);
    connects++;
    if (no_network || bad_clock) {
        c->dns_failed = no_network, c->cert_date_invalid = bad_clock;
        return -1;
    }
    return 0;
}
int tls_write_all(tls_conn *c, const void *buf, size_t len)
{
    (void)c;
    char path[3072];
    CHECK(len > 4 && sscanf(buf, "GET %3071s HTTP/1.0\r\n", path) == 1);
    CHECK(asked_count < 16);
    snprintf(asked[asked_count++], sizeof *asked, "%s%.140s", host_now, path);
    route *r = NULL;
    for (int i = 0; i < route_count && !r; i++)
        if (strcmp(routes[i].host, host_now) == 0 && strcmp(routes[i].path, path) == 0)
            r = &routes[i];
    free(answer.data);
    answer.data = malloc((r ? r->len : 0) + 600);
    CHECK(answer.data);
    answer.at = 0;
    const int status = r ? r->status : 404;
    const size_t body = r ? r->len : 0, cut = r && r->cut && r->cuts-- > 0 ? r->cut : body;
    int n = snprintf(answer.data, 600, "HTTP/1.1 %d X\r\nContent-Length: %zu\r\n%s%s%s\r\n", status, body,
                     r && r->location ? "Location: " : "", r && r->location ? r->location : "",
                     r && r->location ? "\r\n" : "");
    if (cut)
        memcpy(answer.data + n, r->body, cut);
    answer.len = (size_t)n + cut;
    answer.stall = r && cut < body && r->stall;
    return 0;
}
int tls_read(tls_conn *c, void *buf, size_t len)
{
    size_t left = answer.len - answer.at;
    if (!left && answer.stall) {
        clock_ms = c->deadline_ms;
        c->timed_out = 1;
        return -1;
    }
    if (len > left) len = left;
    if (len > 1400) len = 1400; // as a network hands it out
    memcpy(buf, answer.data + answer.at, len);
    answer.at += len;
    return (int)len;
}
void tls_close(tls_conn *c) { (void)c; }
void log_printf(const char *fmt, ...)
{
    if (!getenv("VERBOSE")) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

// ---- The made-up drive ----

static uint64_t free_bytes = 1ULL << 40, room = UINT64_MAX; // room: bytes until a write fails
static ssize_t test_write(int fd, const void *data, size_t len)
{
    if (!room) {
        errno = ENOSPC;
        return -1;
    }
    if (len > 1000) len = 1000; // a short write is no error
    if (len > room) len = (size_t)room;
    room -= len;
    return write(fd, data, len);
}
static int test_statvfs(const char *path, struct statvfs *fs)
{
    CHECK(path[0]);
    memset(fs, 0, sizeof *fs);
    fs->f_frsize = 4096, fs->f_bavail = (fsblkcnt_t)(free_bytes / 4096);
    return 0;
}

// ---- A signed release ----

static mbedtls_ecdsa_context key;
static int random_bytes(void *unused, unsigned char *out, size_t len)
{
    (void)unused;
    return getentropy(out, len);
}

static void add_string(unsigned char *out, size_t *at, const void *s, size_t n)
{
    out[(*at)++] = 0, out[(*at)++] = 0, out[(*at)++] = 0, out[(*at)++] = (unsigned char)n;
    memcpy(out + *at, s, n);
    *at += n;
}

// As tests/update.c: what tools/sign-release.sh makes from a FIDO key's signature.
static void sign(const char *text, unsigned char out[69])
{
    static const char name[] = "ps5-discord-release", app[] = "ssh:ps5-discord-release";
    unsigned char hash[64], blob[128], data[69] = {0}, digest[32];
    size_t at = 6;
    mbedtls_sha512((const unsigned char *)text, strlen(text), hash, 0);
    memcpy(blob, "SSHSIG", 6);
    add_string(blob, &at, name, sizeof name - 1);
    add_string(blob, &at, "", 0);
    add_string(blob, &at, "sha512", 6);
    add_string(blob, &at, hash, 64);
    mbedtls_sha256((const unsigned char *)app, sizeof app - 1, data, 0);
    data[32] = 1;
    mbedtls_sha256(blob, at, data + 37, 0);
    mbedtls_sha256(data, sizeof data, digest, 0);
    mbedtls_mpi r, s;
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    CHECK(mbedtls_ecdsa_sign(&key.MBEDTLS_PRIVATE(grp), &r, &s, &key.MBEDTLS_PRIVATE(d), digest, 32, random_bytes, NULL) == 0);
    memcpy(out, data + 32, 5);
    CHECK(mbedtls_mpi_write_binary(&r, out + 5, 32) == 0 && mbedtls_mpi_write_binary(&s, out + 37, 32) == 0);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
}

#define ASSETS "release-assets.githubusercontent.com"
#define DL "/abhi245y/dcord/releases/download/"
#define ZIP_LEN 300000
static unsigned char zip[ZIP_LEN], sig[69];
static char text[512], paths[3][128];

// GitHub as it answers for a release: latest -> the release's link -> the storage host.
enum { LATEST, TXT, SIG, ZIP, TXT_FILE, SIG_FILE, ZIP_FILE };
static void release(const char *version, uint64_t size)
{
    unsigned char sha[32];
    char hex[65];
    mbedtls_sha256(zip, sizeof zip, sha, 0);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", sha[i]);
    snprintf(text, sizeof text, "ps5-discord-update 1\nversion %s\nasset dcord-app-v%s.zip\nsize %llu\nsha256 %s\nmin_from 0.8.2\n",
             version, version, (unsigned long long)size, hex);
    sign(text, sig);
    snprintf(paths[0], sizeof *paths, DL "v%s/update.txt", version);
    snprintf(paths[1], sizeof *paths, DL "v%s/update.sig", version);
    snprintf(paths[2], sizeof *paths, DL "v%s/dcord-app-v%s.zip", version, version);
    static char link[160];
    snprintf(link, sizeof link, "https://github.com%s", paths[0]);
    const route all[] = {
        [LATEST] = {.host = "github.com", .path = "/abhi245y/dcord/releases/latest/download/update.txt", .status = 302, .location = link},
        [TXT] = {.host = "github.com", .path = paths[0], .status = 302, .location = "https://" ASSETS "/t?sig=1"},
        [SIG] = {.host = "github.com", .path = paths[1], .status = 302, .location = "https://" ASSETS "/s?sig=1"},
        [ZIP] = {.host = "github.com", .path = paths[2], .status = 302, .location = "https://" ASSETS "/z?sig=1"},
        [TXT_FILE] = {.host = ASSETS, .path = "/t?sig=1", .status = 200, .body = text, .len = strlen(text)},
        [SIG_FILE] = {.host = ASSETS, .path = "/s?sig=1", .status = 200, .body = sig, .len = sizeof sig},
        [ZIP_FILE] = {.host = ASSETS, .path = "/z?sig=1", .status = 200, .body = zip, .len = sizeof zip},
    };
    memcpy(routes, all, sizeof all);
    route_count = sizeof all / sizeof *all;
    connects = asked_count = no_network = bad_clock = 0;
    free_bytes = 1ULL << 40, room = UINT64_MAX;
}

static char to[300];
static update_manifest m;
static int found_count;
static uint64_t last_done, last_total;
static void found(const update_manifest *f) { found_count++; CHECK(f->size); }
static void progress(uint64_t done, uint64_t total) { last_done = done, last_total = total; }

static enum online_result get(const char *version)
{
    found_count = 0, last_done = last_total = 0;
    return online_get(version, to, &m, found, progress);
}
// A refusal leaves no file behind.
static int refused(enum online_result r) { return r == get(NULL) && access(to, F_OK) != 0; }

// The offline installer's package on a pipe: `len` bytes of it, then the end or silence.
typedef struct { int fd; size_t len; int keep; } sender;
static void *sends(void *arg)
{
    sender *s = arg;
    for (size_t at = 0; at < s->len;) {
        size_t n = s->len - at < 7000 ? s->len - at : 7000;
        ssize_t w = (write)(s->fd, zip + at, n);
        if (w <= 0) break;
        at += (size_t)w;
    }
    if (!s->keep) close(s->fd);
    return NULL;
}
static enum online_result receive(size_t len, int keep)
{
    int p[2];
    CHECK(pipe(p) == 0);
    sender s = {p[1], len, keep};
    pthread_t t;
    CHECK(pthread_create(&t, NULL, sends, &s) == 0);
    last_done = 0;
    enum online_result r = online_read(p[0], to, &m, progress);
    close(p[0]);
    pthread_join(t, NULL);
    if (keep) close(p[1]);
    return r;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    char dir[] = "/tmp/test_online.XXXXXX";
    CHECK(mkdtemp(dir));
    snprintf(to, sizeof to, "%s/download.zip", dir);
    for (size_t i = 0; i < sizeof zip; i++) zip[i] = (unsigned char)(i * 7 + i / 251);
    mbedtls_ecdsa_init(&key);
    size_t n;
    CHECK(mbedtls_ecdsa_genkey(&key, MBEDTLS_ECP_DP_SECP256R1, random_bytes, NULL) == 0);
    CHECK(mbedtls_ecp_point_write_binary(&key.MBEDTLS_PRIVATE(grp), &key.MBEDTLS_PRIVATE(Q), MBEDTLS_ECP_PF_UNCOMPRESSED,
                                         &n, test_keys[0], 65) == 0 && n == 65);

    // All well; a file left by a power cut is replaced.
    release("0.9.2", ZIP_LEN);
    FILE *f = fopen(to, "wb");
    CHECK(f && fputs("old", f) >= 0 && fclose(f) == 0);
    CHECK(get(NULL) == ONLINE_OK && found_count == 1 && strcmp(m.version, "0.9.2") == 0);
    CHECK(last_done == ZIP_LEN && last_total == ZIP_LEN);
    static unsigned char back[ZIP_LEN + 1];
    f = fopen(to, "rb");
    CHECK(f && fread(back, 1, sizeof back, f) == ZIP_LEN && memcmp(back, zip, ZIP_LEN) == 0 && fclose(f) == 0);
    CHECK(asked_count == 7 && strcmp(asked[0], "github.com/abhi245y/dcord/releases/latest/download/update.txt") == 0);
    CHECK(strcmp(asked[3], "github.com" DL "v0.9.2/update.sig") == 0); // of the release the text names, not "latest"

    // A later release, a prerelease number too; that very release when asked for by version.
    release("0.10.0-rc.1", ZIP_LEN);
    CHECK(get(NULL) == ONLINE_OK);
    release("0.9.2", ZIP_LEN);
    CHECK(get("0.9.2") == ONLINE_OK && strcmp(asked[0], "github.com" DL "v0.9.2/update.txt") == 0);
    routes[TXT].path = DL "v0.9.3/update.txt"; // the answer is of another release than asked for
    CHECK(get("0.9.3") == ONLINE_NOT_READY && access(to, F_OK) != 0);

    // Signature, and what is signed.
    release("0.9.2", ZIP_LEN);
    sig[40] ^= 1;
    CHECK(refused(ONLINE_SIGNATURE) && !found_count);
    release("0.9.2", ZIP_LEN);
    text[strlen(text) - 2] ^= 1;
    CHECK(refused(ONLINE_SIGNATURE));
    release("0.9.2", ZIP_LEN);
    routes[SIG_FILE].len = 68;
    CHECK(refused(ONLINE_SIGNATURE));
    release("0.9.1", ZIP_LEN); // an older signed release put in place of the newest
    CHECK(refused(ONLINE_NOT_READY) && !found_count);
    release("0.9.2", MAX_ZIP + 1);
    CHECK(refused(ONLINE_NOT_READY) && !found_count);
    release("0.9.2", ZIP_LEN); // a path in the version: no address is made from it
    snprintf(text, sizeof text, "ps5-discord-update 1\nversion 0.9.3+/../../x\nasset a.zip\nsize 5\nsha256 %064d\nmin_from 0.8.2\n", 0);
    routes[TXT_FILE].len = strlen(text);
    sign(text, sig);
    CHECK(update_manifest_parse(text, &m) == 0); // only online.c refuses it
    CHECK(refused(ONLINE_SIGNATURE) && asked_count == 3);
    release("0.9.2", ZIP_LEN);
    routes[TXT_FILE].body = "<html>", routes[TXT_FILE].len = 6;
    CHECK(refused(ONLINE_SIGNATURE));

    // The zip: another one, shorter, longer.
    release("0.9.2", ZIP_LEN);
    zip[ZIP_LEN / 2] ^= 1;
    CHECK(refused(ONLINE_CHECKSUM));
    zip[ZIP_LEN / 2] ^= 1;
    routes[ZIP_FILE].len = ZIP_LEN - 1;
    asked_count = 0;
    CHECK(refused(ONLINE_CHECKSUM));
    release("0.9.2", ZIP_LEN - 5000); // more comes than update.txt says
    CHECK(refused(ONLINE_STOPPED));

    // Redirects: only GitHub's hosts, only https.
    static const char *const bad[] = {"https://example.com/z", "http://" ASSETS "/z?sig=1", "https://github.com.example.com/z",
                                      "https://user@github.com/z", "https://github.com:444/z"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        release("0.9.2", ZIP_LEN);
        routes[ZIP].location = bad[i];
        CHECK(refused(ONLINE_STOPPED));
        for (int a = 0; a < asked_count; a++) CHECK(!strstr(asked[a], "example.com") && !strstr(asked[a], "/z"));
    }
    release("0.9.2", ZIP_LEN);
    routes[ZIP].location = "https://github.com" DL "v0.9.2/dcord-app-v0.9.2.zip"; // round and round
    CHECK(refused(ONLINE_STOPPED));

    // Not there (yet), or GitHub refuses.
    static const int gone[] = {LATEST, SIG, ZIP}, codes[] = {404, 429, 503};
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) {
            release("0.9.2", ZIP_LEN);
            routes[gone[i]].status = codes[k];
            CHECK(refused(ONLINE_NOT_READY));
        }

    // Cut off once: the second try is whole. Cut off twice, or silent: stopped.
    static const int files[] = {TXT_FILE, SIG_FILE, ZIP_FILE};
    for (int i = 0; i < 3; i++)
        for (int stall = 0; stall < 2; stall++) {
            release("0.9.2", ZIP_LEN);
            route *r = &routes[files[i]];
            r->cut = r->len / 2, r->cuts = 1, r->stall = stall;
            if (!stall || files[i] == ZIP_FILE) CHECK(get(NULL) == ONLINE_OK);
            release("0.9.2", ZIP_LEN);
            r->cut = r->len / 2, r->cuts = 9, r->stall = stall;
            CHECK(refused(ONLINE_STOPPED));
        }

    // No network, a wrong clock: told apart, and nothing is asked.
    release("0.9.2", ZIP_LEN);
    no_network = 1;
    CHECK(refused(ONLINE_NETWORK) && !asked_count);
    no_network = 0, bad_clock = 1;
    CHECK(refused(ONLINE_CLOCK) && !asked_count);

    // Too little room: said before the download; a drive that fills up meanwhile.
    release("0.9.2", ZIP_LEN);
    free_bytes = 3 * ZIP_LEN - 8192;
    CHECK(refused(ONLINE_SPACE) && found_count == 1 && last_total == 0 && asked_count == 5);
    release("0.9.2", ZIP_LEN);
    room = ZIP_LEN / 2;
    CHECK(refused(ONLINE_SPACE));
    release("0.9.2", ZIP_LEN);

    // The offline installer's package: whole, with nothing after it needed; cut, absent, another one.
    release("0.9.2", ZIP_LEN);
    CHECK(update_manifest_parse(text, &m) == 0);
    CHECK(receive(ZIP_LEN, 1) == ONLINE_OK && last_done == ZIP_LEN);
    f = fopen(to, "rb");
    CHECK(f && fread(back, 1, sizeof back, f) == ZIP_LEN && memcmp(back, zip, ZIP_LEN) == 0 && fclose(f) == 0);
    CHECK(receive(ZIP_LEN - 1, 0) == ONLINE_STOPPED && access(to, F_OK) != 0);
    CHECK(receive(0, 0) == ONLINE_STOPPED && access(to, F_OK) != 0);
    CHECK(receive(0, 1) == ONLINE_STOPPED && access(to, F_OK) != 0); // silence: 10 seconds
    zip[5] ^= 1;
    CHECK(receive(ZIP_LEN, 0) == ONLINE_CHECKSUM && access(to, F_OK) != 0);
    zip[5] ^= 1;
    room = 5000;
    CHECK(receive(ZIP_LEN, 0) == ONLINE_SPACE && access(to, F_OK) != 0);
    room = UINT64_MAX, free_bytes = ZIP_LEN;
    CHECK(receive(ZIP_LEN, 0) == ONLINE_SPACE && last_done == 0);
    CHECK(!asked_count);

    release("0.9.2", ZIP_LEN);
    CHECK(rmdir(dir) == 0 && refused(ONLINE_WRITE)); // the folder is gone

    free(answer.data);
    mbedtls_ecdsa_free(&key);
    puts("test_online: all checks passed");
    return 0;
}
