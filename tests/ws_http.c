// SPDX-License-Identifier: AGPL-3.0-or-later
// Host regressions for R1-10 (ws_recv_wake mid-frame + TLS BIO wake),
// R12-7 (HTTP/TLS overall monotonic transaction deadline), and
// R14-12 (cancellable ws_open_cancel / tls_connect_cancel).
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../src/tls.c"
#include "../src/ws.c"

static char last_log[300];
void log_printf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, args);
    va_end(args);
}

#include "../src/props.h"

// Include http.c under a small mockable TLS wrapper to verify overall deadline enforcement
// across trickling reads in both exchange() and http_get_url().
static int fake_tls_active;
static int64_t fake_clock_ms;
static const char *fake_reply;
static size_t fake_reply_len, fake_reply_pos;
static int64_t fake_step_ms;
static int fake_tls_reads, fake_connects;
static size_t fake_piece = 1; // bytes a read gives at most
static char fake_sent[8192]; // the last request
static const char *fake_next; // the reply of the second connection and later ones, or NULL

static int64_t http_test_now_ms(void)
{
    return fake_tls_active ? fake_clock_ms : tls_now_ms();
}

static int http_test_connect_deadline(tls_conn *c, const char *host, const char *port, int64_t deadline_ms)
{
    (void)host;
    (void)port;
    memset(c, 0, sizeof *c);
    c->wake_fd = -1;
    c->deadline_ms = deadline_ms;
    if (fake_connects++ && fake_next) {
        fake_reply = fake_next;
        fake_reply_len = strlen(fake_reply);
        fake_reply_pos = 0;
    }
    return 0;
}

static int http_test_write_all(tls_conn *c, const void *buf, size_t len)
{
    (void)c;
    const size_t at = strlen(fake_sent);
    snprintf(fake_sent + at, sizeof fake_sent - at, "%.*s", (int)len, (const char *)buf);
    return 0;
}

