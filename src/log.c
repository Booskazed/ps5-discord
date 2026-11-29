// SPDX-License-Identifier: AGPL-3.0-or-later
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "status.h"

#ifdef __PROSPERO__
#include <ps5/klog.h>
#endif

static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;
static int file_fd = -1;
static char core_path[512], previous_path[512], logs_dir[400], app_dir[400];
static _Atomic time_t app_seen;
static _Atomic int writer_ready;
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_wake = PTHREAD_COND_INITIALIZER;
static char pending[64][512];
static unsigned queue_head, queue_count;
static void file_line(const char *line);

static void *file_loop(void *unused)
{
    (void)unused;
    for (;;) {
        char line[512];
        pthread_mutex_lock(&queue_lock);
        while (!queue_count)
            pthread_cond_wait(&queue_wake, &queue_lock);
        memcpy(line, pending[queue_head], sizeof line);
        queue_head = (queue_head + 1) % 64;
        queue_count--;
        pthread_mutex_unlock(&queue_lock);
        file_line(line); // filesystem delays never hold the queue lock or a LOG caller
    }
    return NULL;
}

static void queue_line(const char *line)
{
    if (!atomic_load(&writer_ready) || pthread_mutex_trylock(&queue_lock) != 0)
        return;
    if (queue_count < 64) {
        snprintf(pending[(queue_head + queue_count) % 64], sizeof pending[0], "%s", line);
        queue_count++;
        pthread_cond_signal(&queue_wake);
    }
    pthread_mutex_unlock(&queue_lock);
}

