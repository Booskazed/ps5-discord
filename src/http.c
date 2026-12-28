#include "http.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "log.h"
#include "props.h"
#include "tls.h"

#define API_HOST "discord.com"
#define API_BASE "/api/v9"
#define HTTP_MAX_REPLY (16 << 20)

// Overall monotonic transaction deadlines so slow trickling peers cannot hold
// worker threads indefinitely under per-I/O timeouts. Large downloads renew an
// idle deadline on progress, with a separate absolute cap.
static int http_exchange_timeout_ms = 30000;
static int http_download_small_timeout_ms = 60000;
static int http_download_idle_timeout_ms = 60000;
static int http_download_large_timeout_ms = 2 * 60 * 60 * 1000;

// The Content-Length of the reply whose head ends at end, or -1 without one. The end of the
// connection alone does not say that all of it came (GitHub's list ended after 78 of 88 KB).
// IN_CHUNKS: only get_once reads those, for exchange() such a reply is never whole.
// LLONG_MAX: never whole, a length or a coding nobody here can read.
#define IN_CHUNKS -2
static long long promised(const char *head, const char *end)
{
    long long length = -1;
    for (const char *p = strstr(head, "\r\n"); p && p + 4 < end; p = strstr(p, "\r\n")) {
        p += 2;
        if (strncasecmp(p, "Transfer-Encoding:", 18) == 0) {
            p += 18 + strspn(p + 18, " \t");
            return strncasecmp(p, "chunked", 7) == 0 && p[7 + strspn(p + 7, " \t")] == '\r' ? IN_CHUNKS : LLONG_MAX;
        }
        if (strncasecmp(p, "Content-Length:", 15) == 0) {
            char *stop;
            const long long n = strtoll(p + 15, &stop, 10);
            if (stop > p + 15 && n >= 0)
                length = n;
        }
    }
    return length;
}

typedef struct {
    unsigned long long left; // of the chunk being read
    char line[64];           // the size line, which may come in pieces
    size_t used;
    int after, done;         // after: the empty line behind a chunk comes next. done: the last chunk came
} chunk_state;

// Takes the chunk framing out of buf, in place. The number of body bytes left in it, or -1 when
// the framing is broken.
static long unchunk(chunk_state *c, char *buf, size_t len)
{
    size_t out = 0;
    for (size_t i = 0; i < len && !c->done;) {
        if (c->left) {
            const size_t take = len - i < c->left ? len - i : (size_t)c->left;
            memmove(buf + out, buf + i, take);
            out += take;
            i += take;
            c->after = !(c->left -= take);
            continue;
        }
        const char ch = buf[i++];
        if (ch != '\n') {
            if (c->used == sizeof c->line - 1)
                return -1;
            c->line[c->used++] = ch;
            continue;
        }
        if (c->used && c->line[c->used - 1] == '\r')
            c->used--;
        c->line[c->used] = 0;
        const size_t digits = strspn(c->line, "0123456789abcdefABCDEF");
        const size_t end = digits + strspn(c->line + digits, " \t"); // of the size; an extension may follow
        if (c->after ? c->used != 0 : !digits || digits > 15 || (end != c->used && c->line[end] != ';'))
            return -1;
        if (!c->after)
            c->done = !(c->left = strtoull(c->line, NULL, 16));
        c->after = 0;
        c->used = 0;
    }
    return (long)out;
}

// Sends head (and body) over a fresh TLS connection to host and reads the
// whole reply (HTTP/1.0: no chunking, ends at close). *cut: 1 when it ended early.
static http_response exchange_once(const char *host, const char *head, size_t head_len, const char *body,
                                   int *cut)
{
    http_response res = {.status = -1};
    const int64_t deadline = tls_now_ms() + http_exchange_timeout_ms;
    tls_conn c;
    if (tls_connect_deadline(&c, host, "443", deadline) != 0) {
        tls_close(&c);
        return res;
    }
    if (tls_write_all(&c, head, head_len) != 0 || (body && tls_write_all(&c, body, strlen(body)) != 0)) {
        tls_close(&c);
        return res;
    }

    size_t len = 0, cap = 16384;
    char *buf = malloc(cap);
    int failed = 0;
    for (int r; buf; len += (size_t)r) {
        if (tls_now_ms() >= deadline) {
            failed = 1;
            break;
        }
        if (cap - len < 4096) {
            char *p = cap < HTTP_MAX_REPLY ? realloc(buf, cap *= 2) : NULL; // no reply grows the core without end
            if (!p) {
                LOG("http: reply from %s over %d MiB or out of memory", host, HTTP_MAX_REPLY >> 20);
                free(buf);
                buf = NULL;
                break;
            }
            buf = p;
        }
        r = tls_read(&c, buf + len, cap - len - 1);
        if (r < 0) {
            failed = 1;
            break;
        }
        if (r == 0)
            break;
    }
    tls_close(&c);
    if (!buf || failed) {
        free(buf);
        return res;
    }
    buf[len] = 0;
    const char *end = strstr(buf, "\r\n\r\n");
    long long whole = end ? promised(buf, end + 4) : -1;
    if (whole == IN_CHUNKS)
        whole = LLONG_MAX;
    res = http_parse_reply(buf, len);
    if (res.status < 0)
        LOG("http: bad response from %s", host);
    else if (whole >= 0 && res.status != 204 && res.status != 304) { // those two have no body
        if ((unsigned long long)whole < res.body_len)
            res.body[res.body_len = (size_t)whole] = 0;
        *cut = res.body_len < (unsigned long long)whole;
        if (*cut)
            LOG("http: reply from %s cut off, %zu of %lld bytes", host, res.body_len, whole);
    }
    return res;
}