static int http_test_read(tls_conn *c, void *buf, size_t len)
{
    fake_tls_reads++;
    fake_clock_ms += fake_step_ms;
    if (c->deadline_ms > 0 && fake_clock_ms >= c->deadline_ms) {
        c->timed_out = 1;
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
    if (fake_reply_pos >= fake_reply_len)
        return 0;
    size_t take = len > fake_piece ? fake_piece : len; // mostly a trickle of 1 byte per read
    if (take > fake_reply_len - fake_reply_pos)
        take = fake_reply_len - fake_reply_pos;
    memcpy(buf, fake_reply + fake_reply_pos, take);
    fake_reply_pos += take;
    return (int)take;
}

static void http_test_close(tls_conn *c)
{
    (void)c;
}

#define tls_now_ms http_test_now_ms
#define tls_connect_deadline http_test_connect_deadline
#define tls_write_all http_test_write_all
#define tls_read http_test_read
#define tls_close http_test_close
#include "../src/http.c"
#undef tls_now_ms
#undef tls_connect_deadline
#undef tls_write_all
#undef tls_read
#undef tls_close

static int allow_all(const char *host)
{
    (void)host;
    return 1;
}

static int sink_count(void *user, const void *data, size_t len)
{
    (void)data;
    *(size_t *)user += len;
    return 1;
}

// R1-10: ws_recv_wake must interrupt cleanly on wake_fd even mid-frame and mid-fragment,
// then resume and deliver the complete message when the remaining bytes arrive.
static void test_r1_10_ws_partial_frame_wake(void)
{
    int net[2], wake[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, net) == 0);
    assert(pipe(wake) == 0);
    ws_conn ws;
    memset(&ws, 0, sizeof ws);
    ws.tls.wake_fd = -1;
    mbedtls_ssl_init(&ws.tls.ssl);
    ws.tls.net.fd = net[0];

    // Feed only 6 bytes of a 12-byte text frame: [0x81, 0x0a, "hell"] (missing "o world").
    const unsigned char part1[] = {0x81, 0x0a, 'h', 'e', 'l', 'l'};
    memcpy(ws.rbuf, part1, sizeof part1);
    ws.rpos = 0;
    ws.rlen = sizeof part1;

    // Make wake_fd readable: ws_recv_wake must return 0 promptly instead of blocking in TLS.
    assert(write(wake[1], "w", 1) == 1);
    int64_t began = tls_now_ms();
    assert(ws_recv_wake(&ws, 2000, wake[0]) == 0);
    assert(tls_now_ms() - began < 500);
    assert(ws.rx_stage == 4 && ws.rx_have == 4 && ws.rx_need == 10);

    // Drain wake_fd and supply the remaining 6 bytes of the frame.
    char drain;
    assert(read(wake[0], &drain, 1) == 1);
    const unsigned char part2[] = {'o', ' ', 'w', 'o', 'r', 'l', 'd'};
    memcpy(ws.rbuf, part2, 6);
    ws.rpos = 0;
    ws.rlen = 6;
    assert(ws_recv_wake(&ws, 2000, wake[0]) == WS_TEXT);
    assert(ws.msg_len == 10 && strcmp((const char *)ws.msg, "hello worl") == 0);

    // Fragmented message with a wake between fragments: [FIN=0, "foo"] -> wake -> [FIN=1, "bar"].
    const unsigned char frag1[] = {0x01, 0x03, 'f', 'o', 'o'};
    memcpy(ws.rbuf, frag1, sizeof frag1);
    ws.rpos = 0;
    ws.rlen = sizeof frag1;
    assert(write(wake[1], "w", 1) == 1);
    began = tls_now_ms();
    assert(ws_recv_wake(&ws, 2000, wake[0]) == 0);
    assert(tls_now_ms() - began < 500);
    assert(read(wake[0], &drain, 1) == 1);
    const unsigned char frag2[] = {0x80, 0x03, 'b', 'a', 'r'};
    memcpy(ws.rbuf, frag2, sizeof frag2);
    ws.rpos = 0;
    ws.rlen = sizeof frag2;
    assert(ws_recv_wake(&ws, 2000, wake[0]) == WS_TEXT);
    assert(ws.msg_len == 6 && strcmp((const char *)ws.msg, "foobar") == 0);

    // Direct tls_bio_recv wake test: stalled peer socket must return WANT_READ immediately on wake_fd.
    tls_conn tc;
    memset(&tc, 0, sizeof tc);
    tc.net.fd = net[0];
    tc.wake_fd = wake[0];
    tc.read_deadline_ms = tls_now_ms() + 2000;
    assert(write(wake[1], "w", 1) == 1);
    unsigned char tmp[16];
    began = tls_now_ms();
    assert(tls_bio_recv(&tc, tmp, sizeof tmp) == MBEDTLS_ERR_SSL_WANT_READ);
    assert(tc.woke == 1 && tls_now_ms() - began < 500);

    // Direct tls_bio_recv overall deadline test (R12-7): expires in ~120 ms, not 15 s.
    assert(read(wake[0], &drain, 1) == 1);
    memset(&tc, 0, sizeof tc);
    tc.net.fd = net[0];
    tc.wake_fd = -1;
    tc.deadline_ms = tls_now_ms() + 120;
    began = tls_now_ms();
    assert(tls_bio_recv(&tc, tmp, sizeof tmp) == MBEDTLS_ERR_SSL_TIMEOUT);
    int64_t dt = tls_now_ms() - began;
    assert(tc.timed_out == 1 && dt >= 100 && dt < 1000);

    free(ws.msg);
    mbedtls_ssl_free(&ws.tls.ssl);
    close(net[0]);
    close(net[1]);
    close(wake[0]);
    close(wake[1]);
}

static void fake_serve(const char *first, const char *next)
{
    fake_reply = first, fake_next = next;
    fake_sent[0] = 0;
    fake_reply_len = strlen(first);
    fake_reply_pos = 0;
    fake_connects = 0;
}

