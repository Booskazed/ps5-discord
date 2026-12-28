// SPDX-License-Identifier: AGPL-3.0-or-later
#include "health.h"
#include "app_path.h"
#include "console_user.h"
#include "core_key.h"
#include "http.h"
#include "props.h"
#include "log.h"
#include "tls.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <cJSON.h>

#ifdef __PROSPERO__
#define DATA_DIR "/data/dcord"
int sceKernelGetOpenPsId(void *out);
#else
#define DATA_DIR "."
#endif

// 2026-12-25 UTC: bump each release.
#define HEALTH_CLOCK_FLOOR INT64_C(1798156800)
#define HEALTH_CLOCK_SPAN ((INT64_C(20) * 365 + 5) * 24 * 60 * 60) // through 2046-12-25 UTC

#define HEALTH_CLOCK_OFF 300 // seconds

struct health_check {
    const char *id, *status, *detail, *fix;
};
static pthread_mutex_t health_lock = PTHREAD_MUTEX_INITIALIZER;
static int health_started, health_running, health_pending; // pending: a press inside the cooldown
static int64_t health_finished_ms, health_done_mono;
static struct health_check health_checks[] = {
    {"console_user", "running", "", ""},
    {"install", "running", "", ""},
    {"clock", "running", "", ""},
    {"network", "running", "", ""},
    {"storage", "running", "", ""},
};
enum { HEALTH_CHECK_COUNT = sizeof health_checks / sizeof *health_checks };

static int64_t health_epoch_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_REALTIME, &t) == 0 && t.tv_sec > 0)
        return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
    time_t now = time(NULL);
    return now > 0 ? (int64_t)now * 1000 : 1;
}

static struct health_check health_console(void)
{
    struct health_check c = {"console_user", "ok", "", ""};
    if (console_effective_user() < 0) {
        c.status = "block";
        c.detail = console_is_dummy(console_foreground_raw()) ?
            "Switch to your own console account." : "Waiting for the console user.";
        c.fix = "switch_user";
    }
    return c;
}

static struct health_check health_install(void)
{
    struct health_check c = {"install", "ok", "", ""};
    core_key_keep(); // refreshes the install folder and repairs or re-reads the key file
    if (!app_path_resolved()) {
        c.status = "block";
        c.detail = "Dcord can't find its install folder. Reinstall Dcord.";
        c.fix = "reinstall";
    } else if (*core_key_error()) {
        c.status = "block";
        c.detail = "The app and core keys don't match. Restart Dcord.";
        c.fix = "restart";
    }
    return c;
}

static struct health_check health_clock(void)
{
    struct health_check c = {"clock", "ok", "", ""};
    int64_t now = (int64_t)time(NULL);
    if (now < HEALTH_CLOCK_FLOOR || now > HEALTH_CLOCK_FLOOR + HEALTH_CLOCK_SPAN) {
        c.status = "block";
        c.detail = "Set the console's date and time.";
        c.fix = "set_clock";
    }
    return c;
}

// Over the connection to discord.com that is open already.
static void health_ask_time(tls_conn *c)
{
    static const char ask[] = "HEAD /api/v9/gateway HTTP/1.0\r\nHost: discord.com\r\nUser-Agent: " DCORD_AGENT "\r\n\r\n";
    char head[8192] = "";
    size_t n = 0;
    const int64_t end = tls_now_ms() + 3000; // nice to know, not worth more of a wait
    if (c->deadline_ms > end)
        tls_set_deadline(c, end);
    if (tls_write_all(c, ask, sizeof ask - 1) != 0)
        return;
    for (int r; n < sizeof head - 1 && !strstr(head, "\r\n\r\n") && (r = tls_read(c, head + n, sizeof head - 1 - n)) > 0;)
        head[n += (size_t)r] = 0;
    http_check_clock(head);
}

