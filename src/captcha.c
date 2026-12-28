#include "captcha.h"

#include "browser_auth.h"
#include "log.h"
#include "status.h"
#include "tls.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define SOLVE_MS (5 * 60 * 1000)
#define CLIENT_MS 10000 // browsers open spare connections and send nothing on them
#define CLIENTS 8
#define REQUEST_MAX 32768 // a solution is 2 to 8 KB

static atomic_int offered, open_it; // a page is up; it is wanted in the PS5's browser

int captcha_open(void)
{
    if (!offered)
        return -1;
    open_it = 1;
    return 0;
}

struct client {
    int fd;
    size_t len;
    int64_t deadline;
    char buf[REQUEST_MAX + 1];
};

// %s: the line for a second or third check, the site key, the request data. The same calls as Discord's own mobile app.
static const char page_format[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\"><title>Dcord sign-in</title>"
    "<style>body{margin:0;min-height:100vh;display:flex;flex-direction:column;align-items:center;"
    "justify-content:center;gap:24px;padding:24px;box-sizing:border-box;background:#111214;color:#f2f3f5;"
    "font:18px/1.5 system-ui,sans-serif;text-align:center}h1{font-size:1.5em;margin:0}p{margin:0;max-width:46ch}"
    "p:empty{display:none}.d{color:#b5bac1;font-size:.85em}"
    "@media(min-width:1200px){body{font-size:32px}}"
    "#p{display:flex;gap:.4em}#p i{width:4em;height:.35em;border-radius:1em;background:#3f4147}"
    "#p .y{background:#5865f2}#p .n{animation:n 1s infinite alternate}@keyframes n{to{opacity:.35}}"
    "button{font:600 1.1em system-ui,sans-serif;padding:16px 40px;border:0;border-radius:14px;"
    "background:#5865f2;color:#fff}button:disabled{opacity:.5}</style>"
    "<h1>One more check</h1><p>%s</p><div id=p aria-hidden=true><i></i><i></i><i></i></div>"
    "<p id=m role=status>Step 1 of 3: Loading the check…</p>"
    "<p id=k class=d>Keep this window open until the check is done.</p>"
    "<button id=b hidden>Try again</button><div id=w></div><script>"
    "function $(i){return document.getElementById(i)}var id,b=$('b'),step=0;"
    "function at(n){step=n;[].forEach.call($('p').children,function(e,i){e.className=i<n-1?'y':i==n-1?'y n':''});"
    "$('k').hidden=n<1||n>3}"
    "function say(t,again){$('m').textContent=t;b.hidden=b.disabled=!again}"
    "function solved(t){at(3);say('Step 3 of 3: Sending the result to Dcord…');fetch(location.pathname,{method:'POST',"
    "headers:{'Content-Type':'text/plain'},body:t}).then(function(r){if(!r.ok)throw 0;at(4);"
    "say('Done. If this window stays open, close it and go back to Dcord on your PS5.')}).catch(function(){at(0);step=4;"
    "say('This check has ended. Look for a new code on your PS5.')})}"
    "function failed(){at(2);say(\"Couldn't finish the check. Try again.\",true)}"
    "function puzzle(){say('Step 2 of 3: Solve the puzzle.')}"
    "function ready(){id=hcaptcha.render('w',{sitekey:'%s',size:'invisible',theme:'dark',callback:solved,"
    "'open-callback':puzzle,'error-callback':failed,'close-callback':failed,'chalexpired-callback':failed,"
    "'expired-callback':function(){step<3&&failed()}});go()}"
    "function go(){at(2);say('Step 2 of 3: hCaptcha is checking. Wait unless a puzzle appears.');"
    "var d='%s';hcaptcha.execute(id,d?{rqdata:d}:undefined)}b.onclick=go;at(1)"
    "</script><script src=\"https://hcaptcha.com/1/api.js?render=explicit&onload=ready\" async defer"
    " onerror=\"at(0);say(&quot;Couldn't load the check. Reload this page.&quot;)\"></script></html>";

int captcha_safe(const char *s)
{
    for (; *s; s++)
        if (*s <= ' ' || *s > '~' || strchr("\"'<\\", *s))
            return 0;
    return 1;
}

static int nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

// The address other devices on the network reach us at. Connecting a UDP socket sends nothing.
static int lan_address(char out[INET_ADDRSTRLEN])
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(53)};
    a.sin_addr.s_addr = htonl(0x01010101);
    socklen_t len = sizeof a;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int ok = fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0 &&
             getsockname(fd, (struct sockaddr *)&a, &len) == 0 && a.sin_addr.s_addr != 0 &&
             inet_ntop(AF_INET, &a.sin_addr, out, INET_ADDRSTRLEN);
    if (fd >= 0)
        close(fd);
    return ok ? 0 : -1;
}