static int sink_text(void *user, const void *data, size_t len)
{
    strncat(user, data, len);
    return 1;
}

// GitHub's archives come in chunks. They may end anywhere in a read, and only the last chunk
// (size 0) says that all of it came.
static void test_chunks(void)
{
#define CHUNKED "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
    static const struct { const char *reply, *text; int status; } cases[] = {
        {CHUNKED "4\r\nabcd\r\n0\r\n\r\n", "abcd", 200},
        {CHUNKED "4\r\nab\r\n\r\n00A;x=y\r\n0123456789\r\n1 \r\nz\r\n0\r\nMore: 1\r\n\r\nrest", "ab\r\n0123456789z", 200},
        {CHUNKED "0\r\n\r\n", "", 200},
        {CHUNKED "4\r\nabcd\r\n", "abcd", HTTP_CUT},
        {CHUNKED "4\r\nabcd\r\n8\r\nef", "abcdef", HTTP_CUT},
        {CHUNKED, "", HTTP_CUT},
        {CHUNKED "4\r\nabcdX\r\n0\r\n\r\n", NULL, -1}, // longer than it said
        {CHUNKED "\r\n4\r\nabcd\r\n0\r\n\r\n", NULL, -1},
        {CHUNKED "-4\r\nabcd\r\n0\r\n\r\n", NULL, -1},
        {CHUNKED "0 more\r\n\r\n", NULL, -1},
        // Other codings are not read, and a length no download has is no sign of chunks.
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n4\r\nabcd\r\n0\r\n\r\n", NULL, HTTP_CUT},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n4\r\nabcd\r\n0\r\n\r\n", NULL, HTTP_CUT},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, gzip\r\n\r\n4\r\nabcd\r\n0\r\n\r\n", NULL, HTTP_CUT},
        {"HTTP/1.1 200 OK\r\nContent-Length: 9223372036854775807\r\n\r\n4\r\nabcd\r\n0\r\n\r\n", NULL, HTTP_CUT},
        {CHUNKED "4g\r\nabcd\r\n0\r\n\r\n", NULL, -1},
        {CHUNKED "FFFFFFFFFFFFFFFFF\r\nabcd\r\n0\r\n\r\n", NULL, -1},
        {CHUNKED "4;0123456789012345678901234567890123456789012345678901234567890123456789\r\nabcd\r\n0\r\n\r\n", NULL, -1}};
    fake_tls_active = 1;
    fake_clock_ms = 1000, fake_step_ms = 1;
    const size_t pieces[] = {1, 2, 7, 4096};
    for (int p = 0; p < 4; p++) {
        fake_piece = pieces[p];
        for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
            char text[256] = "";
            fake_serve(cases[i].reply, NULL);
            assert(http_get_url("https://example.com/f", allow_all, 1024, sink_text, text) == cases[i].status);
            assert(!cases[i].text || strcmp(text, cases[i].text) == 0);
        }
        size_t n = 0; // the limit counts the body, not the framing
        fake_serve(cases[1].reply, NULL);
        assert(http_get_url("https://example.com/f", allow_all, 15, sink_count, &n) == 200 && n == 15);
        fake_serve(cases[1].reply, NULL);
        assert(http_get_url("https://example.com/f", allow_all, 14, sink_count, &n) == -1);
    }
    fake_piece = 1; // the last chunk ends it: a server that keeps the connection open is not waited for
    size_t left = 0;
    fake_serve(cases[1].reply, NULL);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &left) == 200 && fake_reply_pos < fake_reply_len);
    assert(strstr(fake_sent, "GET /f HTTP/1.0\r\nHost: example.com\r\n") && !strstr(fake_sent, "Connection:"));
    size_t n = 0;
    fake_serve(cases[0].reply, NULL);
    assert(http_get_url("https://codeload.github.com/f", allow_all, 1024, sink_count, &n) == 200 && n == 4);
    assert(strstr(fake_sent, "GET /f HTTP/1.1\r\nConnection: close\r\nHost: codeload.github.com\r\n"));
    fake_tls_active = 0;
}

