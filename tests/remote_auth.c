// SPDX-License-Identifier: AGPL-3.0-or-later
// Real attempt loop and key setup; every network boundary is a host stub.
#include <unistd.h>
static int wait_step(unsigned us);
#define usleep wait_step // the pause after a refusal
#include "../src/remote_auth.c"

#include <assert.h>
#include <errno.h>
#include <sys/random.h>

static const char *last_note;
static int open_error;
static int opens, receives, closes, cancel_on_open, switch_user, browser;
static int deliver, waits, press_browser; // a ticket on the first QR; then the person's press
static int wait_step(unsigned us)
{
    (void)us;
    assert(opens == 1); // no new QR while it waits, and the note does not ask to scan one
    assert(last_note && (strstr(last_note, "Wait a few hours") || strstr(last_note, "browser login")));
    if (++waits == 3) {
        if (press_browser) browser = 1;
        else remote_auth_restart();
    }
    return 0;
}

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
    if (deliver && opens == 1) {
        ws->msg = (unsigned char *)"{\"op\":\"pending_login\",\"ticket\":\"t1\"}";
        return WS_TEXT;
    }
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
static int gone_stub(void) { return browser || switch_user; }
void status_qr(const char *qr) { assert(!qr); }
void status_state(const char *state) { assert(strcmp(state, "login") == 0 || strcmp(state, "connecting") == 0); }
static int refusals;
void status_refused(int on) { refusals += on; }
void status_note(const char *note) { last_note = note; }
void status_note_clear_if(const char *note) { if (note && last_note && !strcmp(note, last_note)) last_note = NULL; }
void log_printf(const char *fmt, ...) { (void)fmt; }
static const char *replies[8]; // each POST takes the next; NULL: the call must not happen
static int statuses[8], posts, solves, solve_gives_up, cancel_while_solving;
static char sent_headers[512];
http_response http_request_with(const char *method, const char *path, const char *body, const char *token,
                                const char *headers)
{
    assert(replies[posts] && "a cancelled ticket must not reach HTTP");
    assert(!strcmp(method, "POST") && !strcmp(path, "/users/@me/remote-auth/login") && !token);
    assert(!strcmp(body, "{\"ticket\":\"t1\"}")); // the same request every round
    snprintf(sent_headers, sizeof sent_headers, "%s", headers);
    http_response res = {.status = statuses[posts], .body = strdup(replies[posts])};
    ++posts;
    return res;
}
http_response http_request(const char *method, const char *path, const char *body, const char *token)
{
    return http_request_with(method, path, body, token, "");
}
int captcha_safe(const char *s) { return !strpbrk(s, "\r\n "); }
char *captcha_solve(const char *sitekey, const char *rqdata, int32_t user, int round,
                    int (*stop)(void *ctx), void *ctx)
{
    assert(user == 17 && round == posts && !strcmp(sitekey, "site") && !strcmp(rqdata, "data") && !stop(ctx));
    ++solves;
    if (cancel_while_solving) remote_auth_restart();
    assert(stop(ctx) == cancel_while_solving);
    return solve_gives_up ? NULL : strdup("answer");
}

#define CAPTCHA(service, rqtoken) \
    "{\"captcha_key\":[\"captcha-required\"],\"captcha_service\":\"" service "\",\"captcha_sitekey\":\"site\"," \
    "\"captcha_rqdata\":\"data\",\"captcha_rqtoken\":\"" rqtoken "\",\"captcha_session_id\":\"s1\"}"

static int redeem(mbedtls_pk_context *pk, char *out, size_t cap)
{
    owner = 17;
    gone = gone_stub;
    posts = solves = 0;
    out[0] = sent_headers[0] = 0;
    last_note = NULL;
    return redeem_ticket(pk, "t1", out, cap, atomic_load(&cancel_generation));
}

