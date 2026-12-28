// SPDX-License-Identifier: AGPL-3.0-or-later
// An imitated provider block, for tests only: include it in front of src/tls.c.
// The system's lookup gives a false address for Discord's names, and a packet that shows such a name cuts the
// connection, as measured at Turkish providers.
#pragma once
#include <errno.h>
#include <netdb.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

#include "../src/log.h"

#ifndef BLOCK_ADDRESS
#define BLOCK_ADDRESS "192.0.2.1" // answers nobody
#endif

static int block_dns = 1, block_names = 1;
static _Atomic int block_cuts, block_lookups;

static int block_has_name(const void *buf, size_t len)
{
    const char *p = buf;
    for (size_t i = 0; i + 7 <= len; i++)
        if (memcmp(p + i, "discord", 7) == 0)
            return 1;
    return 0;
}

static ssize_t block_send(int fd, const void *buf, size_t len, int flags)
{
    if (block_names && block_has_name(buf, len)) {
        block_cuts++;
        LOG("test block: name seen, connection cut");
        shutdown(fd, SHUT_RDWR);
        errno = ECONNRESET;
        return -1;
    }
    return send(fd, buf, len, flags);
}

static int block_getaddrinfo(const char *host, const char *port, const struct addrinfo *hints, struct addrinfo **list)
{
    if (block_dns && block_has_name(host, strlen(host))) {
        block_lookups++;
        LOG("test block: false address given");
        host = BLOCK_ADDRESS;
    }
    return getaddrinfo(host, port, hints, list);
}

#define send block_send
#define getaddrinfo block_getaddrinfo
#define sceNetResolverStartNtoaMultipleRecords block_ntoa // blocked_tls.c