static int listen_any(int *port)
{
    struct sockaddr_in a = {.sin_family = AF_INET}; // port 0: any free one
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    socklen_t len = sizeof a;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, CLIENTS) != 0 || nonblocking(fd) != 0 ||
        getsockname(fd, (struct sockaddr *)&a, &len) != 0) {
        close(fd);
        return -1;
    }
    *port = ntohs(a.sin_port);
    return fd;
}

static void drop(struct client *c)
{
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

static void answer(struct client *c, const char *status, const char *type, const char *body)
{
    char head[512];
    size_t len = strlen(body);
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nReferrer-Policy: origin\r\nX-Frame-Options: DENY\r\n"
                     "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                     status, type, len);
    const char *part[] = {head, body};
    size_t left[] = {(size_t)n, len};
    for (int i = 0; i < 2; i++)
        while (left[i]) {
            ssize_t w = send(c->fd, part[i], left[i], MSG_NOSIGNAL);
            struct pollfd p = {.fd = c->fd, .events = POLLOUT};
            if (w < 0 && errno != EINTR && (errno != EAGAIN || poll(&p, 1, 1000) <= 0))
                goto done;
            if (w > 0) {
                part[i] += w;
                left[i] -= (size_t)w;
            }
        }
    shutdown(c->fd, SHUT_WR);
done:
    drop(c);
}

// The body once the whole request is in c->buf, NULL while more is to come. *bad: refuse it.
static char *whole_request(struct client *c, int *bad)
{
    char *end = strstr(c->buf, "\r\n\r\n");
    if (!end) {
        *bad = c->len == REQUEST_MAX;
        return NULL;
    }
    size_t want = 0, head = (size_t)(end + 4 - c->buf);
    for (char *line = strstr(c->buf, "\r\n"); line < end; line = strstr(line + 2, "\r\n"))
        if (strncasecmp(line + 2, "Content-Length:", 15) == 0)
            want = strtoul(line + 17, NULL, 10);
    if (want > REQUEST_MAX - head) {
        *bad = 1;
        return NULL;
    }
    return c->len - head >= want ? end + 4 : NULL;
}

// Reads what came. The solution when this request brought it.
static char *serve(struct client *c, const char *path, const char *page)
{
    ssize_t r = recv(c->fd, c->buf + c->len, REQUEST_MAX - c->len, 0);
    if (r <= 0) {
        if (r == 0 || (errno != EAGAIN && errno != EINTR))
            drop(c);
        return NULL;
    }
    c->len += (size_t)r;
    c->buf[c->len] = 0;
    int bad = 0;
    char *body = whole_request(c, &bad);
    if (bad)
        answer(c, "400 Bad Request", "text/plain", "bad request");
    if (!body)
        return NULL;
    const int get = strncmp(c->buf, "GET ", 4) == 0, post = strncmp(c->buf, "POST ", 5) == 0;
    const char *target = c->buf + (get ? 4 : 5);
    const size_t n = strlen(path);
    char *solution = NULL;
    if ((!get && !post) || strncmp(target, path, n) != 0 || target[n] != ' ')
        answer(c, "404 Not Found", "text/plain", "not found");
    else if (get)
        answer(c, "200 OK", "text/html", page);
    else if (!*body || !captcha_safe(body))
        answer(c, "400 Bad Request", "text/plain", "bad request");
    else {
        solution = strdup(body);
        answer(c, "200 OK", "text/plain", "ok");
    }
    return solution;
}

char *captcha_solve(const char *sitekey, const char *rqdata, int32_t user, int round,
                    int (*stop)(void *ctx), void *ctx)
{
    unsigned char random[16];
    char path[2 + 2 * sizeof random] = "/", ip[INET_ADDRSTRLEN], url[96], again[80] = "", page[8192];
    if (!captcha_safe(sitekey) || !captcha_safe(rqdata) || lan_address(ip) != 0 ||
        tls_random(NULL, random, sizeof random) != 0)
        return NULL;
    for (size_t i = 0; i < sizeof random; i++)
        snprintf(path + 1 + 2 * i, 3, "%02x", random[i]);
    if (round > 1)
        snprintf(again, sizeof again, "Discord didn't accept your answer. Check %d of up to 3.", round);
    int n = snprintf(page, sizeof page, page_format, again, sitekey, rqdata);
    if (n < 0 || (size_t)n >= sizeof page)
        return NULL;
    int port, listener = listen_any(&port);
    struct client *clients = listener >= 0 ? calloc(CLIENTS, sizeof *clients) : NULL;
    if (!clients) {
        if (listener >= 0)
            close(listener);
        return NULL;
    }
    for (int i = 0; i < CLIENTS; i++)
        clients[i].fd = -1;
    // The address holds the secret path: never logged. The console's own browser uses it too:
    // hCaptcha does not support 127.0.0.1.
    snprintf(url, sizeof url, "http://%s:%d%s", ip, port, path);
    open_it = 0;
    offered = 1;
    status_captcha(url);
    status_state("login");
    LOG("captcha: Discord asked for one, shown to the person signing in");

    char *solution = NULL;
    const int64_t deadline = tls_now_ms() + SOLVE_MS;
    while (!solution && tls_now_ms() < deadline && !stop(ctx)) {
        if (atomic_exchange(&open_it, 0) && browser_auth_open(url, user) != 0)
            status_note("Couldn't open the browser. Scan the code with your phone's camera.");
        struct pollfd p[CLIENTS + 1] = {{.fd = listener, .events = POLLIN}};
        for (int i = 0; i < CLIENTS; i++) {
            if (clients[i].fd >= 0 && tls_now_ms() >= clients[i].deadline)
                drop(&clients[i]);
            p[i + 1] = (struct pollfd){.fd = clients[i].fd, .events = POLLIN}; // -1 is skipped
        }
        if (poll(p, CLIENTS + 1, 250) <= 0)
            continue;
        for (int i = 0; i < CLIENTS && !solution; i++)
            if (clients[i].fd >= 0 && p[i + 1].revents)
                solution = serve(&clients[i], path, page);
        if (!p[0].revents)
            continue;
        int fd = accept(listener, NULL, NULL);
        if (fd < 0)
            continue;
        struct client *slot = NULL; // a free one, or the one that has waited longest
        for (int i = 0; i < CLIENTS; i++)
            if (!slot || (slot->fd >= 0 && (clients[i].fd < 0 || clients[i].deadline < slot->deadline)))
                slot = &clients[i];
        drop(slot);
        slot->fd = fd;
        slot->len = 0;
        slot->deadline = tls_now_ms() + CLIENT_MS;
        if (nonblocking(fd) != 0)
            drop(slot);
    }
    for (int i = 0; i < CLIENTS; i++)
        drop(&clients[i]);
    free(clients);
    close(listener);
    offered = 0;
    status_qr(NULL);
    LOG("captcha: %s", solution ? "answered" : "closed without an answer");
    return solution;
}