static struct health_check health_network(void)
{
    struct health_check result = {"network", "ok", "", ""};
    const char *hosts[] = {"discord.com", "remote-auth-gateway.discord.gg"};
    for (int i = 0; i < 2; ++i) {
        tls_conn c = {0};
        int rc = tls_connect_cancel(&c, hosts[i], "443", tls_now_ms() + 6000, NULL, NULL);
        int dns = c.dns_failed, date = c.cert_date_invalid;
        if (rc == 0 && i == 0)
            health_ask_time(&c);
        tls_close(&c); // connect initializes the connection even on failure
        if (rc == 0) continue;
        // discord.com worked, so a failure on the QR host is that host alone. Browser
        // sign-in only needs discord.com: a warning, not a block.
        result.status = i == 1 ? "warn" : "block";
        result.fix = date && !dns ? "set_clock" : "retry";
        result.detail = i == 1 ? "QR sign-in is blocked. Sign in with the browser, or allow "
                                 "remote-auth-gateway.discord.gg." :
            dns ? "No internet connection, or DNS is blocked." :
            date ? "Set the console's date and time." :
                   "Can't reach Discord. Check your network or DNS blocker.";
        break;
    }
    return result;
}

static int health_storage_probe(void)
{
    char from[] = DATA_DIR "/.health-probe-XXXXXX";
    char to[] = DATA_DIR "/.health-probe-XXXXXX";
    int a = mkstemp(from);
    if (a < 0) return 0;
    // Reserve a unique destination we own: rename never overwrites an existing user's file.
    int b = mkstemp(to);
    int have_from = 1, have_to = b >= 0, ok = have_to;
    if (b >= 0 && close(b) != 0) ok = 0;
    if (ok) {
        ssize_t n;
        do { n = write(a, "x", 1); } while (n < 0 && errno == EINTR);
        if (n != 1 || fsync(a) != 0) ok = 0;
    }
    if (close(a) != 0) ok = 0;
    if (ok) {
        if (rename(from, to) != 0) ok = 0;
        else have_from = 0;
    }
    if (have_from && unlink(from) != 0) ok = 0;
    if (have_to && unlink(to) != 0) ok = 0;
    return ok;
}

static int health_storage_id(void)
{
#ifdef __PROSPERO__
    unsigned char id[16] = {0}, any = 0;
    if (sceKernelGetOpenPsId(id) != 0) return 0;
    for (size_t i = 0; i < sizeof id; ++i) any |= id[i];
    volatile unsigned char *wipe = id; // the saved sign-in's key comes from this ID
    for (size_t i = 0; i < sizeof id; ++i) wipe[i] = 0;
    return any != 0;
#else
    return 1;
#endif
}

static struct health_check health_storage(void)
{
    struct health_check c = {"storage", "ok", "", ""};
    struct statvfs st;
    int saved = health_storage_probe();
    int space = statvfs(DATA_DIR, &st) == 0;
    unsigned long block = space ? (st.f_frsize ? st.f_frsize : st.f_bsize) : 0;
    if (space && block && (long double)st.f_bavail * block < 20 * 1024 * 1024) {
        c.status = "warn"; // before the probe: a full disk also fails the probe's write
        c.detail = "The console is almost out of space.";
    } else if (!saved || !space || !health_storage_id()) {
        c.status = "warn";
        c.detail = "Dcord can't save to its data folder, so sign-in won't be remembered.";
    }
    return c;
}

static void *health_worker(void *unused)
{
    (void)unused;
    struct health_check (*const probes[])(void) = {
        health_console, health_install, health_clock, health_network, health_storage
    };
    for (int i = 0; i < HEALTH_CHECK_COUNT; ++i) {
        struct health_check c = probes[i]();
        pthread_mutex_lock(&health_lock);
        health_checks[i] = c;
        pthread_mutex_unlock(&health_lock);
        if (strcmp(c.status, "ok") != 0)
            LOG("system check: %s: %s (%s)", c.status, c.detail, c.id);
    }
    pthread_mutex_lock(&health_lock);
    health_finished_ms = health_epoch_ms();
    health_done_mono = tls_now_ms();
    health_running = 0;
    pthread_mutex_unlock(&health_lock);
    return NULL;
}

