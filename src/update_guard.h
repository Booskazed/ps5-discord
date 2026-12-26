// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

// The app root itself is stable across swaps; no replaceable lock file or *at calls.
static inline int update_guard_open(const char *root, int operation)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    if (fd >= 0 && flock(fd, operation) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}
