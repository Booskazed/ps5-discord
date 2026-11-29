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

// PS5 /data reports EPERM for some absent names as well as ENOENT.
static int path_absent(void)
{
    return errno == ENOENT || errno == EPERM;
}

static int rollback_error(const char *call, const char *path)
{
    int error = errno;
    log_info_printf("data: rollback %s %s (errno %d); will retry", call, path, error);
    errno = error;
    return 0;
}

static int cleanup_absent(const char *where, const char *name)
{
    // Remember absent allowlisted paths for this process, including retries and
    // the lock check followed by unlink. Completion markers handle later starts.
    static char reported[32][1024];
    static size_t count;
    char path[1024];
    snprintf(path, sizeof path, "%s%s%s", where, *name ? "/" : "", name);
    for (size_t i = 0; i < count; i++)
        if (!strcmp(reported[i], path))
            return 1;
    if (count < sizeof reported / sizeof *reported)
        snprintf(reported[count++], sizeof *reported, "%s", path);
    log_info_printf("cleanup: %s not present", path);
    return 1;
}

static int rollback_selected(const char *name)
{
    size_t n = strlen(name);
    return !strcmp(name, "token") || !strncmp(name, "token-", 6) ||
           !strcmp(name, "prefs") || !strncmp(name, "prefs-", 6) ||
           !strcmp(name, "bt") || !strcmp(name, "remoteplay-use") || !strcmp(name, "update-bad") ||
           (n >= 15 && !strncmp(name, "remoteplay-", 11) &&
            (!strcmp(name + n - 4, ".bin") || !strcmp(name + n - 4, ".txt")));
}

static int rollback_file(int source, int target, const char *name, mode_t mode, const char *path, const char *stage_path, const char *stage_where)
{
    char temp[64], temp_path[1100];
    int in = openat(source, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (in < 0)
        return rollback_error("openat source", path);
    struct stat st;
    int ok = fstat(in, &st) == 0;
    if (!ok)
        rollback_error("fstat source", path);
    else if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        ok = rollback_error("validate regular source", path);
    }
    int out = -1;
    if (ok) {
        for (unsigned i = 0; i < 128; i++) {
            snprintf(temp, sizeof temp, ".rollback-copy-file-%u.tmp", i);
            if (!strcmp(temp, name))
                continue;
            snprintf(temp_path, sizeof temp_path, "%s/%s", stage_where, temp);
            out = openat(target, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
            if (out >= 0 || errno != EEXIST)
                break;
        }
        if (out < 0)
            ok = rollback_error("openat stage temporary file", temp_path);
    }
    char buffer[16384];
    while (ok) {
        ssize_t n = read(in, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            ok = rollback_error("read source", path);
            break;
        }
        if (!n)
            break;
        ssize_t at = 0;
        while (at < n) {
            ssize_t w = write(out, buffer + at, (size_t)(n - at));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                if (!w) errno = EIO;
                ok = rollback_error("write stage", temp_path);
                break;
            }
            at += w;
        }
    }
    if (close(in) != 0)
        ok = rollback_error("close source", path);
    if (ok && fchmod(out, mode) != 0)
        ok = rollback_error("fchmod stage", temp_path);
    if (ok && fsync(out) != 0)
        ok = rollback_error("fsync stage file", temp_path);
    if (out >= 0 && close(out) != 0)
        ok = rollback_error("close stage file", temp_path);
    if (ok && renameat(target, temp, target, name) != 0)
        ok = rollback_error("renameat stage file", stage_path);
    if (ok && fsync(target) != 0)
        ok = rollback_error("fsync stage directory", stage_where);
    if (!ok && out >= 0 && unlinkat(target, temp, 0) != 0 && !path_absent())
        rollback_error("unlinkat stage temporary file", temp_path);
    return ok;
}