// Caller holds health_lock; publish the entire fresh snapshot before launching.
// A fresh run waits a few seconds after the last: each network probe can hold a shared
// DNS slot after it gives up, and sign-in needs those.
static void health_launch(void)
{
    if (health_running) return;
    if (health_done_mono && tls_now_ms() - health_done_mono < 5000) {
        health_pending = 1; // the next GET after the cooldown starts it
        return;
    }
    health_started = health_running = 1;
    health_pending = 0;
    health_finished_ms = 0;
    for (int i = 0; i < HEALTH_CHECK_COUNT; ++i) {
        health_checks[i].status = "running";
        health_checks[i].detail = health_checks[i].fix = "";
    }
    pthread_attr_t attr;
    pthread_t thread;
    int rc = pthread_attr_init(&attr);
    if (rc == 0) {
        rc = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (rc == 0) rc = pthread_attr_setstacksize(&attr, 256 * 1024); // TLS handshakes; the PS5 default is small
        if (rc == 0) rc = pthread_create(&thread, &attr, health_worker, NULL);
        pthread_attr_destroy(&attr);
    }
    if (rc != 0) {
        LOG("system check: could not start (%d)", rc);
        for (int i = 0; i < HEALTH_CHECK_COUNT; ++i) {
            health_checks[i].status = "block"; // nothing ran: never let Continue through
            health_checks[i].detail = "System checks couldn't start. Try again.";
            health_checks[i].fix = "retry";
        }
        health_running = 0;
        health_finished_ms = health_epoch_ms();
    }
}

void health_start(void)
{
    pthread_mutex_lock(&health_lock);
    health_launch();
    pthread_mutex_unlock(&health_lock);
}

char *health_json(const char *voice_error)
{
    struct health_check snapshot[HEALTH_CHECK_COUNT];
    pthread_mutex_lock(&health_lock);
    if (!health_started || health_pending) health_launch();
    int running = health_running || health_pending; // a waiting rerun keeps the app polling
    int64_t finished = health_pending ? 0 : health_finished_ms; // no finished result while a rerun waits
    for (int i = 0; i < HEALTH_CHECK_COUNT; ++i) snapshot[i] = health_checks[i];
    pthread_mutex_unlock(&health_lock);
    // Who is on screen changes without a rerun, and costs nothing to look up. "retry": no check ran.
    if (strcmp(snapshot[0].status, "running") != 0 && strcmp(snapshot[0].fix, "retry") != 0)
        snapshot[0] = health_console();
    // A certificate is good for weeks, so Discord works with a clock that is off by less. Known only once it has answered.
    if (strcmp(snapshot[2].status, "ok") == 0 && llabs(http_clock_off()) >= HEALTH_CLOCK_OFF)
        snapshot[2] = (struct health_check){"clock", "warn", "The PS5's clock is off by more than five minutes. Set the date and time in the PS5's settings.", "set_clock"};

    cJSON *j = cJSON_CreateObject();
    if (!j) return NULL;
    if (!cJSON_AddBoolToObject(j, "running", running) ||
        !cJSON_AddNumberToObject(j, "finished_ms", (double)finished)) goto fail;
    cJSON *checks = cJSON_AddArrayToObject(j, "checks");
    if (!checks) goto fail;
    // Startup is independent of the five worker probes and never blocks sign-in.
    struct health_check voice = {"voice", voice_error && *voice_error ? "warn" : "ok",
                                 voice_error ? voice_error : "", voice_error && *voice_error ? "restart" : ""};
    for (int i = 0; i < HEALTH_CHECK_COUNT + (voice_error != NULL); ++i) {
        const struct health_check *row = i < HEALTH_CHECK_COUNT ? &snapshot[i] : &voice;
        cJSON *c = cJSON_CreateObject();
        if (!c) goto fail;
        if (!cJSON_AddItemToArray(checks, c)) { cJSON_Delete(c); goto fail; }
        if (!cJSON_AddStringToObject(c, "id", row->id) ||
            !cJSON_AddStringToObject(c, "status", row->status) ||
            !cJSON_AddStringToObject(c, "detail", row->detail) ||
            !cJSON_AddStringToObject(c, "fix", row->fix)) goto fail;
    }
    char *out = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return out;
fail:
    cJSON_Delete(j);
    return NULL;
}
