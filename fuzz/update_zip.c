// SPDX-License-Identifier: AGPL-3.0-or-later
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Only the updater's filesystem boundary is replaced. Central/local directory,
// path, compression, CRC, size and duplicate-entry checks remain production code.
// No path supplied by a fuzzer reaches the filesystem, even on parser failure.
static const uint8_t *archive_data;
static size_t archive_size;
static char *opened[4096];
static size_t opened_count;
static volatile uint8_t consumed;

static FILE *memory_fopen(const char *path, const char *mode)
{
    assert(!strcmp(path, "archive") && !strcmp(mode, "rb"));
    return fmemopen((void *)archive_data, archive_size, "rb");
}
static int memory_mkdir(const char *path, mode_t mode)
{
    (void)path; (void)mode;
    return 0;
}
static int memory_open(const char *path, int flags, ...)
{
    assert(flags == (O_WRONLY | O_CREAT | O_EXCL));
    for (size_t i = 0; i < opened_count; ++i)
        if (!strcmp(path, opened[i])) { errno = EEXIST; return -1; }
    assert(opened_count < 4096);
    opened[opened_count] = strdup(path);
    if (!opened[opened_count]) abort();
    ++opened_count;
    return 123;
}
static ssize_t memory_write(int fd, const void *data, size_t n)
{
    assert(fd == 123);
    const uint8_t *p = data;
    for (size_t i = 0; i < n; ++i) consumed ^= p[i];
    return (ssize_t)n;
}
static int memory_sync_close(int fd)
{
    assert(fd == 123);
    return 0;
}
#define fopen memory_fopen
#define mkdir memory_mkdir
#define open memory_open
#define write memory_write
#define fsync memory_sync_close
#define close memory_sync_close
#include "../src/update_verify.c"
#undef fopen
#undef mkdir
#undef open
#undef write
#undef fsync
#undef close

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    archive_data = data;
    archive_size = size;
    opened_count = 0;
    consumed = 0;
    char why[128];
    (void)update_unzip("archive", "output", 1u << 20, NULL, why, sizeof why);
    for (size_t i = 0; i < opened_count; ++i) free(opened[i]);
    opened_count = 0;
    return 0;
}