static void captcha_rounds(void)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    assert(mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) == 0 &&
           mbedtls_rsa_gen_key(mbedtls_pk_rsa(pk), tls_random, NULL, 2048, 65537) == 0 &&
           mbedtls_rsa_set_padding(mbedtls_pk_rsa(pk), MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256) == 0);
    unsigned char ct[256];
    char b64ct[400], good[512], out[256];
    assert(mbedtls_rsa_rsaes_oaep_encrypt(mbedtls_pk_rsa(pk), tls_random, NULL, NULL, 0, 5,
                                          (const unsigned char *)"hello", ct) == 0);
    assert(b64(b64ct, sizeof b64ct, ct, sizeof ct, 0) == 0);
    snprintf(good, sizeof good, "{\"encrypted_token\":\"%s\"}", b64ct);

    // No captcha: one request, as before.
    replies[0] = good, statuses[0] = 200;
    assert(redeem(&pk, out, sizeof out) == 0 && posts == 1 && !solves && !strcmp(out, "hello"));
    // Asked, refused once, accepted.
    replies[0] = CAPTCHA("hcaptcha", "r1"), replies[1] = CAPTCHA("hcaptcha", "r2"), statuses[0] = statuses[1] = 400;
    replies[2] = good, statuses[2] = 200;
    assert(redeem(&pk, out, sizeof out) == 0 && posts == 3 && solves == 2 && !strcmp(out, "hello"));
    assert(!strcmp(sent_headers, "X-Captcha-Key: answer\r\nX-Captcha-Rqtoken: r2\r\nX-Captcha-Session-Id: s1\r\n"));
    // Solved, but Discord no longer takes the ticket: no more tries for now.
    replies[1] = "{\"message\":\"Invalid remote authentication ticket\",\"code\":20042}", statuses[1] = 404;
    assert(redeem(&pk, out, sizeof out) == -1 && posts == 2 && strstr(last_note, "Wait a few hours"));
    // Never more than three.
    for (int i = 0; i < 4; i++)
        replies[i] = CAPTCHA("hcaptcha", "r1"), statuses[i] = 400;
    assert(redeem(&pk, out, sizeof out) == -1 && posts == 4 && solves == 3 && strstr(last_note, "browser login"));
    // Not shown, another service, a value that would break the header: no second request.
    replies[1] = NULL;
    solve_gives_up = 1;
    assert(redeem(&pk, out, sizeof out) == -1 && solves == 1 && strstr(last_note, "browser login"));
    solve_gives_up = 0;
    replies[0] = CAPTCHA("recaptcha_enterprise", "r1");
    assert(redeem(&pk, out, sizeof out) == -1 && !solves && strstr(last_note, "browser login"));
    replies[0] = CAPTCHA("hcaptcha", "r\\r\\nX: 1");
    assert(redeem(&pk, out, sizeof out) == -1 && !solves);
    // Circle while the check is open: the answer is dropped.
    replies[0] = CAPTCHA("hcaptcha", "r1");
    cancel_while_solving = 1;
    assert(redeem(&pk, out, sizeof out) == -1 && solves == 1 && posts == 1);
    cancel_while_solving = 0;
    // Another console user came on screen during the request: nothing is shown.
    switch_user = 1;
    assert(redeem(&pk, out, sizeof out) == -1 && !solves && posts == 1);
    switch_user = 0;
    // Another 400 is no captcha.
    replies[0] = "{\"message\":\"Invalid ticket\"}";
    assert(redeem(&pk, out, sizeof out) == -1 && !solves && strstr(last_note, "Couldn't finish"));
    replies[0] = NULL;
    mbedtls_pk_free(&pk);
}

int main(void)
{
    for (cancel_on_open = 0; cancel_on_open <= 1; ++cancel_on_open) {
        opens = receives = closes = 0;
        char token[256] = "";
        assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1);
        assert(last_note && strstr(last_note, "QR code"));
        assert(opens == 2 && closes == 2 && !token[0]);
        assert(receives == (cancel_on_open ? 1 : 2));
    }
    last_note = NULL;
    cancel_on_open = 0;
    browser = 1;
    opens = receives = closes = 0;
    char token[256] = "";
    assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1);
    assert(opens == 1 && receives == 0 && closes == 1);
    browser = 0;
    switch_user = 1;
    opens = receives = closes = 0;
    assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1);
    assert(opens == 1 && receives == 0 && closes == 1);
    assert(!last_note);
    switch_user = 0;
    const char *reasons[] = {"No internet connection.", "Check the console's date and time.",
                             "Can't connect to Discord."};
    for (open_error = 1; open_error <= 3; ++open_error) {
        assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1);
        assert(last_note && strcmp(last_note, reasons[open_error - 1]) == 0);
    }
    open_error = 0;
    captcha_rounds();
    // Refused after a solved check: no new QR until "New QR" or the browser login is chosen.
    replies[0] = CAPTCHA("hcaptcha", "r1"), statuses[0] = 400;
    replies[1] = "{\"code\":20042}", statuses[1] = 404;
    deliver = 1;
    for (press_browser = 0; press_browser <= 1; ++press_browser) {
        opens = waits = posts = 0;
        assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1);
        assert(waits == 3 && posts == 2 && opens == (press_browser ? 1 : 2) && refusals == press_browser + 1);
    }
    browser = 0;
    // The first answer turned down, the second check not finished: that waits too.
    press_browser = refusals = 0;
    replies[1] = CAPTCHA("hcaptcha", "bad\\r\\n"), statuses[1] = 400;
    opens = waits = posts = 0;
    assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1 && waits == 3 && posts == 2 && refusals == 1);
    // Any other failure still gets its new QR from the login loop at once.
    replies[0] = "{\"message\":\"Invalid ticket\"}", opens = waits = posts = 0;
    assert(remote_auth_login(token, sizeof token, 17, gone_stub) == -1 && !waits && opens == 1);
    puts("remote auth: captcha rounds, cancellation generation, stale ticket, browser/user handoff passed");
    return 0;
}
