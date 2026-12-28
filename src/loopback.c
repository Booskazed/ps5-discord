#include "loopback.h"

#include "browser_storage.h"
#include "log.h"
#include "props.h"
#include "tls.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CLIENT_MS 10000 // browsers open spare connections and send nothing on them
#define CLIENTS 8
#define FIRST_PORT 6463 // the ports Discord's page may be sent to; it takes the first when it was told none
#define LAST_PORT 6472
#define REQUEST_MAX (LOOPBACK_TARGET_MAX + 8192) // and the browser's headers

struct client {
    int fd;
    size_t len;
    int64_t deadline;
    char buf[REQUEST_MAX + 1];
};

static int nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int listen_on(int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    if (fd < 0)
        return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on); // the last attempt's connections may linger
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, CLIENTS) != 0 || nonblocking(fd) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void drop(struct client *c)
{
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    storage_wipe(c->buf, c->len); // what came is a secret
    c->len = 0;
}

static void answer(struct client *c, const char *status, const char *type, const char *body)
{
    char head[1024];
    size_t len = strlen(body);
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\n"
                     "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                     status, type, len);
    const char *part[] = {head, body};
    size_t left[] = {(size_t)n, len};
    const int64_t deadline = tls_now_ms() + 2000; // a browser that stops reading holds up the rest
    for (int i = 0; i < 2; i++)
        while (left[i]) {
            ssize_t w = send(c->fd, part[i], left[i], MSG_NOSIGNAL);
            if (w > 0) {
                part[i] += w;
                left[i] -= (size_t)w;
                continue;
            }
            struct pollfd p = {.fd = c->fd, .events = POLLOUT};
            const int64_t wait = deadline - tls_now_ms();
            if (w == 0 || wait <= 0 || (errno != EINTR && (errno != EAGAIN || poll(&p, 1, (int)wait) <= 0)))
                goto done;
        }
    shutdown(c->fd, SHUT_WR);
done:
    storage_wipe(head, sizeof head); // it may hold the next key
    drop(c);
}

// Reads what came. 1 when take() took it.
static int serve(struct client *c, const char *(*take)(const char *target, void *ctx), const char *done, void *ctx)
{
    ssize_t r = recv(c->fd, c->buf + c->len, REQUEST_MAX - c->len, 0);
    if (r <= 0) {
        if (r == 0 || (errno != EAGAIN && errno != EINTR))
            drop(c);
        return 0;
    }
    c->len += (size_t)r;
    c->buf[c->len] = 0;
    if (!strstr(c->buf, "\r\n\r\n")) {
        if (c->len == REQUEST_MAX || strlen(c->buf) != c->len) // too long, or a NUL
            answer(c, "400 Bad Request", "text/plain", "bad request");
        return 0;
    }
    char *end = strncmp(c->buf, "GET /rpc?", 9) == 0 ? strpbrk(c->buf + 4, " \r\n") : NULL;
    if (!end || *end != ' ') {
        answer(c, "404 Not Found", "text/plain", "not found");
        return 0;
    }
    if (end - (c->buf + 4) > LOOPBACK_TARGET_MAX) {
        answer(c, "400 Bad Request", "text/plain", "bad request");
        return 0;
    }
    const char *agent = strcasestr(end, "\r\nUser-Agent: "); // Discord knows this browser by it
    if (agent) {
        agent += strlen("\r\nUser-Agent: ");
        props_browser_said(agent, strcspn(agent, "\r\n"));
    }
    *end = 0;
    const char *why = take(c->buf + 4, ctx);
    *end = ' '; // drop() wipes all of it
    if (why && strncmp(why, "https://", 8) == 0) {
        char to[512];
        snprintf(to, sizeof to, "302 Found\r\nLocation: %s", why);
        answer(c, to, "text/plain", "");
        storage_wipe(to, sizeof to);
    } else if (why)
        answer(c, "400 Bad Request", "text/plain", why);
    else
        answer(c, "200 OK", "text/html", done);
    return !why;
}

int loopback_wait(void (*ready)(int port, void *ctx), const char *(*take)(const char *target, void *ctx), const char *done,
                  int (*stop)(void *ctx), void *ctx)
{
    int port = FIRST_PORT, listener = -1;
    while ((listener = listen_on(port)) < 0 && port < LAST_PORT)
        port++;
    struct client *clients = listener >= 0 ? calloc(CLIENTS, sizeof *clients) : NULL;
    if (!clients) {
        LOG("loopback: could not listen (%d)", errno);
        if (listener >= 0)
            close(listener);
        return -2;
    }
    for (int i = 0; i < CLIENTS; i++)
        clients[i].fd = -1;
    ready(port, ctx);

    int taken = 0;
    while (!taken && !stop(ctx)) {
        struct pollfd p[CLIENTS + 1] = {{.fd = listener, .events = POLLIN}};
        for (int i = 0; i < CLIENTS; i++) {
            if (clients[i].fd >= 0 && tls_now_ms() >= clients[i].deadline)
                drop(&clients[i]);
            p[i + 1] = (struct pollfd){.fd = clients[i].fd, .events = POLLIN}; // -1 is skipped
        }
        if (poll(p, CLIENTS + 1, 250) <= 0)
            continue;
        for (int i = 0; i < CLIENTS && !taken; i++)
            if (clients[i].fd >= 0 && p[i + 1].revents)
                taken = serve(&clients[i], take, done, ctx);
        int fd = p[0].revents ? accept(listener, NULL, NULL) : -1;
        if (fd < 0)
            continue;
        struct client *slot = NULL; // a free one, or the one that has waited longest
        for (int i = 0; i < CLIENTS; i++)
            if (!slot || (slot->fd >= 0 && (clients[i].fd < 0 || clients[i].deadline < slot->deadline)))
                slot = &clients[i];
        drop(slot);
        slot->fd = fd;
        slot->deadline = tls_now_ms() + CLIENT_MS;
        if (nonblocking(fd) != 0)
            drop(slot);
    }
    for (int i = 0; i < CLIENTS; i++)
        drop(&clients[i]);
    free(clients);
    close(listener);
    return taken ? 0 : -1;
}
