// SPDX-License-Identifier: AGPL-3.0-or-later
// Host-only filesystem faults. Production code has no test switches.
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int data_test_missing_eperm;
unsigned data_test_missing_hits;
unsigned data_test_link_calls;
const char *data_test_fail_publish;

int __real_lstat(const char *, struct stat *);
int __real_fstatat(int, const char *, struct stat *, int);
int __real_open(const char *, int, ...);
int __real_openat(int, const char *, int, ...);
int __real_unlink(const char *);
int __real_unlinkat(int, const char *, int);
int __real_rmdir(const char *);
int __real_renameat(int, const char *, int, const char *);

static int missing(int result)
{
    if (result < 0 && errno == ENOENT && data_test_missing_eperm) {
        errno = EPERM;
        data_test_missing_hits++;
    }
    return result;
}

int __wrap_link(const char *from, const char *to)
{
    (void)from;
    (void)to;
    data_test_link_calls++;
    errno = ENOENT;
    return -1;
}

int __wrap_linkat(int from, const char *name, int to, const char *target, int flags)
{
    (void)from;
    (void)name;
    (void)to;
    (void)target;
    (void)flags;
    data_test_link_calls++;
    errno = ENOENT;
    return -1;
}

int __wrap_lstat(const char *path, struct stat *st)
{
    return missing(__real_lstat(path, st));
}

int __wrap_fstatat(int dir, const char *name, struct stat *st, int flags)
{
    return missing(__real_fstatat(dir, name, st, flags));
}

int __wrap_open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }
    return missing(__real_open(path, flags, mode));
}

int __wrap_openat(int dir, const char *path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }
    return missing(__real_openat(dir, path, flags, mode));
}

int __wrap_unlink(const char *path)
{
    return missing(__real_unlink(path));
}

int __wrap_unlinkat(int dir, const char *path, int flags)
{
    return missing(__real_unlinkat(dir, path, flags));
}

int __wrap_rmdir(const char *path)
{
    return missing(__real_rmdir(path));
}

int __wrap_renameat(int from, const char *name, int to, const char *target)
{
    if (data_test_fail_publish && !strcmp(name, ".rollback-copy-v1-stage") &&
        !strcmp(target, data_test_fail_publish)) {
        errno = EIO;
        return -1;
    }
    return __real_renameat(from, name, to, target);
}