static int rollback_entries(int source, int target, int all, unsigned depth, const char *where, const char *stage_where)
{
    if (depth >= 16) {
        errno = ELOOP;
        return rollback_error("copy depth", where);
    }
    int scan = openat(source, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *dir = scan >= 0 ? fdopendir(scan) : NULL;
    if (!dir) {
        rollback_error(scan < 0 ? "openat source directory" : "fdopendir source", where);
        if (scan >= 0) close(scan);
        return 0;
    }
    // Keep the staging inode and valid subdirectories. Prune stale, excluded,
    // and interrupted temporary entries before refreshing the selected files.
    int target_scan = openat(target, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *existing = target_scan >= 0 ? fdopendir(target_scan) : NULL;
    int ok = existing != NULL;
    if (!ok) {
        rollback_error(target_scan < 0 ? "openat stage directory" : "fdopendir stage", stage_where);
        if (target_scan >= 0) close(target_scan);
    }
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(existing);
        if (!entry) {
            if (errno) ok = rollback_error("readdir stage", stage_where);
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char path[1024], stage_path[1024];
        if (snprintf(path, sizeof path, "%s/%s", where, name) >= (int)sizeof path ||
            snprintf(stage_path, sizeof stage_path, "%s/%s", stage_where, name) >= (int)sizeof stage_path) {
            errno = ENAMETOOLONG;
            ok = rollback_error("prune path", stage_where);
            break;
        }
        struct stat from, to;
        int selected = all || rollback_selected(name);
        int found = selected && fstatat(source, name, &from, AT_SYMLINK_NOFOLLOW) == 0;
        if (selected && !found && !path_absent()) {
            ok = rollback_error("fstatat source while pruning", path);
            break;
        }
        if (fstatat(target, name, &to, AT_SYMLINK_NOFOLLOW) != 0) {
            ok = rollback_error("fstatat stage", stage_path);
            break;
        }
        if (!found || (from.st_mode & S_IFMT) != (to.st_mode & S_IFMT))
            ok = cleanup_tree(target, name, stage_where, 0, depth);
    }
    if (existing && closedir(existing) != 0)
        ok = rollback_error("closedir stage", stage_where);
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) ok = rollback_error("readdir source", where);
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || (!all && !rollback_selected(name))) continue;
        char path[1024], stage_path[1024];
        if (snprintf(stage_path, sizeof stage_path, "%s/%s", stage_where, name) >= (int)sizeof stage_path ||
            snprintf(path, sizeof path, "%s/%s", where, name) >= (int)sizeof path) {
            errno = ENAMETOOLONG;
            ok = rollback_error("copy path", where);
            break;
        }
        struct stat st;
        if (fstatat(source, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            ok = rollback_error("fstatat source", path);
            break;
        }
        if (S_ISDIR(st.st_mode) && (all || !strcmp(name, "bt"))) {
            if (mkdirat(target, name, 0700) != 0 && errno != EEXIST) {
                ok = rollback_error("mkdirat stage", stage_path);
                break;
            }
            int from = openat(source, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            if (from < 0) ok = rollback_error("openat source directory", path);
            int to = openat(target, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            if (to < 0) ok = rollback_error("openat stage directory", stage_path);
            if (ok) ok = rollback_entries(from, to, 1, depth + 1, path, stage_path);
            if (ok && fchmod(to, st.st_mode & 0777) != 0) ok = rollback_error("fchmod stage directory", stage_path);
            if (ok && fsync(to) != 0) ok = rollback_error("fsync stage directory", stage_path);
            if (from >= 0 && close(from) != 0) ok = rollback_error("close source directory", path);
            if (to >= 0 && close(to) != 0) ok = rollback_error("close stage directory", stage_path);
        } else if (S_ISREG(st.st_mode) && (all || strcmp(name, "bt"))) {
            mode_t mode = !all && (!strcmp(name, "token") || !strncmp(name, "token-", 6)) ? 0600 : st.st_mode & 0777;
            ok = rollback_file(source, target, name, mode, path, stage_path, stage_where);
        } else {
            errno = EINVAL;
            ok = rollback_error("validate source type", path);
        }
    }
    if (closedir(dir) != 0) ok = rollback_error("closedir source", where);
    if (ok && fsync(target) != 0) ok = rollback_error("fsync stage directory", stage_where);
    return ok;
}

// Completion files become visible only after their contents have been synced.
static int atomic_record(int root, const char *name, const char *temp, const char *text, size_t size)
{
    if (unlinkat(root, temp, 0) != 0 && !path_absent())
        return rollback_error("unlinkat record temporary file", temp);
    int fd = openat(root, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return rollback_error("openat record temporary file", temp);
    size_t at = 0;
    int ok = 1;
    while (at < size) {
        ssize_t n = write(fd, text + at, size - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (!n) errno = EIO;
            ok = rollback_error("write record", temp);
            break;
        }
        at += (size_t)n;
    }
    if (ok && fsync(fd) != 0) ok = rollback_error("fsync record", temp);
    if (close(fd) != 0) ok = rollback_error("close record", temp);
    if (ok && renameat(root, temp, root, name) != 0) ok = rollback_error("renameat record", name);
    if (ok && fsync(root) != 0) ok = rollback_error("fsync record directory", name);
    if (!ok && unlinkat(root, temp, 0) != 0 && !path_absent())
        rollback_error("unlinkat record temporary file", temp);
    return ok;
}

static int rollback_marker_present(int root)
{
    struct stat st;
    if (fstatat(root, ROLLBACK_MARKER, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISREG(st.st_mode)) return 1;
        errno = EINVAL;
        rollback_error("validate marker type", ROLLBACK_MARKER);
        return -1;
    }
    if (!path_absent()) {
        rollback_error("fstatat marker", ROLLBACK_MARKER);
        return -1;
    }
    return 0;
}

static int rollback_mark(int root)
{
    return atomic_record(root, ROLLBACK_MARKER, ".rollback-copy-marker.tmp", "", 0);
}

static int rollback_owned(int root, const struct stat *legacy)
{
    char text[128] = {0}, extra;
    int fd = openat(root, ROLLBACK_PENDING, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) {
        if (!path_absent()) rollback_error("openat receipt", ROLLBACK_PENDING);
        return 0;
    }
    struct stat st;
    int ok = fstat(fd, &st) == 0;
    if (!ok) rollback_error("fstat receipt", ROLLBACK_PENDING);
    else if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        ok = rollback_error("validate receipt type", ROLLBACK_PENDING);
    }
    ssize_t n = -1;
    if (ok) {
        do { n = read(fd, text, sizeof text - 1); } while (n < 0 && errno == EINTR);
        if (n < 0) ok = rollback_error("read receipt", ROLLBACK_PENDING);
    }
    if (close(fd) != 0) ok = rollback_error("close receipt", ROLLBACK_PENDING);
    if (!ok) return 0;
    uintmax_t device, inode;
    if (n <= 0 || sscanf(text, "%ju %ju %c", &device, &inode, &extra) != 2) {
        errno = EINVAL;
        return rollback_error("parse receipt", ROLLBACK_PENDING);
    }
    return device == (uintmax_t)legacy->st_dev && inode == (uintmax_t)legacy->st_ino;
}

static int rollback_receipt(int root, int stage)
{
    struct stat st;
    if (fstat(stage, &st) != 0)
        return rollback_error("fstat stage receipt", ROLLBACK_STAGE);
    char text[128];
    int n = snprintf(text, sizeof text, "%ju %ju\n", (uintmax_t)st.st_dev, (uintmax_t)st.st_ino);
    return atomic_record(root, ROLLBACK_PENDING, ".rollback-copy-receipt.tmp", text, (size_t)n);
}

// Staging is ours, never the live rollback directory. Make read-only copied BT
// subdirectories writable before completing an interrupted staging attempt.
static int rollback_stage_writable(int parent, const char *name, unsigned depth, const char *where)
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s/%s", where, name) >= (int)sizeof path) {
        errno = ENAMETOOLONG;
        return rollback_error("stage path", where);
    }
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
        return path_absent() ? 1 : rollback_error("fstatat stage", path);
    if (!S_ISDIR(st.st_mode))
        return 1; // A non-directory stage is rejected by the no-follow open below.
    if (depth >= 16) {
        errno = ELOOP;
        return rollback_error("stage depth", path);
    }
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return rollback_error("openat stage", path);
    if (fchmod(fd, 0700) != 0) {
        rollback_error("fchmod stage", path);
        close(fd);
        return 0;
    }
    DIR *dir = fdopendir(fd);
    if (!dir) {
        rollback_error("fdopendir stage", path);
        close(fd);
        return 0;
    }
    int ok = 1;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) ok = rollback_error("readdir stage", path);
            break;
        }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            !rollback_stage_writable(fd, entry->d_name, depth + 1, path))
            ok = 0;
    }
    if (closedir(dir) != 0) ok = rollback_error("closedir stage", path);
    return ok;
}