// A connection that ends before all of Content-Length came is no whole reply. A GET is asked
// once more; a POST never is (the message may be out), and keeps its status.
static void test_cut_reply(void)
{
    fake_tls_active = 1;
    fake_clock_ms = 1000, fake_step_ms = 1;
    const char *cut = "HTTP/1.1 200 OK\r\ncontent-length: 10\r\nX: y\r\n\r\n01234";
    const char *whole = "HTTP/1.1 200 OK\r\nX: y\r\nContent-Length: 10\r\n\r\n0123456789";
    size_t n = 0;

    fake_serve(cut, whole);
    http_response r = http_get("example.com", "/");
    assert(fake_connects == 2 && r.status == 200 && r.body_len == 10 && strcmp(r.body, "0123456789") == 0);
    free(r.body);
    fake_serve(cut, cut);
    r = http_request("GET", "/channels/1/messages", NULL, NULL);
    assert(fake_connects == 2 && r.status == -1 && !r.body);
    const char *writes[] = {"POST", "PATCH", "PUT", "DELETE"};
    for (int i = 0; i < 4; i++) {
        fake_serve(cut, whole);
        r = http_request(writes[i], "/channels/1/messages", i < 2 ? "{}" : NULL, NULL);
        assert(fake_connects == 1 && r.status == 200 && r.body_len == 5);
        free(r.body);
    }
    // No body by definition; none promised; more than promised.
    fake_serve("HTTP/1.1 304 Not Modified\r\nContent-Length: 10\r\n\r\n", whole);
    r = http_get("example.com", "/");
    assert(fake_connects == 1 && r.status == 304 && r.body_len == 0);
    free(r.body);
    fake_serve("HTTP/1.1 204 No Content\r\n\r\n", whole);
    r = http_request("PUT", "/x", NULL, NULL);
    assert(fake_connects == 1 && r.status == 204 && r.body_len == 0);
    free(r.body);
    fake_serve("HTTP/1.0 200 OK\r\n\r\nContent-Length: 99\r\n", whole); // in the body, not the head
    r = http_get("example.com", "/");
    assert(fake_connects == 1 && r.status == 200 && r.body_len == 20);
    free(r.body);
    const char *more = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n0123456789";
    fake_serve(more, NULL);
    r = http_get("example.com", "/");
    assert(r.status == 200 && r.body_len == 4 && strcmp(r.body, "0123") == 0);
    free(r.body);

    // For the log: Discord's clock from a reply's head, and how old the sign-in is.
    assert(http_date("HTTP/1.1 200 OK\r\ndate: Mon, 28 Dec 2026 07:10:05 GMT\r\n\r\n") == 1798441805);
    assert(http_date("HTTP/1.1 200 OK\r\nX: Date: a\r\n\r\nDate: Mon, 28 Dec 2026 07:10:05 GMT\r\n") == -1);
    assert(http_date("HTTP/1.1 200 OK\r\nDate: Mon, 28 ecM 2026 07:10:05 GMT\r\n\r\n") == -1 && http_date("") == -1);
    assert(http_date("HTTP/1.1 200 OK\r\nDate: Mon, 28 Dec 2026 07:10\r\n:05 GMT\r\n\r\n") == -1); // cut short
    assert(http_date("HTTP/1.1 200 OK\r\nDate: Mon, 28 Dec 2026 27:10:05 GMT\r\n\r\n") == -1);
    assert(http_date("HTTP/1.1 200 OK\r\nDate: Mon, 28 Dec 2026 07:10:05 GMT") == -1); // no end of the head
    char age[48], when[64], head[160];
    assert(http_clock_off() == 0);
    const time_t earlier = time(NULL) - 2760; // Discord's clock: this one is 46 minutes ahead
    struct tm tm;
    strftime(when, sizeof when, "%a, %d %b %Y %H:%M:%S GMT", gmtime_r(&earlier, &tm));
    snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\nDate: %s\r\n\r\n", when);
    http_check_clock(head);
    assert(http_clock_off() >= 2760 && http_clock_off() < 2770);
    http_check_clock("HTTP/1.1 200 OK\r\n\r\n"); // says nothing
    assert(http_clock_off() >= 2760);

    assert(strcmp(http_sign_in_age(age), "with the saved sign-in") == 0);
    http_signed_in(1);
    assert(strcmp(http_sign_in_age(age), "0 s after the sign-in") == 0);
    // Refused for everything, for a while: told once. Not for one kind of request, or after Discord took one.
    const unsigned run = sign_in_run;
#define REFUSE(n, path) for (int k = 0; k < (n); k++) note_answer(run, "GET", path, 401)
    REFUSE(9, "/channels/1/messages");
    refused.first -= 20000;
    assert(!http_sign_in_refused());
    REFUSE(1, "/users/@me/mentions?limit=25");
    note_answer(run, "GET", "/users/@me", 200);
    assert(!http_sign_in_refused());
    REFUSE(4, "/channels/1/messages");
    REFUSE(1, "/users/@me/mentions?limit=25");
    assert(!http_sign_in_refused()); // too soon
    refused.first -= 20000;
    assert(http_sign_in_refused() && !http_sign_in_refused());
    REFUSE(9, "/users/@me/mentions?limit=25");
    assert(!http_sign_in_refused());
    note_answer(run, "GET", "/users/@me", 200); // Discord takes it again; a second time is a new one
    REFUSE(4, "/channels/1/messages");
    REFUSE(1, "/users/@me/mentions?limit=25");
    refused.first -= 20000;
    assert(http_sign_in_refused());
    http_signed_in(0);
    REFUSE(9, "/channels/1/messages"); // late answers to the sign-in of before
    assert(refused.count == 0 && !strstr(last_log, "@me"));
#undef REFUSE

    // An answer of Discord's in chunks is not read. A download is, whatever else the head says.
    const char *chunked[] = {"HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n4\r\nabcd\r\n0\r\n\r\n",
                             "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nabcd\r\n0\r\n\r\n"};
    for (int i = 0; i < 2; i++) {
        fake_serve(chunked[i], chunked[i]);
        r = http_get("example.com", "/");
        assert(fake_connects == 2 && r.status == -1 && !r.body);
        fake_serve(chunked[i], NULL);
        n = 0;
        assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == 200 && n == 4);
    }
    n = 0;

    // The downloads: the sink has a part already, so the caller asks again.
    fake_serve(cut, whole);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == HTTP_CUT && n == 5 && fake_connects == 1);
    n = 0, fake_serve(whole, NULL);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == 200 && n == 10);
    n = 0, fake_serve(more, NULL);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == 200 && n == 4);
    n = 0, fake_serve("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", NULL);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == 200 && n == 0);

    // A download that fails says which step it was.
    static const struct { const char *reply, *says; int status; } failures[] = {
        {"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n", "failed: status (status 503,", 503},
        {"HTTP/1.1 302 Found\r\n\r\n", "failed: redirect (status 302,", -1},
        {"nonsense\r\n\r\n", "failed: no status (", -1},
        {"HTTP/1.1 200", "failed: no reply (status -1,", -1},
        {"", "failed: no reply (status -1,", -1}};
    for (unsigned i = 0; i < sizeof failures / sizeof *failures; i++) {
        last_log[0] = 0, fake_serve(failures[i].reply, NULL);
        assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == failures[i].status);
        assert(strstr(last_log, "http: download from example.com ") && strstr(last_log, failures[i].says));
    }
    last_log[0] = 0, fake_serve(whole, NULL);
    assert(http_get_url("https://example.com/f", allow_all, 4, sink_count, &n) == -1 && strstr(last_log, "size limit"));
    last_log[0] = 0, fake_serve(whole, NULL);
    assert(http_get_url("https://example.com/f", allow_all, 1024, sink_count, &n) == 200 && !last_log[0]);
    fake_next = NULL;
    fake_tls_active = 0;
}

