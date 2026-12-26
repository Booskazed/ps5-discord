// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef PCM_CLIENTS_H
#define PCM_CLIENTS_H
#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

/* Guarded by the voice engine mutex. Both roles authenticate before admission.
 * Connections and byte alignment survive independent input/output selections.
 */
typedef struct {
    int fd;
    unsigned mic_phase, playback_phase;
    int mic_stale;
} pcm_client;
typedef struct {
    pcm_client app, controller;
} pcm_clients;
#define PCM_CLIENT_INIT {-1, 0, 0, 0}
#define PCM_CLIENTS_INIT {PCM_CLIENT_INIT, PCM_CLIENT_INIT}

static inline pcm_client *pcm_clients_socket(pcm_clients *c, int usb)
{
    return usb ? &c->controller : &c->app;
}

static inline void pcm_clients_sent(pcm_client *c, size_t bytes)
{
    c->playback_phase = (c->playback_phase + (unsigned)(bytes & 3u)) & 3u;
}

/* Complete the partially delivered stereo frame before sending fresh playback. */
static inline size_t pcm_clients_playback_padding(const pcm_client *c)
{
    return (4u - c->playback_phase) & 3u;
}

static inline void pcm_clients_drop(pcm_clients *c, int usb)
{
    pcm_client *socket = pcm_clients_socket(c, usb);
    if (socket->fd >= 0)
        close(socket->fd);
    *socket = (pcm_client)PCM_CLIENT_INIT;
}

/* Returns bytes drained so callers can observe liveness even while unselected. */
static inline size_t pcm_clients_discard(pcm_client *c)
{
    char bytes[4096];
    size_t drained = 0;
    for (int budget = 0; c->fd >= 0 && budget < 256; ++budget) {
        ssize_t n = recv(c->fd, bytes, sizeof bytes, MSG_DONTWAIT);
        if (n > 0) {
            drained += (size_t)n;
            c->mic_phase ^= (unsigned)(n & 1);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            close(c->fd);
            *c = (pcm_client)PCM_CLIENT_INIT;
        }
        return drained;
    }
    /* A live sender exhausted the 1 MiB drain budget. Reconnect rather than
     * select a socket that still contains stale mic audio. */
    if (c->fd >= 0) {
        close(c->fd);
        *c = (pcm_client)PCM_CLIENT_INIT;
    }
    return drained;
}

/* 1: admitted/replaced, -1: controller busy (caller retains fd). */
static inline int pcm_clients_take(pcm_clients *c, int fd, int usb)
{
    pcm_client *socket = pcm_clients_socket(c, usb);
    if (usb && socket->fd >= 0)
        return -1;
    pcm_clients_drop(c, usb);
    socket->fd = fd;
    return 1;
}
#endif
