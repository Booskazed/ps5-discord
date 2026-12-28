#include "http.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <strings.h>
#include <time.h>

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

static _Atomic int64_t signed_in_at; // 0: the saved sign-in
static atomic_uint sign_in_run;       // counts them: a late answer belongs to the one it was asked with
static pthread_mutex_t refused_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    int count, told;
    int64_t first;
    char kind[24]; // of the first
    int mixed;     // other kinds, too
} refused;         // 401s since Discord last took this sign-in

void http_signed_in(int now)
{
    pthread_mutex_lock(&refused_lock);
    signed_in_at = now ? tls_now_ms() : 0;
    sign_in_run++;
    memset(&refused, 0, sizeof refused);
    pthread_mutex_unlock(&refused_lock);
}

int http_sign_in_refused(void)
{
    pthread_mutex_lock(&refused_lock);
    const int yes = !refused.told && refused.count >= 5 && refused.mixed && tls_now_ms() - refused.first >= 10000;
    if (yes)
        refused.told = 1;
    pthread_mutex_unlock(&refused_lock);
    return yes;
}

const char *http_sign_in_age(char out[48])
{
    const int64_t at = signed_in_at;
    if (at)
        snprintf(out, 48, "%lld s after the sign-in", (long long)(tls_now_ms() - at) / 1000);
    else
        snprintf(out, 48, "with the saved sign-in");
    return out;
}

long long http_date(const char *head)
{
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const char *end = strstr(head, "\r\n\r\n"), *p = end ? strstr(head, "\r\n") : NULL;
    while (p && p < end && strncasecmp(p + 2, "Date:", 5) != 0)
        p = strstr(p + 2, "\r\n");
    if (!p || p >= end)
        return -1;
    char line[48], month[4];
    int day, year, h, m, s, used = 0;
    snprintf(line, sizeof line, "%.*s", (int)strcspn(p + 7, "\r\n"), p + 7);
    if (sscanf(line, " %*3[A-Za-z], %2d %3s %4d %2d:%2d:%2d GMT%n", &day, month, &year, &h, &m, &s, &used) != 6 || !used ||
        day < 1 || day > 31 || year < 2000 || h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 60)
        return -1;
    for (int i = 0; i < 12; i++)
        if (strcmp(month, months[i]) == 0) {
            struct tm tm = {.tm_mday = day, .tm_mon = i, .tm_year = year - 1900, .tm_hour = h, .tm_min = m, .tm_sec = s};
            return timegm(&tm);
        }
    return -1;
}

static atomic_llong clock_off = LLONG_MIN; // this PS5's clock minus Discord's; not known yet

long long http_clock_off(void)
{
    const long long off = clock_off;
    return off == LLONG_MIN ? 0 : off;
}

// A clock that is wrong is worth knowing when a sign-in does not last. Once, and again when it moves.
void http_check_clock(const char *head)
{
    const long long discord = http_date(head);
    if (discord < 0)
        return;
    const long long off = (long long)time(NULL) - discord, last = clock_off;
    clock_off = off;
    if (last == LLONG_MIN || off - last > 5 || last - off > 5)
        LOG("http: this PS5's clock is %+lld s from Discord's", off);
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
    int64_t deadline = tls_now_ms() + http_exchange_timeout_ms;
    tls_conn c;
    if (tls_connect_deadline(&c, host, "443", deadline) != 0) {
        tls_close(&c);
        return res;
    }
    if (c.deadline_ms > deadline)
        deadline = c.deadline_ms; // the second way to connect has time of its own (tls_unblock.h)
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
    if (end && strcmp(host, API_HOST) == 0)
        http_check_clock(buf);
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

// What Discord says to a request with the sign-in: 401 is "not this one", 2xx is "taken".
static void note_answer(unsigned run, const char *method, const char *path, int status)
{
    char kind[24], age[48]; // the first part of the path only: the rest names people and places
    snprintf(kind, sizeof kind, "%.*s", (int)strcspn(path + 1, "/?"), path + 1);
    pthread_mutex_lock(&refused_lock);
    int n = 0;
    if (run != sign_in_run)
        ; // asked with an earlier one
    else if (status != 401)
        refused.count = refused.mixed = refused.told = 0;
    else if ((n = ++refused.count) == 1) {
        refused.first = tls_now_ms();
        snprintf(refused.kind, sizeof refused.kind, "%s", kind);
    } else if (strcmp(kind, refused.kind) != 0)
        refused.mixed = 1;
    if (n > 0 && n <= 10)
        LOG("http: 401 for %s /%s, %s", method, kind, http_sign_in_age(age));
    pthread_mutex_unlock(&refused_lock);
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    return http_request_with(method, path, json, token, "");
}

http_response http_request_with(const char *method, const char *path, const char *json, const char *token,
                                const char *headers)
{
    char agent[AGENT_MAX];
    if (token)
        props_agent(token, agent); // a late request of the account of before goes out under its own name
    else
        props_account_agent(agent);
    char *props = props_header(agent);
    char auth[300] = "";
    if (token)
        snprintf(auth, sizeof auth, "Authorization: %s\r\n", token);
    // ponytail: HTTP/1.0 so the reply is never chunked and ends at close; keep-alive when REST grows.
    char body_headers[96] = "";
    const size_t head_cap = 2048 + strlen(headers); // a captcha solution is several KB
    char *head = malloc(head_cap);
    if (!head) {
        free(props);
        return (http_response){.status = -1};
    }
    if (json)
        snprintf(body_headers, sizeof body_headers,
                 "Content-Type: application/json\r\nContent-Length: %zu\r\n", strlen(json));
    else if (strcmp(method, "GET") != 0) // PUT/DELETE without a body still need a length
        snprintf(body_headers, sizeof body_headers, "Content-Length: 0\r\n");
    int n = snprintf(head, head_cap,
                     "%s %s%s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\n%s"
                     "Origin: https://discord.com\r\nX-Discord-Locale: en-US\r\n"
                     "X-Super-Properties: %s\r\n%s%s\r\n",
                     method, API_BASE, path, API_HOST, agent, body_headers, props ? props : "", auth, headers);
    free(props);
    const unsigned run = sign_in_run;
    http_response res = {.status = -1};
    if (n > 0 && (size_t)n < head_cap)
        res = exchange(API_HOST, head, (size_t)n, json);
    free(head);
    if (token && (res.status == 401 || (res.status >= 200 && res.status < 300)))
        note_answer(run, method, path, res.status);
    return res;
}

http_response http_get(const char *host, const char *path)
{
    char head[2048], agent[AGENT_MAX];
    props_account_agent(agent);
    int n = snprintf(head, sizeof head, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\n\r\n", path, host, agent);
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
    char head[4096], agent[AGENT_MAX] = DCORD_AGENT; // GitHub's redirect carries a signed query of about 1 KB
    if (strstr(host, "discord")) // not for updates from GitHub
        props_account_agent(agent);
    // GitHub packs an archive while it sends it, without a length, and cuts the end off for HTTP/1.0
    // (12 of 12 tries, none with 1.1). The other hosts tell the length and stay as they were.
    const char *version = strcmp(host, "codeload.github.com") == 0 ? "1.1\r\nConnection: close" : "1.0";
    int n = snprintf(head, sizeof head,
                     "GET %s HTTP/%s\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n\r\n", path,
                     version, host, agent);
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
    if (c.deadline_ms > deadline)
        deadline = c.deadline_ms; // as above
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
