// SPDX-License-Identifier: AGPL-3.0-or-later
// Read the same bounded, validated profile set as the capture helper.
#pragma once
#include "capture_layout_def.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static inline cap_layout_profile *capture_layouts_read(const char *path, uint32_t *count)
{
    *count = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > CAP_LAYOUT_FILE_MAX_BYTES) {
        close(fd);
        return NULL;
    }
    size_t len = (size_t)st.st_size;
    uint8_t *buf = malloc(len);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    close(fd);
    cap_layout_profile *profiles = calloc(CAP_LAYOUTS_MAX_PROFILES, sizeof *profiles);
    if (!profiles || got != len ||
        cap_layout_unpack_file(buf, len, profiles, CAP_LAYOUTS_MAX_PROFILES, count) != 0) {
        free(profiles);
        profiles = NULL;
    }
    free(buf);
    return profiles;
}
