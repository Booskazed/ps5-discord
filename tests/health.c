// SPDX-License-Identifier: AGPL-3.0-or-later
// Real health implementation, deterministic worker barrier, no network or disk I/O.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include "../src/tls.h"

static int probe_mkstemp(char *path);
static ssize_t probe_write(int fd, const void *p, size_t n);
static int probe_fsync(int fd);
static int probe_close(int fd);
static int probe_rename(const char *a, const char *b);
static int probe_unlink(const char *path);
static int probe_statvfs(const char *path, struct statvfs *st);
static time_t probe_time(time_t *out);
static int probe_clock_gettime(clockid_t clock, struct timespec *t);
static int probe_pthread_create(pthread_t *t, const pthread_attr_t *a,
                                void *(*fn)(void *), void *arg);

// Exercise console-only user/OpenPSID mappings without an SDK or device.
#define __PROSPERO__ 1
#define mkstemp probe_mkstemp
#define write probe_write
#define fsync probe_fsync
#define close probe_close
#define rename probe_rename
#define unlink probe_unlink
#define statvfs(...) probe_statvfs(__VA_ARGS__)
#define time probe_time
#define clock_gettime probe_clock_gettime
#define pthread_create probe_pthread_create
#include "../src/health.c"
#undef __PROSPERO__
#undef mkstemp
#undef write
#undef fsync
#undef close
#undef rename
#undef unlink
#undef statvfs
#undef time
#undef clock_gettime
#undef pthread_create

static int32_t effective = 12, foreground = 12, dummy = 99;
static int resolved = 1, refreshes;
static const char *key_error = "";
static const char *voice_error;
static time_t wall = HEALTH_CLOCK_FLOOR;
static int clock_error;
static int net_fail[2], net_calls, net_closes;
static int64_t mono;
static int disk_fail, creates, writes, syncs, file_closes, renames, removes;
static int own_from, own_to, interrupted;
static int id_fail, id_zero;
static uint64_t available = 20 * 1024 * 1024;
static char from_path[128], to_path[128];