// R12-7: slow trickling HTTP replies must abort when the overall transaction deadline passes
// rather than returning a truncated 200 OK or running indefinitely.
static void test_r12_7_http_overall_deadline(void)
{
    int saved_ex = http_exchange_timeout_ms;
    int saved_dl = http_download_small_timeout_ms;
    http_exchange_timeout_ms = 500;
    http_download_small_timeout_ms = 500;
    fake_tls_active = 1;

    // 1. exchange() / http_get: headers + partial body trickled past 500 ms -> status -1.
    fake_clock_ms = 1000;
    fake_step_ms = 40;
    fake_reply = "HTTP/1.0 200 OK\r\n\r\n0123456789abcdefghij";
    fake_reply_len = strlen(fake_reply);
    fake_reply_pos = 0;
    fake_tls_reads = 0;
    http_response r = http_get("example.com", "/slow");
    assert(r.status == -1 && r.body == NULL && fake_tls_reads < (int)fake_reply_len);

    // 2. http_get_url(): headers + partial body trickled past 500 ms -> -1 (never 200!).
    fake_clock_ms = 1000;
    fake_step_ms = 40;
    fake_reply_pos = 0;
    fake_tls_reads = 0;
    size_t sink_bytes = 0;
    int status = http_get_url("https://example.com/file", allow_all, 1024, sink_count, &sink_bytes);
    assert(status == -1 && fake_tls_reads < (int)fake_reply_len);
    assert(strstr(last_log, "failed: time limit ("));

    // 3. Fast reply well within deadline succeeds cleanly.
    fake_clock_ms = 1000;
    fake_step_ms = 1;
    fake_reply_pos = 0;
    r = http_get("example.com", "/fast");
    assert(r.status == 200 && r.body && strcmp(r.body, "0123456789abcdefghij") == 0);
    free(r.body);

    fake_clock_ms = 1000;
    fake_step_ms = 1;
    fake_reply_pos = 0;
    sink_bytes = 0;
    status = http_get_url("https://example.com/file", allow_all, 1024, sink_count, &sink_bytes);
    assert(status == 200 && sink_bytes == 20);

    int saved_large = http_download_large_timeout_ms;
    int saved_idle = http_download_idle_timeout_ms;
    // Twenty seconds per byte takes longer than the old ten-minute deadline.
    fake_clock_ms = 1000;fake_step_ms = 20000;fake_reply_pos = 0;sink_bytes = 0;
    status = http_get_url("https://example.com/file", allow_all, 3u << 20, sink_count, &sink_bytes);
    assert(status == 200 && sink_bytes == 20 && fake_clock_ms > 601000);
    http_download_idle_timeout_ms = 500;
    fake_clock_ms = 1000;fake_step_ms = 600;fake_reply_pos = 0;
    assert(http_get_url("https://example.com/file", allow_all, 3u << 20, sink_count, &sink_bytes) == -1);
    http_download_large_timeout_ms = 1500;
    fake_clock_ms = 1000;fake_step_ms = 100;fake_reply_pos = 0;
    assert(http_get_url("https://example.com/file", allow_all, 3u << 20, sink_count, &sink_bytes) == -1);
    http_download_large_timeout_ms = saved_large;
    http_download_idle_timeout_ms = saved_idle;
    fake_tls_active = 0;
    http_exchange_timeout_ms = saved_ex;
    http_download_small_timeout_ms = saved_dl;
}

