// SPDX-License-Identifier: AGPL-3.0-or-later
#include "data_paths.h"
#include "log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// The snapshot is built privately, then published as a complete real directory.
// A receipt identifies our published inode if a crash precedes the final marker;
// an unrelated real legacy directory is never merged or overwritten.
#define ROLLBACK_STAGE ".rollback-copy-v1-stage"
#define ROLLBACK_PENDING ".rollback-copy-v1-pending"
#define ROLLBACK_MARKER ".rollback-copy-v1"
static int cleanup_tree(int parent, const char *name, const char *where, int guards, unsigned depth);

static int rollback_selected(const char *name)
{
    size_t n = strlen(name);
    return !strcmp(name, "token") || !strncmp(name, "token-", 6) ||
           !strcmp(name, "prefs") || !strncmp(name, "prefs-", 6) ||
           !strcmp(name, "bt") || !strcmp(name, "remoteplay-use") || !strcmp(name, "update-bad") ||
           (n >= 15 && !strncmp(name, "remoteplay-", 11) &&
            (!strcmp(name + n - 4, ".bin") || !strcmp(name + n - 4, ".txt")));
}

static int rollback_file(int source, int target, const char *name, mode_t mode)
{
    int in = openat(source, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (in < 0)
        return 0;
    struct stat st;
    if (fstat(in, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(in);
        return 0;
    }
    char temp[64];
    int out = -1;
    for (unsigned i = 0; i < 128; i++) {
        snprintf(temp, sizeof temp, ".rollback-copy-file-%u.tmp", i);
        if (!strcmp(temp, name))
            continue;
        out = openat(target, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (out >= 0 || errno != EEXIST)
            break;
    }
    int ok = out >= 0;
    char buffer[16384];
    while (ok) {
        ssize_t n = read(in, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ok = n == 0;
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
    }
    close(in);
    if (ok)
        ok = fchmod(out, mode) == 0 && fsync(out) == 0;
    if (out >= 0 && close(out) != 0)
        ok = 0;
    if (ok)
        ok = renameat(target, temp, target, name) == 0 && fsync(target) == 0;
    if (!ok && out >= 0)
        unlinkat(target, temp, 0);
    return ok;
}

static int rollback_entries(int source, int target, int all, unsigned depth)
{
    if (depth >= 16)
        return 0;
    int scan = openat(source, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *dir = scan >= 0 ? fdopendir(scan) : NULL;
    if (!dir) {
        if (scan >= 0)
            close(scan);
        return 0;
    }
    int ok = 1;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno)
                ok = 0;
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || (!all && !rollback_selected(name)))
            continue;
        struct stat st;
        if (fstatat(source, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            ok = 0;
            break;
        }
        if (S_ISDIR(st.st_mode) && (all || !strcmp(name, "bt"))) {
            if (mkdirat(target, name, 0700) != 0) {
                ok = 0;
                break;
            }
            int from = openat(source, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            int to = openat(target, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            ok = from >= 0 && to >= 0 && rollback_entries(from, to, 1, depth + 1) &&
                 fchmod(to, st.st_mode & 0777) == 0 && fsync(to) == 0;
            if (from >= 0)
                close(from);
            if (to >= 0)
                close(to);
        } else if (S_ISREG(st.st_mode) && (all || strcmp(name, "bt"))) {
            mode_t mode = !all && (!strcmp(name, "token") || !strncmp(name, "token-", 6))
                              ? 0600 : st.st_mode & 0777;
            ok = rollback_file(source, target, name, mode);
        } else {
            ok = 0; // refuse symlinks/devices rather than copying private data outside the allowlist
        }
        if (!ok)
            break;
    }
    closedir(dir);
    return ok && fsync(target) == 0;
}

static int rollback_marker_present(int root)
{
    struct stat st;
    if (fstatat(root, ROLLBACK_MARKER, &st, AT_SYMLINK_NOFOLLOW) == 0)
        return S_ISREG(st.st_mode) ? 1 : -1;
    return errno == ENOENT ? 0 : -1;
}

static int rollback_mark(int root)
{
    int fd = openat(root, ROLLBACK_MARKER, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return errno == EEXIST && rollback_marker_present(root) == 1;
    int ok = fsync(fd) == 0;
    close(fd);
    if (ok)
        ok = fsync(root) == 0;
    if (!ok)
        unlinkat(root, ROLLBACK_MARKER, 0);
    return ok;
}

static int rollback_owned(int root, const struct stat *legacy)
{
    char text[128] = {0}, extra;
    int fd = openat(root, ROLLBACK_PENDING, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    struct stat st;
    ssize_t n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, text, sizeof text - 1) : -1;
    close(fd);
    uintmax_t device, inode;
    return n > 0 && sscanf(text, "%ju %ju %c", &device, &inode, &extra) == 2 &&
           device == (uintmax_t)legacy->st_dev && inode == (uintmax_t)legacy->st_ino;
}

static int rollback_receipt(int root, int stage)
{
    struct stat st;
    if (fstat(stage, &st) != 0)
        return 0;
    const char *temp = ".rollback-copy-receipt.tmp";
    if (unlinkat(root, temp, 0) != 0 && errno != ENOENT)
        return 0;
    int fd = openat(root, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return 0;
    char text[128];
    int n = snprintf(text, sizeof text, "%ju %ju\n", (uintmax_t)st.st_dev, (uintmax_t)st.st_ino);
    int ok = write(fd, text, (size_t)n) == n && fsync(fd) == 0;
    close(fd);
    if (ok)
        ok = renameat(root, temp, root, ROLLBACK_PENDING) == 0 && fsync(root) == 0;
    if (!ok)
        unlinkat(root, temp, 0);
    return ok;
}

// Staging is ours, never the live rollback directory. Make read-only copied BT
// subdirectories removable before discarding an interrupted staging attempt.
static int rollback_stage_writable(int parent, const char *name, unsigned depth)
{
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return 1;
    if (depth >= 16)
        return 0;
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    int ok = fchmod(fd, 0700) == 0;
    DIR *dir = ok ? fdopendir(fd) : NULL;
    if (!dir) {
        close(fd);
        return 0;
    }
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno)
                ok = 0;
            break;
        }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            !rollback_stage_writable(fd, entry->d_name, depth + 1))
            ok = 0;
    }
    closedir(dir);
    return ok;
}

static int rollback_sync_parent(const char *path)
{
    char parent[512];
    if (snprintf(parent, sizeof parent, "%s", path) >= (int)sizeof parent)
        return 0;
    char *slash = strrchr(parent, '/');
    if (!slash || slash == parent)
        return 0;
    *slash = 0;
    int fd = open(parent, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int ok = fd >= 0 && fsync(fd) == 0;
    if (fd >= 0)
        close(fd);
    return ok;
}

static int rollback_publish(const char *legacy, const char *current, int root, int replace_link)
{
    if (!rollback_stage_writable(root, ROLLBACK_STAGE, 0) ||
        !cleanup_tree(root, ROLLBACK_STAGE, current, 0, 0) || mkdirat(root, ROLLBACK_STAGE, 0700) != 0)
        return 0;
    int stage = openat(root, ROLLBACK_STAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int ok = stage >= 0 && rollback_entries(root, stage, 0, 0) && rollback_receipt(root, stage);
    if (stage >= 0)
        close(stage);
    if (!ok)
        return 0;
    // Do not remove the dev-build symlink until the complete snapshot is ready.
    struct stat old;
    if (lstat(legacy, &old) == 0) {
        struct stat linked, source;
        if (!replace_link || !S_ISLNK(old.st_mode) || stat(legacy, &linked) != 0 || fstat(root, &source) != 0 ||
            linked.st_dev != source.st_dev || linked.st_ino != source.st_ino || unlink(legacy) != 0)
            return 0;
    } else if (errno != ENOENT) {
        return 0;
    }
    // Both production paths are on /data. An unrelated real legacy directory is
    // rejected above, never merged. Only a fully fsynced directory is published.
    if (renameat(root, ROLLBACK_STAGE, AT_FDCWD, legacy) != 0)
        return 0;
    if (!rollback_sync_parent(legacy) || fsync(root) != 0 || !rollback_mark(root))
        return 0;
    if (unlinkat(root, ROLLBACK_PENDING, 0) != 0 && errno != ENOENT)
        return 0;
    return fsync(root) == 0;
}

int data_prepare(const char *legacy, const char *current)
{
    struct stat before, now;
    int result = 0;
    int have_old = lstat(legacy, &before) == 0;
    if (!have_old && errno != ENOENT)
        return DATA_FAILED;
    if (lstat(current, &now) != 0) {
        if (errno != ENOENT)
            return DATA_FAILED;
        if (have_old && S_ISDIR(before.st_mode)) {
            if (rename(legacy, current) != 0)
                return DATA_FAILED;
            result |= DATA_MIGRATED;
            have_old = 0;
        } else if (mkdir(current, 0700) != 0 && errno != EEXIST) {
            return DATA_FAILED;
        }
        if (lstat(current, &now) != 0)
            return result | DATA_FAILED;
    }
    if (!S_ISDIR(now.st_mode))
        return result | DATA_FAILED;
    int root = open(current, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0)
        return result | DATA_COPY_FAILED;
    int marker = rollback_marker_present(root);
    if (have_old && S_ISDIR(before.st_mode)) {
        result |= DATA_BOTH_EXIST; // includes a completed snapshot and rollback writes: never overwrite
        if (!marker && rollback_owned(root, &before)) {
            // Publication was atomic and complete; only its final marker was interrupted.
            if (rollback_sync_parent(legacy) && rollback_mark(root))
                result |= DATA_COPIED;
            else
                result |= DATA_COPY_FAILED;
        }
        if (rollback_marker_present(root) == 1) {
            if (unlinkat(root, ROLLBACK_PENDING, 0) != 0 && errno != ENOENT)
                result |= DATA_COPY_FAILED;
        }
    } else {
        int ours = !have_old;
        if (have_old && S_ISLNK(before.st_mode)) {
            struct stat linked;
            ours = stat(legacy, &linked) == 0 && linked.st_dev == now.st_dev && linked.st_ino == now.st_ino;
        }
        if (!ours)
            result |= DATA_BOTH_EXIST;
        else if (marker < 0)
            result |= DATA_COPY_FAILED;
        else if (!marker || have_old) {
            if (rollback_publish(legacy, current, root, have_old))
                result |= DATA_COPIED;
            else
                result |= DATA_COPY_FAILED;
        }
    }
    close(root);
    return result;
}

// Cleanup is intentionally an allowlist: never sweep private data or follow symlinks.
static int cleanup_unlink(int dir, const char *name, const char *where)
{
    if (unlinkat(dir, name, 0) == 0) {
        log_info_printf("cleanup: removed %s/%s", where, name);
        return 1;
    }
    if (errno == ENOENT)
        return 1;
    log_info_printf("cleanup: cannot remove %s/%s (errno %d); will retry", where, name, errno);
    return 0;
}

static int cleanup_tree(int parent, const char *name, const char *where, int guards, unsigned depth)
{
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT)
            return 1;
        log_info_printf("cleanup: cannot inspect %s/%s (errno %d)", where, name, errno);
        return 0;
    }
    if (!S_ISDIR(st.st_mode))
        return cleanup_unlink(parent, name, where); // unlink a symlink, never its target
    if (depth >= 16) {
        log_info_printf("cleanup: tree too deep under %s; leaving remainder for manual review", where);
        return 0;
    }
    char path[1024];
    if (snprintf(path, sizeof path, "%s/%s", where, name) >= (int)sizeof path) {
        log_info_printf("cleanup: path too long under %s; will retry", where);
        return 0;
    }
    int child = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *entries = child >= 0 ? fdopendir(child) : NULL;
    if (!entries) {
        if (child >= 0)
            close(child);
        log_info_printf("cleanup: cannot open %s (errno %d); will retry", path, errno);
        return 0;
    }
    int ok = 1;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(entries);
        if (!entry) {
            if (errno) {
                log_info_printf("cleanup: cannot list %s (errno %d)", path, errno);
                ok = 0;
            }
            break;
        }
        const char *n = entry->d_name;
        if (!strcmp(n, ".") || !strcmp(n, "..") ||
            (guards && (!strcmp(n, "parent.lock") || !strcmp(n, "worker.lock"))))
            continue;
        if (!cleanup_tree(child, n, path, 0, depth + 1))
            ok = 0;
    }
    // Keep the old overlay's locked inodes in place until every other entry is gone.
    if (ok && guards) {
        ok = cleanup_unlink(child, "parent.lock", path);
        if (!cleanup_unlink(child, "worker.lock", path))
            ok = 0;
    }
    closedir(entries);
    if (!ok)
        return 0;
    if (unlinkat(parent, name, AT_REMOVEDIR) == 0) {
        log_info_printf("cleanup: removed directory %s", path);
        return 1;
    }
    log_info_printf("cleanup: cannot remove directory %s (errno %d); will retry", path, errno);
    return 0;
}

// Open only the named tree's parent; recursive deletion never follows child symlinks.
static int cleanup_external_tree(const char *path)
{
    char parent[512];
    if (snprintf(parent, sizeof parent, "%s", path) >= (int)sizeof parent)
        return 0;
    char *name = strrchr(parent, '/');
    if (!name || name == parent || !name[1])
        return 0;
    *name++ = 0;
    int dir = open(parent, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir < 0) {
        log_info_printf("cleanup: cannot open parent of %s (errno %d); will retry", path, errno);
        return 0;
    }
    int ok = cleanup_tree(dir, name, parent, 0, 0);
    if (ok && fsync(dir) != 0)
        ok = 0;
    close(dir);
    return ok;
}

static int cleanup_move_log(int root, int logs, const char *name, const char *target, const char *current)
{
    struct stat st;
    if (fstatat(root, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT)
            return 1;
        log_info_printf("cleanup: cannot inspect %s/%s (errno %d)", current, name, errno);
        return 0;
    }
    if (!S_ISREG(st.st_mode)) {
        log_info_printf("cleanup: refusing non-regular legacy log %s/%s; will retry", current, name);
        return 0;
    }
    // link + unlink is a same-filesystem, no-clobber move. If interrupted after
    // link, the next run sees the destination and only removes the old name.
    if (linkat(root, name, logs, target, 0) == 0)
        log_info_printf("cleanup: kept %s/%s as logs/%s", current, name, target);
    else if (errno != EEXIST) {
        log_info_printf("cleanup: cannot move %s/%s (errno %d); will retry", current, name, errno);
        return 0;
    } else {
        log_info_printf("cleanup: logs/%s already exists; removing obsolete %s/%s", target, current, name);
    }
    return cleanup_unlink(root, name, current);
}

// Return an fd held until deletion finishes, -1 if absent, -2 if busy/unsure.
static int cleanup_lock(int dir, const char *name, const char *where, int create)
{
    int fd = openat(dir, name, O_RDWR | O_NONBLOCK | O_NOFOLLOW | (create ? O_CREAT : 0), 0600);
    if (fd < 0) {
        if (!create && errno == ENOENT)
            return -1;
        log_info_printf("cleanup: cannot guard %s/%s (errno %d); deferred", where, name, errno);
        return -2;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || flock(fd, LOCK_EX | LOCK_NB) != 0) {
        log_info_printf("cleanup: %s/%s busy or unsafe; deferred", where, name);
        close(fd);
        return -2;
    }
    log_info_printf("cleanup: acquired guard %s/%s", where, name);
    return fd;
}

static int cleanup_marker(int root, const char *name)
{
    struct stat st;
    if (fstatat(root, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
        return S_ISREG(st.st_mode) ? 1 : -1;
    return errno == ENOENT ? 0 : -1;
}

static int cleanup_mark(int root, const char *name)
{
    // All affected directories are synced before recording completion. An empty
    // marker is atomic; an interrupted earlier step leaves the marker absent.
    int fd = openat(root, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) {
        log_info_printf("cleanup: cannot create %s (errno %d); will retry", name, errno);
        return 0;
    }
    int ok = fsync(fd) == 0;
    close(fd);
    if (ok)
        ok = fsync(root) == 0;
    if (!ok) {
        cleanup_unlink(root, name, "data directory");
        log_info_printf("cleanup: cannot sync %s; will retry", name);
        return 0;
    }
    log_info_printf("cleanup: completed %s", name);
    return 1;
}

static int cleanup_general(int root, const char *current, const char *probe, const char *assets)
{
    int ok = 1;
    if (mkdirat(root, "logs", 0700) == 0)
        log_info_printf("cleanup: created %s/logs", current);
    else if (errno != EEXIST)
        ok = 0;
    int logs = openat(root, "logs", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (logs < 0) {
        log_info_printf("cleanup: cannot open %s/logs (errno %d); will retry", current, errno);
        ok = 0;
    } else {
        if (!cleanup_move_log(root, logs, "capture.log", "capture.log", current))
            ok = 0;
        if (!cleanup_move_log(root, logs, "capture.log.prev", "capture.prev.log", current))
            ok = 0;
        if (fsync(logs) != 0)
            ok = 0;
        close(logs);
    }
    const char *obsolete[] = {"vpad-probe.log", "usb-audio-probe.log", "usb-audio-probe.wav", "controller-audio.log"};
    for (size_t i = 0; i < sizeof obsolete / sizeof *obsolete; i++)
        if (!cleanup_unlink(root, obsolete[i], current))
            ok = 0;
    int scan = openat(root, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *entries = scan >= 0 ? fdopendir(scan) : NULL;
    if (!entries) {
        if (scan >= 0)
            close(scan);
        log_info_printf("cleanup: cannot list %s (errno %d); will retry", current, errno);
        ok = 0;
    } else {
        for (;;) {
            errno = 0;
            struct dirent *entry = readdir(entries);
            if (!entry) {
                if (errno)
                    ok = 0;
                break;
            }
            const char *name = entry->d_name;
            size_t length = strlen(name);
            // Exact equivalent of vpad-usb-*.log for a single directory entry.
            if (length >= 13 && !strncmp(name, "vpad-usb-", 9) && !strcmp(name + length - 4, ".log") &&
                !cleanup_unlink(root, name, current))
                ok = 0;
        }
        closedir(entries);
    }
    // These names still coordinate helpers surviving a core restart. Never unlink
    // an in-use lock inode or handback marker: leave general cleanup pending.
    int vpad = cleanup_lock(root, "vpad-probe.lock", current, 0);
    int usb = cleanup_lock(root, "ds5-usb.lock", current, 0);
    if (vpad == -2 || usb == -2)
        ok = 0;
    else {
        const char *locks[] = {"vpad-probe.lock", "ds5-usb.lock", "ds5-usb.handback"};
        for (size_t i = 0; i < sizeof locks / sizeof *locks; i++)
            if (!cleanup_unlink(root, locks[i], current))
                ok = 0;
    }
    if (vpad >= 0)
        close(vpad);
    if (usb >= 0)
        close(usb);
    if (!cleanup_external_tree(probe))
        ok = 0;
    int app = open(assets, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (app < 0) {
        log_info_printf("cleanup: cannot open %s (errno %d); will retry", assets, errno);
        ok = 0;
    } else {
        // Keep ps5-discord.elf and the real /data/ps5-discord rollback snapshot.
        // A future release can retire both bridges together, after old updaters.
        const char *old[] = {"overlay.elf", "overlay-restart.elf", "overlay.build", "discord-capture.elf"};
        for (size_t i = 0; i < sizeof old / sizeof *old; i++)
            if (!cleanup_unlink(app, old[i], assets))
                ok = 0;
        if (fsync(app) != 0)
            ok = 0;
        close(app);
    }
    if (fsync(root) != 0)
        ok = 0;
    return ok && cleanup_mark(root, ".cleanup-v1");
}

static int cleanup_read(int dir, const char *name, void *out, size_t size, int exact)
{
    int fd = openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    struct stat st;
    int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (!exact || st.st_size == (off_t)size);
    size_t at = 0;
    while (ok && at < size) {
        ssize_t n = read(fd, (char *)out + at, size - at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            ok = 0;
        else
            at += (size_t)n;
    }
    close(fd);
    return ok;
}

static int cleanup_new_overlay(int root, const char *assets)
{
    // Prefixes of protocol.hpp Request/Status; validate both, the shared token,
    // a fresh monotonic heartbeat, and the build shipped in this app's assets.
    uint64_t request[3];
    struct { uint64_t signature, token, at_ms, updates; int32_t state; uint32_t attempts; } status;
    char build[17] = {0};
    int runtime = openat(root, "overlay", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int app = open(assets, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int ok = runtime >= 0 && app >= 0 && cleanup_read(runtime, "request.bin", request, sizeof request, 0) &&
             cleanup_read(runtime, "status.bin", &status, sizeof status, 0) &&
             cleanup_read(app, "dcord-overlay.build", build, 16, 1);
    // A fresh file alone may belong to a worker that just exited. Require an
    // actual lock owner in the new runtime directory as well as matching status.
    int worker = ok ? openat(runtime, "worker.lock", O_RDWR | O_NONBLOCK | O_NOFOLLOW) : -1;
    struct stat lock_stat;
    ok = ok && worker >= 0 && fstat(worker, &lock_stat) == 0 && S_ISREG(lock_stat.st_mode);
    if (ok) {
        int acquired = flock(worker, LOCK_EX | LOCK_NB);
        ok = acquired != 0 && errno == EWOULDBLOCK;
    }
    if (worker >= 0)
        close(worker);
    if (runtime >= 0)
        close(runtime);
    if (app >= 0)
        close(app);
    if (!ok)
        return 0;
    for (int i = 0; i < 16; i++)
        if (!isxdigit((unsigned char)build[i]))
            return 0;
    uint64_t bundled = strtoull(build, NULL, 16);
    const uint64_t magic = UINT64_C(0x31434f504c564f44);
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;
    uint64_t ms = (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
    return bundled && request[0] == magic && request[1] == bundled && request[2] &&
           status.signature == magic && status.token == request[2] && status.state == 2 &&
           (status.at_ms > ms ? status.at_ms - ms <= 1000 : ms - status.at_ms < 3000);
}

static int cleanup_overlay(int root, const char *legacy, const char *assets)
{
    struct stat st;
    if (lstat(legacy, &st) != 0) {
        if (errno == ENOENT)
            return cleanup_mark(root, ".cleanup-v1-overlay");
        log_info_printf("cleanup: cannot inspect %s (errno %d); overlay deferred", legacy, errno);
        return 0;
    }
    if (!S_ISDIR(st.st_mode) || !cleanup_new_overlay(root, assets)) {
        log_info_printf("cleanup: new overlay build not confirmed or legacy path unsafe; leaving %s", legacy);
        return 0;
    }
    int dir = open(legacy, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir < 0) {
        log_info_printf("cleanup: cannot open %s (errno %d); overlay deferred", legacy, errno);
        return 0;
    }
    int parent = cleanup_lock(dir, "parent.lock", legacy, 1);
    int worker = cleanup_lock(dir, "worker.lock", legacy, 1);
    int ok = parent >= 0 && worker >= 0;
    if (ok) {
        char container[512];
        if (snprintf(container, sizeof container, "%s", legacy) >= (int)sizeof container)
            ok = 0;
        else {
            char *name = strrchr(container, '/');
            if (!name || name == container || !name[1])
                ok = 0;
            else {
                *name++ = 0;
                int base = open(container, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
                ok = base >= 0 && cleanup_tree(base, name, container, 1, 0);
                if (base >= 0) {
                    if (ok && fsync(base) != 0)
                        ok = 0;
                    close(base);
                }
            }
        }
    }
    if (parent >= 0)
        close(parent);
    if (worker >= 0)
        close(worker);
    close(dir);
    return ok && cleanup_mark(root, ".cleanup-v1-overlay");
}

int data_cleanup(const char *current, const char *legacy_probe, const char *legacy_overlay, const char *assets)
{
    int root = open(current, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) {
        log_info_printf("cleanup: cannot open %s (errno %d); deferred", current, errno);
        return 1;
    }
    int general = cleanup_marker(root, ".cleanup-v1");
    int overlay = cleanup_marker(root, ".cleanup-v1-overlay");
    if (general < 0 || overlay < 0)
        log_info_printf("cleanup: invalid or unreadable completion marker; affected cleanup deferred");
    if (!general)
        general = cleanup_general(root, current, legacy_probe, assets);
    if (!overlay)
        overlay = cleanup_overlay(root, legacy_overlay, assets);
    close(root);
    if (general != 1)
        log_info_printf("cleanup: general cleanup incomplete; retry on next start");
    if (overlay != 1)
        log_info_printf("cleanup: overlay cleanup incomplete; retry on next start");
    return general == 1 && overlay == 1 ? 0 : 1;
}