static int logged;
static char last_log[200];
void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    ++logged;
}
int32_t console_effective_user(void) { return effective; }
int32_t console_foreground_raw(void) { return foreground; }
int console_is_dummy(int32_t uid) { return uid >= 0 && uid == dummy; }
void core_key_keep(void) { ++refreshes; } // refreshes the install folder first
int app_path_resolved(void) { assert(refreshes); return resolved; }
const char *core_key_error(void) { return key_error; }
int sceKernelGetOpenPsId(void *out)
{
    memset(out, id_zero ? 0 : 1, 16);
    return id_fail ? -1 : 0;
}
static time_t probe_time(time_t *out)
{
    if (out) *out = wall;
    return wall;
}
static int probe_clock_gettime(clockid_t clock, struct timespec *t)
{
    assert(clock == CLOCK_REALTIME);
    t->tv_sec = wall;
    t->tv_nsec = 123000000;
    return clock_error ? -1 : 0;
}
int64_t tls_now_ms(void) { mono += 1000; return mono; }
int tls_connect_cancel(tls_conn *c, const char *host, const char *port, int64_t deadline,
                       tls_cancel_fn cancel, void *ctx)
{
    int i = net_calls++;
    assert(i < 2 && net_closes == i);
    assert(!strcmp(host, i ? "remote-auth-gateway.discord.gg" : "discord.com"));
    assert(!strcmp(port, "443") && deadline == mono + 6000);
    assert(mono == (i ? 3000 : 1000) && !cancel && !ctx);
    c->deadline_ms = deadline;
    c->dns_failed = net_fail[i] == 1 || net_fail[i] == 4;
    c->cert_date_invalid = net_fail[i] == 2 || net_fail[i] == 4;
    return net_fail[i] ? -1 : 0;
}
static int asked, answered;
static long long clock_off;
int tls_write_all(tls_conn *c, const void *buf, size_t len)
{
    (void)c;
    assert(net_calls == 1 && len < 300 && !strncmp(buf, "HEAD /api/v9/gateway HTTP/1.0\r\nHost: discord.com\r\n", 50));
    ++asked;
    answered = 0;
    return 0;
}
void tls_set_deadline(tls_conn *c, int64_t deadline) { (void)c; assert(deadline == mono + 3000); }
int tls_read(tls_conn *c, void *buf, size_t len)
{
    static const char *const parts[] = {"HTTP/1.1 200 OK\r\nDate: x\r\n", "\r\n"};
    (void)c;
    assert(answered < 2 && len > 100); // not read past the end of the head
    memcpy(buf, parts[answered], strlen(parts[answered]));
    return (int)strlen(parts[answered++]);
}
void http_check_clock(const char *head) { assert(!strcmp(head, "HTTP/1.1 200 OK\r\nDate: x\r\n\r\n")); }
long long http_clock_off(void) { return clock_off; }
void tls_close(tls_conn *c)
{
    assert(net_closes < net_calls);
    ++net_closes;
    c->dns_failed = c->cert_date_invalid = 0; // flags must be captured before close
}
static int probe_mkstemp(char *path)
{
    ++creates;
    assert(creates <= 2 && !strcmp(path, "/data/dcord/.health-probe-XXXXXX"));
    if (disk_fail == creates) return -1;
    memcpy(path + strlen(path) - 6, creates == 1 ? "AAAAAA" : "BBBBBB", 6);
    strcpy(creates == 1 ? from_path : to_path, path);
    if (creates == 1) own_from = 1;
    else own_to = 1;
    return creates == 1 ? 40 : 41;
}
static ssize_t probe_write(int fd, const void *p, size_t n)
{
    assert(fd == 40 && own_from && n == 1 && !memcmp(p, "x", 1));
    ++writes;
    if (interrupted) { interrupted = 0; errno = EINTR; return -1; }
    return disk_fail == 4 ? -1 : disk_fail == 10 ? 0 : 1;
}
static int probe_fsync(int fd)
{
    assert(fd == 40 && own_from);
    ++syncs;
    return disk_fail == 5 ? -1 : 0;
}
static int probe_close(int fd)
{
    assert(fd == 40 || fd == 41);
    ++file_closes;
    return (fd == 41 && disk_fail == 3) || (fd == 40 && disk_fail == 6) ? -1 : 0;
}
static int probe_rename(const char *a, const char *b)
{
    assert(own_from && own_to && !strcmp(a, from_path) && !strcmp(b, to_path));
    ++renames;
    if (disk_fail == 7) return -1;
    own_from = 0;
    return 0;
}
static int probe_unlink(const char *path)
{
    ++removes;
    if (!strcmp(path, from_path)) { assert(own_from); own_from = 0; }
    else { assert(!strcmp(path, to_path) && own_to); own_to = 0; }
    return disk_fail == 8 ? -1 : 0;
}
static int probe_statvfs(const char *path, struct statvfs *st)
{
    assert(!strcmp(path, "/data/dcord"));
    memset(st, 0, sizeof *st);
    st->f_frsize = 1;
    st->f_bavail = available;
    return disk_fail == 9 ? -1 : 0;
}