// Copy a snapshot of the tail, never more than LOG_FILE_LIMIT bytes. Atomic replacement
// keeps interrupted copies from exposing partial output or damaging the previous copy.
int log_copy_tail(const char *source, const char *destination)
{
    int in = open(source, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    struct stat st;
    if (in < 0)
        return -1;
    if (fstat(in, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(in);
        return -1;
    }
    char temp[600];
    if (snprintf(temp, sizeof temp, "%s.XXXXXX", destination) >= (int)sizeof temp) {
        close(in);
        return -1;
    }
    int out = mkstemp(temp), ok = out >= 0;
    off_t left = st.st_size > LOG_FILE_LIMIT ? LOG_FILE_LIMIT : st.st_size;
    off_t offset = st.st_size - left;
    char buffer[16384];
    while (ok && left > 0) {
        size_t want = left < (off_t)sizeof buffer ? (size_t)left : sizeof buffer;
        ssize_t n = pread(in, buffer, want, offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) { // source truncated during the copy: try again on the next poll
            ok = 0;
            break;
        }
        ssize_t at = 0;
        while (at < n) {
            ssize_t w = write(out, buffer + at, (size_t)(n - at));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                ok = 0;
                break;
            }
            at += w;
        }
        offset += n;
        left -= n;
    }
    close(in);
    if (out >= 0 && close(out) != 0)
        ok = 0;
    if (ok && rename(temp, destination) == 0)
        return 0;
    if (out >= 0)
        unlink(temp);
    return -1;
}

typedef struct { int valid; struct stat info; } copy_stamp;
static copy_stamp copied[2]; // only the copying thread uses these after log_init

static void copy_app_logs(void)
{
    const char *names[] = {"app.log", "app.prev.log"};
    for (int i = 0; i < 2; i++) {
        char source[512], destination[512];
        struct stat st;
        snprintf(source, sizeof source, "%s/%s", app_dir, names[i]);
        snprintf(destination, sizeof destination, "%s/%s", logs_dir, names[i]);
        if (stat(source, &st) != 0)
            continue;
        const struct stat *was = &copied[i].info;
        if (copied[i].valid && was->st_dev == st.st_dev && was->st_ino == st.st_ino &&
            was->st_size == st.st_size && was->st_mtim.tv_sec == st.st_mtim.tv_sec &&
            was->st_mtim.tv_nsec == st.st_mtim.tv_nsec)
            continue;
        if (log_copy_tail(source, destination) == 0)
            copied[i].info = st, copied[i].valid = 1;
    }
}

void log_app_activity(void)
{
    atomic_store(&app_seen, time(NULL)); // no disk I/O on a request thread
}

static void *copy_loop(void *unused)
{
    (void)unused;
    int connected = 0;
    time_t last = time(NULL);
    for (;;) {
        sleep(1);
        time_t now = time(NULL), seen = atomic_load(&app_seen);
        int active = seen && now - seen <= 8;
        if (active != connected || now < last || now - last >= 60) {
            copy_app_logs();
            connected = active;
            last = now;
        }
    }
    return NULL;
}

int log_init(const char *directory, const char *app_source)
{
    // Called once at startup, before other threads log. NULL source disables copying
    // for standalone host runs/tests, which have no console sandbox.
    if (snprintf(logs_dir, sizeof logs_dir, "%s", directory) >= (int)sizeof logs_dir ||
        (mkdir(directory, 0700) != 0 && errno != EEXIST))
        return -1;
    snprintf(core_path, sizeof core_path, "%s/core.log", logs_dir);
    snprintf(previous_path, sizeof previous_path, "%s/core.prev.log", logs_dir);
    file_fd = open(core_path, O_WRONLY | O_CREAT | O_APPEND | O_NONBLOCK | O_NOFOLLOW, 0600);
    pthread_t writer;
    int file_ok = file_fd >= 0 && pthread_create(&writer, NULL, file_loop, NULL) == 0;
    if (file_ok) {
        pthread_detach(writer);
        atomic_store(&writer_ready, 1);
    }
    if (app_source) {
        if (snprintf(app_dir, sizeof app_dir, "%s", app_source) >= (int)sizeof app_dir)
            return -1;
        copy_app_logs();
        pthread_t thread;
        pthread_attr_t attr;
        if (pthread_attr_init(&attr) != 0)
            return -1;
        int r = pthread_attr_setstacksize(&attr, 128 * 1024);
        if (!r)
            r = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (!r)
            r = pthread_create(&thread, &attr, copy_loop, NULL);
        pthread_attr_destroy(&attr);
        if (r)
            return -1;
    }
    return file_ok ? 0 : -1;
}

static void file_line_locked(const char *line)
{
    if (file_fd >= 0) {
        char output[544];
        int n = snprintf(output, sizeof output, "[discord] %s\n", line);
        struct stat st;
        int ok = fstat(file_fd, &st) == 0 && S_ISREG(st.st_mode);
        if (ok && st.st_size + n > LOG_FILE_LIMIT) {
            ok = rename(core_path, previous_path) == 0;
            if (ok) {
                close(file_fd);
                file_fd = open(core_path, O_WRONLY | O_CREAT | O_APPEND | O_NONBLOCK | O_NOFOLLOW, 0600);
            }
        }
        if (ok && file_fd >= 0) {
            size_t at = 0;
            while (at < (size_t)n) {
                ssize_t w = write(file_fd, output + at, (size_t)n - at);
                if (w < 0 && errno == EINTR)
                    continue;
                if (w <= 0)
                    break;
                at += (size_t)w;
            }
        }
    }
}

static void file_line(const char *line)
{
    if (pthread_mutex_trylock(&file_lock) != 0)
        return;
    file_line_locked(line);
    pthread_mutex_unlock(&file_lock);
}

void log_info_printf(const char *fmt, ...)
{
    char line[512] = "INFO ";
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + 5, sizeof line - 5, fmt, ap);
    va_end(ap);
#ifdef __PROSPERO__
    klog_printf("[discord] %s\n", line);
#else
    fprintf(stderr, "[discord] %s\n", line);
#endif
    // Cleanup must record each action even if the background queue is full.
    pthread_mutex_lock(&file_lock);
    file_line_locked(line);
    pthread_mutex_unlock(&file_lock);
    status_log(line);
}

void log_printf(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
#ifdef __PROSPERO__
    klog_printf("[discord] %s\n", line);
#else
    fprintf(stderr, "[discord] %s\n", line);
#endif
    queue_line(line);
    status_log(line);
}