// A GET whose reply was cut off is asked once more. Anything else may have done its work at
// Discord already (a message sent twice would be worse), so its status stands.
static http_response exchange(const char *host, const char *head, size_t head_len, const char *body)
{
    const int get = strncmp(head, "GET ", 4) == 0;
    int cut = 0;
    http_response res = exchange_once(host, head, head_len, body, &cut);
    for (int again = 1; get && cut; again--) {
        free(res.body);
        res = (http_response){.status = -1};
        if (!again)
            break;
        cut = 0;
        res = exchange_once(host, head, head_len, body, &cut);
    }
    return res;
}

http_response http_parse_reply(char *buf, size_t len)
{
    http_response res = {.status = -1};
    char *start = strstr(buf, "\r\n\r\n");
    if (sscanf(buf, "HTTP/%*s %d", &res.status) != 1 || !start) {
        free(buf);
        res.status = -1;
        return res;
    }
    start += 4;
    res.body_len = len - (size_t)(start - buf);
    memmove(buf, start, res.body_len + 1);
    res.body = buf;
    return res;
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    char *props = props_header();
    char auth[300] = "";
    if (token)
        snprintf(auth, sizeof auth, "Authorization: %s\r\n", token);
    // ponytail: HTTP/1.0 so the reply is never chunked and ends at close; keep-alive when REST grows.
    char head[2048], body_headers[96] = "";
    if (json)
        snprintf(body_headers, sizeof body_headers,
                 "Content-Type: application/json\r\nContent-Length: %zu\r\n", strlen(json));
    else if (strcmp(method, "GET") != 0) // PUT/DELETE without a body still need a length
        snprintf(body_headers, sizeof body_headers, "Content-Length: 0\r\n");
    int n = snprintf(head, sizeof head,
                     "%s %s%s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\n%s"
                     "Origin: https://discord.com\r\nX-Discord-Locale: en-US\r\n"
                     "X-Super-Properties: %s\r\n%s\r\n",
                     method, API_BASE, path, API_HOST, USER_AGENT, body_headers, props ? props : "", auth);
    free(props);
    if (n <= 0 || (size_t)n >= sizeof head)
        return (http_response){.status = -1};
    return exchange(API_HOST, head, (size_t)n, json);
}

http_response http_get(const char *host, const char *path)
{
    char head[2048];
    int n = snprintf(head, sizeof head, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\n\r\n", path, host,
                     USER_AGENT);
    if (n <= 0 || (size_t)n >= sizeof head)
        return (http_response){.status = -1};
    return exchange(host, head, (size_t)n, NULL);
}

int http_split_url(const char *url, char host[256], char path[3072])
{
    if (strncmp(url, "https://", 8) != 0)
        return -1;
    const char *h = url + 8, *slash = strchr(h, '/');
    size_t n = slash ? (size_t)(slash - h) : strlen(h);
    if (n == 0 || n >= 256 || strcspn(h, ":@?#") < n || strlen(slash ? slash : "/") >= 3072)
        return -1;
    memcpy(host, h, n);
    host[n] = 0;
    snprintf(path, 3072, "%s", slash ? slash : "/");
    return 0;
}