static atomic_int cancel_flag;
static int check_cancel(void *ctx)
{
    (void)ctx;
    return atomic_load(&cancel_flag) != 0;
}

static void *cancel_soon(void *arg)
{
    (void)arg;
    usleep(60000);
    atomic_store(&cancel_flag, 1);
    return NULL;
}

// R14-12: ws_open_cancel must abort a stalled TLS handshake promptly when cancel fires.
static void test_r14_12_ws_open_cancel(void)
{
    assert(tls_global_init() == 0);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    assert(srv >= 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(srv, (struct sockaddr *)&addr, sizeof addr) == 0);
    socklen_t alen = sizeof addr;
    assert(getsockname(srv, (struct sockaddr *)&addr, &alen) == 0);
    assert(listen(srv, 4) == 0);
    unsigned port = ntohs(addr.sin_port);

    char url[64];
    snprintf(url, sizeof url, "wss://127.0.0.1:%u/?v=8", port);
    atomic_store(&cancel_flag, 0);
    pthread_t th;
    assert(pthread_create(&th, NULL, cancel_soon, NULL) == 0);
    ws_conn ws;
    int64_t began = tls_now_ms();
    int rc = ws_open_cancel(&ws, url, DCORD_AGENT, check_cancel, NULL);
    int64_t elapsed = tls_now_ms() - began;
    tls_close(&ws.tls);
    assert(pthread_join(th, NULL) == 0);
    close(srv);
    assert(rc == -1 && elapsed < 1500);
}