static pthread_mutex_t barrier_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t barrier_cv = PTHREAD_COND_INITIALIZER;
static int entered, released, exited, launches, thread_fail;
static void *(*worker_fn)(void *);
static void *worker_arg;
static void *gated_worker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&barrier_lock);
    entered = 1;
    pthread_cond_broadcast(&barrier_cv);
    while (!released) pthread_cond_wait(&barrier_cv, &barrier_lock);
    pthread_mutex_unlock(&barrier_lock);
    worker_fn(worker_arg);
    pthread_mutex_lock(&barrier_lock);
    exited = 1;
    pthread_cond_broadcast(&barrier_cv);
    pthread_mutex_unlock(&barrier_lock);
    return NULL;
}
static int probe_pthread_create(pthread_t *t, const pthread_attr_t *attr,
                                void *(*fn)(void *), void *arg)
{
    int detached;
    assert(pthread_attr_getdetachstate(attr, &detached) == 0);
    assert(detached == PTHREAD_CREATE_DETACHED);
    ++launches;
    if (thread_fail) return EAGAIN;
    worker_fn = fn;
    worker_arg = arg;
    return pthread_create(t, attr, gated_worker, NULL);
}
static void wait_entered(void)
{
    pthread_mutex_lock(&barrier_lock);
    while (!entered) pthread_cond_wait(&barrier_cv, &barrier_lock);
    pthread_mutex_unlock(&barrier_lock);
}
static void finish_worker(void)
{
    pthread_mutex_lock(&barrier_lock);
    released = 1;
    pthread_cond_broadcast(&barrier_cv);
    while (!exited) pthread_cond_wait(&barrier_cv, &barrier_lock);
    pthread_mutex_unlock(&barrier_lock);
}
static void reset_probes(void)
{
    effective = foreground = 12;
    dummy = 99;
    resolved = 1;
    refreshes = 0;
    key_error = "";
    voice_error = NULL;
    wall = HEALTH_CLOCK_FLOOR;
    clock_error = 0;
    memset(net_fail, 0, sizeof net_fail);
    net_calls = net_closes = 0;
    mono = 0;
    health_done_mono = 0; // no cooldown from an earlier case
    disk_fail = creates = writes = syncs = file_closes = renames = removes = 0;
    own_from = own_to = interrupted = id_fail = id_zero = 0;
    available = 20 * 1024 * 1024;
    entered = released = exited = thread_fail = 0;
}
static const char *field(cJSON *j, const char *name)
{
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, name));
    assert(s);
    return s;
}
static cJSON *snapshot(int running)
{
    static const char *ids[] = {"console_user", "install", "clock", "network", "storage"};
    char *text = health_json(voice_error);
    assert(text);
    cJSON *j = cJSON_Parse(text);
    free(text);
    assert(j && cJSON_GetArraySize(j) == 3);
    cJSON *r = cJSON_GetObjectItemCaseSensitive(j, "running");
    cJSON *f = cJSON_GetObjectItemCaseSensitive(j, "finished_ms");
    cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "checks");
    assert(cJSON_IsBool(r) && cJSON_IsTrue(r) == running);
    assert(cJSON_IsNumber(f) && (running ? f->valuedouble == 0 : f->valuedouble > 0));
    assert(cJSON_IsArray(a) && cJSON_GetArraySize(a) == 5 + (voice_error != NULL));
    for (int i = 0; i < 5; ++i) {
        cJSON *c = cJSON_GetArrayItem(a, i);
        assert(cJSON_IsObject(c) && cJSON_GetArraySize(c) == 4);
        assert(!strcmp(field(c, "id"), ids[i]));
        const char *s = field(c, "status");
        assert(!strcmp(s, "ok") || !strcmp(s, "warn") || !strcmp(s, "block") || !strcmp(s, "running"));
        field(c, "detail"); field(c, "fix");
        if (!strcmp(s, "ok") || !strcmp(s, "running"))
            assert(!*field(c, "detail") && !*field(c, "fix"));
    }
    if (voice_error) {
        cJSON *c = cJSON_GetArrayItem(a, 5);
        assert(cJSON_IsObject(c) && cJSON_GetArraySize(c) == 4);
        assert(!strcmp(field(c, "id"), "voice"));
        assert(!strcmp(field(c, "status"), *voice_error ? "warn" : "ok"));
        assert(!strcmp(field(c, "detail"), voice_error));
        assert(!strcmp(field(c, "fix"), *voice_error ? "restart" : ""));
    }
    return j;
}
static void mapping(struct health_check c, const char *status, const char *detail, const char *fix)
{
    assert(!strcmp(c.status, status) && !strcmp(c.detail, detail) && !strcmp(c.fix, fix));
}
static void ok(struct health_check c) { mapping(c, "ok", "", ""); }
static void lifecycle(void)
{
    reset_probes();
    cJSON *j = snapshot(1); // lazy GET launches exactly once
    cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "checks");
    for (int i = 0; i < 5; ++i) assert(!strcmp(field(cJSON_GetArrayItem(a, i), "status"), "running"));
    cJSON_Delete(j);
    wait_entered();
    assert(launches == 1 && net_calls == 0 && refreshes == 0 && creates == 0);
    health_start(); // running POST is a no-op
    j = snapshot(1); cJSON_Delete(j);
    assert(launches == 1);
    finish_worker();
    j = snapshot(0);
    a = cJSON_GetObjectItemCaseSensitive(j, "checks");
    for (int i = 0; i < 5; ++i) assert(!strcmp(field(cJSON_GetArrayItem(a, i), "status"), "ok"));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(j, "finished_ms")) ==
           (double)wall * 1000 + 123);
    cJSON_Delete(j);
    assert(launches == 1 && net_calls == 2 && net_closes == 2 && asked == 1 && !logged);
    // The clock against Discord's: a warning from five minutes on, in either direction, never a block.
    static const struct { long long off; const char *status; } clocks[] = {{299, "ok"}, {300, "warn"}, {-2760, "warn"}, {0, "ok"}};
    for (unsigned i = 0; i < sizeof clocks / sizeof *clocks; i++) {
        clock_off = clocks[i].off;
        j = snapshot(0);
        cJSON *c = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j, "checks"), 2);
        assert(!strcmp(field(c, "status"), clocks[i].status) && !*field(c, "detail") == !strcmp(clocks[i].status, "ok"));
        cJSON_Delete(j);
    }
    reset_probes();
    resolved = 0; // one check fails: the log says which
    health_start(); // POST after finish starts fresh, clearing all previous results
    wait_entered();
    j = snapshot(1);
    a = cJSON_GetObjectItemCaseSensitive(j, "checks");
    for (int i = 0; i < 5; ++i) assert(!strcmp(field(cJSON_GetArrayItem(a, i), "status"), "running"));
    cJSON_Delete(j);
    assert(launches == 2);
    finish_worker();
    assert(logged == 1 && strstr(last_log, "system check: block: ") && strstr(last_log, "(install)"));
    j = snapshot(0); cJSON_Delete(j);

    reset_probes();
    thread_fail = 1;
    health_start();
    voice_error = ""; // Worker failure blocks only its five probes; startup remains ok.
    j = snapshot(0);
    a = cJSON_GetObjectItemCaseSensitive(j, "checks");
    for (int i = 0; i < 5; ++i) {
        cJSON *c = cJSON_GetArrayItem(a, i);
        assert(!strcmp(field(c, "status"), "block")); // nothing ran: Continue stays off
        assert(!strcmp(field(c, "detail"), "System checks couldn't start. Try again."));
        assert(!strcmp(field(c, "fix"), "retry"));
    }
    cJSON_Delete(j);
    voice_error = "Call audio could not start. Restart Dcord.";
    j = snapshot(0); cJSON_Delete(j);
    voice_error = "Call audio in games could not start. Restart Dcord.";
    j = snapshot(0); cJSON_Delete(j);
    voice_error = NULL; // Unknown startup is omitted, even after the checks finish.
    j = snapshot(0); cJSON_Delete(j);
    assert(launches == 3 && !net_calls && !creates);
    reset_probes();
    health_start(); // failed creation remains retryable
    wait_entered(); finish_worker();
    assert(launches == 4);
    health_start(); // within the cooldown after a finished run: remembered, not dropped
    assert(launches == 4);
    j = snapshot(1); cJSON_Delete(j); // still "running" while it waits
    assert(launches == 4);
    reset_probes(); // cooldown over (and fresh fakes for the run)
    j = snapshot(1); cJSON_Delete(j);
    assert(launches == 5); // the next GET started it
    wait_entered(); finish_worker();
    j = snapshot(0); cJSON_Delete(j);
    // The account row follows the console without a rerun.
    for (int there = 0; there < 2; ++there) {
        const int32_t was = effective;
        if (!there) effective = -1;
        char *text = health_json(NULL);
        assert(text && !!strstr(text, "Waiting for the console user.") == !there && launches == 5);
        free(text);
        effective = was;
    }
}
int main(void)
{
    alarm(60); // a worker that never starts fails the test instead of hanging make test
    lifecycle();
    reset_probes();
    ok(health_console());
    effective = -1;
    mapping(health_console(), "block", "Waiting for the console user.", "switch_user");
    foreground = dummy;
    mapping(health_console(), "block", "Switch to your own console account.", "switch_user");
    effective = 12; ok(health_console()); // dummy with cached real owner is fine
    ok(health_install());
    key_error = "sensitive path must never escape";
    mapping(health_install(), "block", "The app and core keys don't match. Restart Dcord.", "restart");
    resolved = 0;
    mapping(health_install(), "block", "Dcord can't find its install folder. Reinstall Dcord.", "reinstall");
    assert(refreshes == 3);
    const int64_t times[] = {INT64_C(1798156799), INT64_C(1798156800),
        INT64_C(2429308800), INT64_C(2429308801), -1};
    for (int i = 0; i < 5; ++i) {
        wall = times[i];
        if (i == 1 || i == 2) ok(health_clock());
        else mapping(health_clock(), "block", "Set the console's date and time.", "set_clock");
    }
    clock_error = 1; wall = HEALTH_CLOCK_FLOOR;
    assert(health_epoch_ms() == (int64_t)wall * 1000);
    wall = -1; assert(health_epoch_ms() > 0);
    for (int stage = 0; stage < 2; ++stage) {
        for (int error = 0; error <= 4; ++error) {
            reset_probes(); net_fail[stage] = error;
            struct health_check c = health_network();
            if (!error) ok(c);
            else if (stage) // discord.com worked: browser sign-in still can
                mapping(c, "warn", "QR sign-in is blocked. Sign in with the browser, or allow "
                        "remote-auth-gateway.discord.gg.", error == 2 ? "set_clock" : "retry");
            else if (error == 1 || error == 4)
                mapping(c, "block", "No internet connection, or DNS is blocked.", "retry");
            else if (error == 2)
                mapping(c, "block", "Set the console's date and time.", "set_clock");
            else mapping(c, "block", "Can't reach Discord. Check your network or DNS blocker.", "retry");
            assert(net_calls == (error && stage == 0 ? 1 : 2) && net_closes == net_calls);
        }
    }
    const char *save = "Dcord can't save to its data folder, so sign-in won't be remembered.";
    for (int failure = 0; failure <= 10; ++failure) {
        reset_probes(); disk_fail = failure;
        if (failure) mapping(health_storage(), "warn", save, "");
        else ok(health_storage());
        assert(!own_from && !own_to);
        assert(creates == (failure == 1 ? 1 : 2));
        assert(file_closes == (failure == 1 ? 0 : failure == 2 ? 1 : 2));
        if (!failure) assert(writes == 1 && syncs == 1 && renames == 1 && removes == 1);
    }
    reset_probes(); interrupted = 1;
    ok(health_storage()); assert(writes == 2);
    reset_probes(); available--;
    mapping(health_storage(), "warn", "The console is almost out of space.", "");
    reset_probes(); available = UINT64_MAX; ok(health_storage());
    reset_probes(); id_fail = 1;
    mapping(health_storage(), "warn", save, "");
    reset_probes(); id_zero = 1; available = 0;
    mapping(health_storage(), "warn", "The console is almost out of space.", ""); // space first: a full disk fails writes too
    puts("health: lifecycle, exact schema, mappings, deadlines, owned storage and identity passed");
    return 0;
}