static int rollback_sync_parent(const char *path)
{
    char parent[512];
    if (snprintf(parent, sizeof parent, "%s", path) >= (int)sizeof parent) {
        errno = ENAMETOOLONG;
        return rollback_error("parent path", path);
    }
    char *slash = strrchr(parent, '/');
    if (!slash || slash == parent) {
        errno = EINVAL;
        return rollback_error("parent path", path);
    }
    *slash = 0;
    int fd = open(parent, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return rollback_error("open parent", parent);
    int ok = 1;
    if (fsync(fd) != 0) ok = rollback_error("fsync parent", parent);
    if (close(fd) != 0) ok = rollback_error("close parent", parent);
    return ok;
}

static int rollback_publish(const char *legacy, const char *current, int root, int replace_link)
{
    if (!rollback_stage_writable(root, ROLLBACK_STAGE, 0, current))
        return 0;
    if (mkdirat(root, ROLLBACK_STAGE, 0700) != 0 && errno != EEXIST)
        return rollback_error("mkdirat stage", ROLLBACK_STAGE);
    int stage = openat(root, ROLLBACK_STAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (stage < 0) return rollback_error("openat stage", ROLLBACK_STAGE);
    char stage_path[1024];
    if (snprintf(stage_path, sizeof stage_path, "%s/%s", current, ROLLBACK_STAGE) >= (int)sizeof stage_path) {
        errno = ENAMETOOLONG;
        rollback_error("stage path", current);
        close(stage);
        return 0;
    }
    int ok = rollback_entries(root, stage, 0, 0, current, stage_path) && rollback_receipt(root, stage);
    if (close(stage) != 0) ok = rollback_error("close stage", ROLLBACK_STAGE);
    if (!ok) return 0;
    // Do not remove the dev-build symlink until the complete snapshot is ready.
    struct stat old;
    if (lstat(legacy, &old) == 0) {
        struct stat linked, source;
        if (!replace_link || !S_ISLNK(old.st_mode)) {
            errno = EEXIST;
            return rollback_error("refuse existing legacy path", legacy);
        }
        if (stat(legacy, &linked) != 0) return rollback_error("stat legacy symlink target", legacy);
        if (fstat(root, &source) != 0) return rollback_error("fstat current", current);
        if (linked.st_dev != source.st_dev || linked.st_ino != source.st_ino) {
            errno = EINVAL;
            return rollback_error("validate legacy symlink target", legacy);
        }
        if (unlink(legacy) != 0 && !path_absent()) return rollback_error("unlink legacy symlink", legacy);
    } else if (!path_absent()) {
        return rollback_error("lstat legacy", legacy);
    }
    // Both production paths are on /data. Publish only the complete synced stage.
    if (renameat(root, ROLLBACK_STAGE, AT_FDCWD, legacy) != 0)
        return rollback_error("renameat " ROLLBACK_STAGE " to", legacy);
    if (!rollback_sync_parent(legacy)) return 0;
    if (fsync(root) != 0) return rollback_error("fsync current", current);
    if (!rollback_mark(root)) return 0;
    if (unlinkat(root, ROLLBACK_PENDING, 0) != 0 && !path_absent())
        return rollback_error("unlinkat receipt", ROLLBACK_PENDING);
    if (fsync(root) != 0) return rollback_error("fsync current after receipt removal", current);
    return 1;
}

int data_prepare(const char *legacy, const char *current)
{
    struct stat before, now;
    int result = 0;
    int have_old = lstat(legacy, &before) == 0;
    if (!have_old && !path_absent())
        return DATA_FAILED;
    if (lstat(current, &now) != 0) {
        if (!path_absent())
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
    if (root < 0) {
        rollback_error("open current", current);
        return result | DATA_COPY_FAILED;
    }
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
            if (unlinkat(root, ROLLBACK_PENDING, 0) != 0 && !path_absent()) {
                rollback_error("unlinkat receipt", ROLLBACK_PENDING);
                result |= DATA_COPY_FAILED;
            }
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
    if (close(root) != 0) {
        rollback_error("close current", current);
        result |= DATA_COPY_FAILED;
    }
    return result;
}

// Cleanup is intentionally an allowlist: never sweep private data or follow symlinks.
static int cleanup_unlink(int dir, const char *name, const char *where)
{
    if (unlinkat(dir, name, 0) == 0) {
        log_info_printf("cleanup: removed %s/%s", where, name);
        return 1;
    }
    if (path_absent())
        return cleanup_absent(where, name);
    log_info_printf("cleanup: cannot remove %s/%s (errno %d); will retry", where, name, errno);
    return 0;
}

static int cleanup_tree(int parent, const char *name, const char *where, int guards, unsigned depth)
{
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (path_absent())
            return cleanup_absent(where, name);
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
        if (child < 0 && path_absent())
            return cleanup_absent(where, name);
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
    if (path_absent())
        return cleanup_absent(where, name);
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
        if (path_absent()) return cleanup_absent(parent, name);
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
        if (path_absent())
            return cleanup_absent(current, name);
        log_info_printf("cleanup: cannot inspect %s/%s (errno %d)", current, name, errno);
        return 0;
    }
    if (!S_ISREG(st.st_mode)) {
        log_info_printf("cleanup: refusing non-regular legacy log %s/%s; will retry", current, name);
        return 0;
    }
    struct stat destination;
    if (fstatat(logs, target, &destination, AT_SYMLINK_NOFOLLOW) == 0) {
        log_info_printf("cleanup: logs/%s already exists; removing obsolete %s/%s", target, current, name);
        return cleanup_unlink(root, name, current);
    }
    if (!path_absent()) {
        log_info_printf("cleanup: cannot inspect logs/%s (errno %d); will retry", target, errno);
        return 0;
    }
    if (renameat(root, name, logs, target) != 0) {
        log_info_printf("cleanup: cannot move %s/%s (errno %d); will retry", current, name, errno);
        return 0;
    }
    log_info_printf("cleanup: kept %s/%s as logs/%s", current, name, target);
    return 1;
}

// Return an fd held until deletion finishes, -1 if absent, -2 if busy/unsure.
static int cleanup_lock(int dir, const char *name, const char *where, int create)
{
    int fd = openat(dir, name, O_RDWR | O_NONBLOCK | O_NOFOLLOW | (create ? O_CREAT : 0), 0600);
    if (fd < 0) {
        if (!create && path_absent()) {
            cleanup_absent(where, name);
            return -1;
        }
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
    return path_absent() ? 0 : -1;
}

static int cleanup_mark(int root, const char *name)
{
    char temp[128];
    snprintf(temp, sizeof temp, "%s.tmp", name);
    if (!atomic_record(root, name, temp, "", 0))
        return 0;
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
        if (path_absent())
            cleanup_absent(assets, "");
        else {
            log_info_printf("cleanup: cannot open %s (errno %d); will retry", assets, errno);
            ok = 0;
        }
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
        if (path_absent()) {
            cleanup_absent(legacy, "");
            return cleanup_mark(root, ".cleanup-v1-overlay");
        }
        log_info_printf("cleanup: cannot inspect %s (errno %d); overlay deferred", legacy, errno);
        return 0;
    }
    if (!S_ISDIR(st.st_mode) || !cleanup_new_overlay(root, assets)) {
        log_info_printf("cleanup: new overlay build not confirmed or legacy path unsafe; leaving %s", legacy);
        return 0;
    }
    int dir = open(legacy, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir < 0) {
        if (path_absent()) {
            cleanup_absent(legacy, "");
            return cleanup_mark(root, ".cleanup-v1-overlay");
        }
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
