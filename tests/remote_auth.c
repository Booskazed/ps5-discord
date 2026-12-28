// SPDX-License-Identifier: AGPL-3.0-or-later
// Real attempt loop and key setup; every network boundary is a host stub.
#include "../src/remote_auth.c"

#include <assert.h>
#include <errno.h>
#include <sys/random.h>

static const char *last_note;
static int open_error;
static int opens, receives, closes, cancel_on_open, switch_user, browser;

int tls_random(void *unused, unsigned char *out, size_t len)
{
    (void)unused;
    while (len) {
        ssize_t n = getrandom(out, len, 0);
        if (n < 0 && errno == EINTR) continue;
        assert(n > 0);
        out += n;
        len -= (size_t)n;
    }
    return 0;
}
void tls_close(tls_conn *tls) { (void)tls; }
static int open_ws(ws_conn *ws, const char *url)
{
    assert(strcmp(url, REMOTE_AUTH_URL) == 0);
    if (open_error) {
        ws->tls.dns_failed = open_error == 1;
        ws->tls.cert_date_invalid = open_error == 2;
        return -1;
    }
    ++opens;
    if (opens == 1 && cancel_on_open) remote_auth_restart();
    return 0;
}
int ws_open_cancel(ws_conn *ws, const char *url, const char *agent, tls_cancel_fn cancel, void *ctx)
{
    char want[AGENT_MAX];
    props_new_agent(want);
    assert(!strcmp(agent, want) && strstr(agent, "PlayStation 5/13.60"));
    int r = open_ws(ws, url);
    assert(!(opens == 1 && cancel_on_open) || cancel(ctx)); // a new QR code was asked for meanwhile
    return r;
}
int ws_recv(ws_conn *ws, int timeout_ms)
{
    assert(timeout_ms <= 1000);
    ++receives;
    if (opens == 1) {
        remote_auth_restart();
        // A queued ticket from the cancelled attempt must never be redeemed.
        ws->msg = (unsigned char *)"{\"op\":\"pending_login\",\"ticket\":\"stale\"}";
        return WS_TEXT;
    }
    return WS_CLOSE;
}
int ws_send(ws_conn *ws, int op, const void *data, size_t len)
{
    (void)ws; (void)op; (void)data; (void)len;
    return 0;
}
void ws_close(ws_conn *ws, uint16_t code)
{
    (void)ws;
    assert(code == 1000);
    ++closes;
}
int browser_auth_pending(void) { return browser; }
int gateway_switching(void) { return switch_user; }
void status_qr(const char *qr) { assert(!qr); }
void status_state(const char *state) { assert(strcmp(state, "login") == 0); }
void status_note(const char *note) { last_note = note; }
void status_note_clear_if(const char *note) { if (note && last_note && !strcmp(note, last_note)) last_note = NULL; }
void log_printf(const char *fmt, ...) { (void)fmt; }
http_response http_request(const char *method, const char *path, const char *body, const char *token)
{
    (void)method; (void)path; (void)body; (void)token;
    assert(0 && "cancelled ticket must not reach HTTP");
    return (http_response){.status = -1};
}

int main(void)
{
    for (cancel_on_open = 0; cancel_on_open <= 1; ++cancel_on_open) {
        opens = receives = closes = 0;
        char token[256] = "";
        assert(remote_auth_login(token, sizeof token) == -1);
        assert(last_note && strstr(last_note, "QR code"));
        assert(opens == 2 && closes == 2 && !token[0]);
        assert(receives == (cancel_on_open ? 1 : 2));
    }
    last_note = NULL;
    cancel_on_open = 0;
    browser = 1;
    opens = receives = closes = 0;
    char token[256] = "";
    assert(remote_auth_login(token, sizeof token) == -1);
    assert(opens == 1 && receives == 0 && closes == 1);
    browser = 0;
    switch_user = 1;
    opens = receives = closes = 0;
    assert(remote_auth_login(token, sizeof token) == -1);
    assert(opens == 1 && receives == 0 && closes == 1);
    assert(!last_note);
    switch_user = 0;
    const char *reasons[] = {"No internet connection.", "Check the console's date and time.",
                             "Can't connect to Discord."};
    for (open_error = 1; open_error <= 3; ++open_error) {
        assert(remote_auth_login(token, sizeof token) == -1);
        assert(last_note && strcmp(last_note, reasons[open_error - 1]) == 0);
    }
    puts("remote auth: cancellation generation, stale ticket, browser/user handoff passed");
    return 0;
}