// One name per request, in the User-Agent and in the properties, and it is that of the sign-in.
static int went_as(const char *agent)
{
    char want[AGENT_MAX + 32];
    snprintf(want, sizeof want, "\r\nUser-Agent: %s\r\n", agent);
    char *props = props_header(agent);
    const char *at = strstr(fake_sent, "X-Super-Properties: ");
    const int same = !at || strncmp(at + 20, props, strlen(props)) == 0;
    free(props);
    const char *first = strstr(fake_sent, "User-Agent: ");
    return same && strstr(fake_sent, want) && !strstr(first + 1, "User-Agent: ");
}

static void test_names(void)
{
    const char *ok = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    char ps5[AGENT_MAX];
    size_t n = 0;
#define SENT(call) (fake_serve(ok, NULL), free((call).body))
#define DOWNLOAD(url) (fake_serve(ok, NULL), (void)http_get_url(url, allow_all, 100, sink_count, &n))
    fake_tls_active = 1;
    props_account(NULL);
    props_new_agent(ps5);
    SENT(http_request("POST", "/auth/handoff/exchange", "{}", NULL)); // signing in
    assert(went_as(ps5) && strstr(fake_sent, "X-Super-Properties: "));
    props_name("new", ps5);
    for (int turn = 0; turn < 2; turn++) { // two people, and requests that arrive after the other came on
        props_account(turn ? "new" : "old");
        SENT(http_request("GET", "/users/@me", NULL, "new"));
        assert(went_as(ps5));
        SENT(http_request("GET", "/users/@me", NULL, "old"));
        assert(went_as(DCORD_AGENT));
        SENT(http_request("GET", "/gateway", NULL, NULL));
        assert(went_as(turn ? ps5 : DCORD_AGENT));
        SENT(http_get("cdn.discordapp.com", "/a.png"));
        assert(went_as(turn ? ps5 : DCORD_AGENT));
        DOWNLOAD("https://cdn.discordapp.com/a.png");
        assert(went_as(turn ? ps5 : DCORD_AGENT));
        DOWNLOAD("https://api.github.com/x"); // no sign-in there
        assert(went_as(DCORD_AGENT));
    }
#undef SENT
#undef DOWNLOAD
    fake_tls_active = 0;
}

int main(void)
{
    test_r1_10_ws_partial_frame_wake();
    test_r12_7_http_overall_deadline();
    test_cut_reply();
    test_names();
    test_chunks();
    test_r14_12_ws_open_cancel();
    puts("ws/http: partial-frame wake, overall TLS/HTTP deadlines, and ws_open_cancel passed");
    return 0;
}