// One GET: the head is read into buf, then the body goes to sink. 3xx: Location in loc.
static int get_once(const char *host, const char *path, unsigned long long limit, http_sink sink, void *user,
                    char *loc, size_t loc_cap, int64_t deadline, int idle_ms)
{
    if (tls_now_ms() >= deadline)
        return -1;
    char head[4096]; // GitHub's redirect carries a signed query of about 1 KB
    // GitHub packs an archive while it sends it, without a length, and cuts the end off for HTTP/1.0
    // (12 of 12 tries, none with 1.1). The other hosts tell the length and stay as they were.
    const char *version = strcmp(host, "codeload.github.com") == 0 ? "1.1\r\nConnection: close" : "1.0";
    int n = snprintf(head, sizeof head,
                     "GET %s HTTP/%s\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n\r\n", path,
                     version, host, USER_AGENT);
    if (n <= 0 || (size_t)n >= sizeof head)
        return -1;
    int64_t read_deadline = deadline;
    if (idle_ms && tls_now_ms() + idle_ms < read_deadline)
        read_deadline = tls_now_ms() + idle_ms;
    tls_conn c;
    if (tls_connect_deadline(&c, host, "443", read_deadline) != 0 || tls_write_all(&c, head, (size_t)n) != 0) {
        tls_close(&c);
        return -1;
    }
    char buf[16384];
    size_t len = 0;
    char *end = NULL;
    int status = -1;
    unsigned long long got = 0;
    long long whole = -1;
    int chunked = 0;
    chunk_state chunks = {0};
    const char *failed = NULL; // the step, for the log
    int said = -1;             // the server's status, for the log
    const int64_t began = tls_now_ms();
    for (;;) {
        if (tls_now_ms() >= deadline) {
            failed = "time limit", status = -1;
            break;
        }
        int r = tls_read(&c, buf + len, sizeof buf - 1 - len);
        if (r < 0) {
            failed = c.timed_out ? "time limit" : "read", status = -1;
            break;
        }
        if (r == 0)
            break;
        if (idle_ms) {
            read_deadline = tls_now_ms() + idle_ms;
            if (read_deadline > deadline) read_deadline = deadline;
            tls_set_deadline(&c, read_deadline);
        }
        len += (size_t)r;
        buf[len] = 0;
        if (!end) {
            if (!(end = strstr(buf, "\r\n\r\n"))) {
                if (len == sizeof buf - 1) {
                    failed = "head too long";
                    break; // a head this long is no reply of ours
                }
                continue;
            }
            end += 4;
            if (sscanf(buf, "HTTP/%*s %d", &status) != 1) {
                failed = "no status";
                break;
            }
            said = status;
            if (status >= 300 && status < 400) {
                const char *l = strstr(buf, "\r\nLocation: ");
                if (!l)
                    l = strstr(buf, "\r\nlocation: ");
                size_t ln = l ? strcspn(l + 12, "\r\n") : 0;
                if (!l || ln >= loc_cap)
                    failed = "redirect", status = -1;
                else
                    snprintf(loc, loc_cap, "%.*s", (int)ln, l + 12);
                break;
            }
            if (status != 200) {
                failed = "status";
                break;
            }
            whole = promised(buf, end);
            if ((chunked = whole == IN_CHUNKS))
                whole = -1;
            size_t body = len - (size_t)(end - buf);
            memmove(buf, end, body);
            len = body;
        }
        if (chunked) {
            const long body = unchunk(&chunks, buf, len);
            if (body < 0) {
                failed = "chunks", status = -1;
                break;
            }
            len = (size_t)body;
        }
        if (whole >= 0 && len > (unsigned long long)whole - got)
            len = (size_t)((unsigned long long)whole - got);
        if ((got += len) > limit || (len && !sink(user, buf, len))) {
            if (got > limit) // a sink may stop on purpose
                failed = "size limit";
            status = -1;
            break;
        }
        len = 0;
        if (chunks.done || (whole >= 0 && got == (unsigned long long)whole))
            break;
    }
    tls_close(&c);
    if (!end && !failed)
        failed = "no reply";
    if (failed)
        LOG("http: download from %s failed: %s (status %d, %llu of %lld bytes, %lld ms)", host, failed, said, got,
            whole, // -1: not told
            (long long)(tls_now_ms() - began));
    if (end && status == 200 && (chunked ? !chunks.done : whole >= 0 && got < (unsigned long long)whole)) {
        LOG("http: download from %s cut off, %llu of %lld bytes", host, got, whole);
        return HTTP_CUT;
    }
    return end ? status : -1;
}

int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink,
                 void *user)
{
    const int64_t deadline = tls_now_ms() +
                             (limit <= (2u << 20) ? http_download_small_timeout_ms : http_download_large_timeout_ms);
    char host[256] = "", path[3072], loc[3072];
    snprintf(loc, sizeof loc, "%s", url);
    for (int hops = 0; hops < 4; hops++) {
        if (tls_now_ms() >= deadline)
            return -1;
        if (http_split_url(loc, host, path) != 0 || !allowed(host)) {
            LOG("http: refused %s", host);
            return -1;
        }
        int status = get_once(host, path, limit, sink, user, loc, sizeof loc, deadline,
                              limit <= (2u << 20) ? 0 : http_download_idle_timeout_ms);
        if (status < 300 || status >= 400)
            return status;
    }
    return -1;
}
