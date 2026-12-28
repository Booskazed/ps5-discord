#include "link_auth.h"

#include "browser_auth.h"
#include "browser_storage.h"
#include "http.h"
#include "log.h"
#include "loopback.h"
#include "props.h"
#include "status.h"
#include "tls.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <cJSON.h>

#define ANSWER_MS (10 * 60 * 1000) // for the account question
#define NEW_CODES 2 // after a code that Discord calls expired
#define RELOADS 5 // of a page whose code was refused

static const char not_accepted[] = "Discord didn't accept that sign-in. Try again, or scan the QR code.";
static const char two_lines[] = "Discord didn't accept that sign-in. Your browser and Dcord may have used different "
                                "internet connections. Try again, or scan the QR code.";
static const char sign_out_here[] = "Sign out of Discord in the browser and close it. Then choose Browser login.";
static const char sign_out_there[] = "Sign out of Discord in your browser, then try again.";
static const char theirs_rejected[] = "Discord didn't accept the browser's sign-in. Sign in again in the PS5 browser, then return to Dcord.";
static const char not_opened[] = "Could not open Discord. Try browser login again.";

// Discord's page (discord.com/handoff?rpc=<port>&key=<key>) makes a one-time code for the key and opens
// http://127.0.0.1:<port>/rpc with it, where loopback_wait() takes it. The code is good only with our key.

// For the PS5's own browser. The code leaves the address bar, and no icon is asked for.
static const char done[] =
    "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<link rel=icon href=\"data:,\"><title>Dcord sign-in</title><style>body{margin:0;min-height:100vh;display:grid;"
    "place-content:center;text-align:center;background:#111214;color:#f2f3f5;font:28px/1.5 system-ui,sans-serif}</style>"
    "<h1>Go back to Dcord</h1><p>Close the browser to check the account and finish signing in.</p>"
    "<script>history.replaceState(null,'','/')</script></html>";

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int running, open_asked;
static int taken_over; // the last sign-in is the PS5 browser's own
static int own_browser; // the last one opened was Dcord's, which forgets its sign-in when it closes
static atomic_int unkept;   // a sign-in is made, and link_auth_confirm() is not done with it
static atomic_int quitting; // link_auth_quit()
static int asking, answer; // link_auth_confirm(); 1 keep, 2 another account

int link_auth_open(void)
{
    pthread_mutex_lock(&lock);
    const int ok = running;
    if (ok)
        open_asked = 1;
    pthread_mutex_unlock(&lock);
    return ok ? 0 : -1;
}

int link_auth_answer(int keep)
{
    pthread_mutex_lock(&lock);
    const int ok = asking && !answer;
    if (ok)
        answer = keep ? 1 : 2;
    pthread_mutex_unlock(&lock);
    return ok ? 0 : -1;
}

static int set_asking(int value) // the answer so far
{
    pthread_mutex_lock(&lock);
    const int given = answer;
    if (asking != value)
        answer = 0;
    asking = value;
    pthread_mutex_unlock(&lock);
    return given;
}

static int set_running(int value) // whether the browser had been asked for
{
    pthread_mutex_lock(&lock);
    const int asked = open_asked;
    running = value;
    open_asked = 0;
    pthread_mutex_unlock(&lock);
    return asked;
}

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

// The code in Discord's /rpc?v=1&payload=<JSON>&callback=... NULL when out (cap bytes) has it, or the reason for
// the person. Any page in that browser can send something here.
static const char *read_code(const char *target, char *out, size_t cap)
{
    static const char wrong[] = "That didn't work. Start again in Dcord.";
    const char *at = strstr(target, "payload=");
    if (!at)
        return wrong;
    char json[LOOPBACK_TARGET_MAX + 1];
    size_t n = 0;
    for (at += 8; *at && *at != '&' && n < sizeof json - 1; at++) {
        int hi, lo;
        if (*at == '%') {
            if ((hi = hex(at[1])) < 0 || (lo = hex(at[2])) < 0)
                return wrong;
            json[n++] = (char)(hi * 16 + lo);
            at += 2;
        } else
            json[n++] = *at;
    }
    json[n] = 0;
    cJSON *j = cJSON_Parse(json);
    storage_wipe(json, sizeof json);
    const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItem(j, "cmd"));
    char *code = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "args"), "handoffToken"));
    const char *why = NULL;
    if (!cmd || strcmp(cmd, "BROWSER_HANDOFF") != 0)
        why = wrong;
    else if (!code || !*code) // Discord's page sends none when nobody is signed in there
        why = "This browser is not signed in to Discord. Sign in first, then start again in Dcord.";
    else if (strlen(code) >= cap)
        why = wrong;
    else
        snprintf(out, cap, "%s", code);
    if (code)
        storage_wipe(code, strlen(code));
    cJSON_Delete(j);
    return why;
}

// Which fields Discord complains about, and its name for each reason. Not its messages: they may repeat a value.
static void log_errors(const cJSON *errors, const char *field, int depth)
{
    const cJSON *e;
    cJSON_ArrayForEach(e, errors) {
        const char *name = e->string ? e->string : field, *code = cJSON_GetStringValue(cJSON_GetObjectItem(e, "code"));
        if (code && strspn(code, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") == strlen(code) && strlen(code) < 64)
            LOG("link login: field %s: %s", strcmp(field, "key") == 0             ? "key"
                                            : strcmp(field, "handoff_token") == 0 ? "handoff_token"
                                                                                  : "other", code);
        else if (depth < 4)
            log_errors(e, strcmp(name, "_errors") == 0 ? field : name, depth + 1);
    }
}

// Exactly Discord's answer to a code that is too old or was made from another internet address.
static int code_expired(const http_response *res, const cJSON *j)
{
    const cJSON *e, *list = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "errors"), "handoff_token"), "_errors");
    const cJSON *number = cJSON_GetObjectItem(j, "code");
    if (res->status != 400 || !cJSON_IsNumber(number) || number->valueint != 50035 || cJSON_GetObjectItem(j, "captcha_key"))
        return 0;
    cJSON_ArrayForEach(e, list) {
        const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(e, "code"));
        if (code && strcmp(code, "TOKEN_EXPIRED") == 0)
            return 1;
    }
    return 0;
}

struct attempt {
    char key[37];
    int port;
    int32_t user;
    int64_t opened; // when the browser was, 0 not yet
    char *out; // the token, cap bytes
    size_t cap;
    int asked, result; // Discord was asked: 0 signed in
    int new_codes; // how often the browser went back for one
    char refused[NEW_CODES][1024]; // the codes that sent it back
    int reloads; // how often they came again
    char url[160];
    int (*stop)(void);
    int theirs; // the browser's own sign-in is waited for
    int named;  // ... and the browser came by here and said its name: its sign-in is used under no other
    int64_t next_look;
    char rejected[256]; // the browser's, which Discord did not take
};

// Discord's login page goes on to the handoff page by itself, at once when the browser is signed in.
// The handoff page alone would not ask anyone to sign in. rpc is there twice: Discord's script reads the
// port once, from the address of the first page it runs on.
// Dcord's own browser gets only the port and the key, makes the same address and brings the answer back.
static const char *login_url(struct attempt *a)
{
    snprintf(a->url, sizeof a->url, "https://discord.com/login?rpc=%d&redirect_to=%%2Fhandoff%%3Frpc%%3D%d%%26key%%3D%s",
             a->port, a->port, a->key);
    return a->url;
}

#ifndef BROWSER_STORAGE
#define BROWSER_STORAGE "/user/home/%08x/webkit/shell/local/https_discord.com_0.localstorage"
#endif
#define LOOK_MS 2000
#define LOOKING_MS (10 * 60 * 1000) // after the browser was opened; opened again, it goes on

// The browser's own sign-in, once it has one: only after the person opened the browser for it.
static void look(struct attempt *a)
{
    char path[256], found[256] = "", agent[AGENT_MAX];
    snprintf(path, sizeof path, BROWSER_STORAGE, (unsigned)a->user);
    a->next_look = tls_now_ms() + LOOK_MS;
    if (browser_storage_token(path, found, sizeof found) != 0 || strcmp(found, a->rejected) == 0 || strlen(found) >= a->cap)
        goto done;
    props_new_agent(agent); // before the first request with it
    props_name(found, agent);
    http_response me = http_request("GET", "/users/@me", NULL, found);
    free(me.body);
    if (a->stop())
        goto done;
    if (me.status == 200) {
        LOG("link login: the browser's own sign-in, %d s after it opened", (int)((tls_now_ms() - a->opened) / 1000));
        snprintf(a->out, a->cap, "%s", found);
        a->asked = 1;
        a->result = 0;
        status_note(NULL);
        status_state("connecting");
    } else if (me.status == 401 || me.status == 403) {
        LOG("link login: Discord answered %d to the browser's own sign-in", me.status);
        snprintf(a->rejected, sizeof a->rejected, "%s", found);
        status_note(theirs_rejected);
    } else
        a->next_look = tls_now_ms() + 30000;
done:
    storage_wipe(found, sizeof found);
}

static void open_browser(struct attempt *a)
{
    if (a->theirs) { // by way of our own address, where it says its name
        char url[64];
        snprintf(url, sizeof url, "http://127.0.0.1:%d/rpc?start", a->port);
        if (browser_auth_open(url, a->user) != 0) {
            status_note(not_opened);
            return;
        }
        a->opened = tls_now_ms();
        a->next_look = a->opened + LOOK_MS;
        LOG("link login: PS5's browser opened for its own sign-in, port %d", a->port);
        status_note("Opening Discord. Sign in, then close the browser to return here.");
        return;
    }
    own_browser = browser_auth_open_own(a->port, a->key, a->user) == 0;
    if (own_browser || browser_auth_open(login_url(a), a->user) == 0) {
        a->opened = tls_now_ms();
        if (own_browser)
            status_login_returning();
        LOG("link login: %s browser opened, port %d", own_browser ? "own" : "PS5's", a->port);
        status_note(own_browser ? NULL : "Opening Discord. Sign in, then close the browser to return here.");
    } else
        status_note(not_opened);
}

static int stopped(void *ctx) // asked several times a second
{
    struct attempt *a = ctx;
    if (a->asked || a->stop())
        return 1;
    if (set_running(1))
        open_browser(a);
    if (a->theirs && a->named && tls_now_ms() >= a->next_look && tls_now_ms() - a->opened < LOOKING_MS)
        look(a);
    return a->theirs && a->asked; // the other way still answers the browser
}

static void ready(int port, void *ctx)
{
    struct attempt *a = ctx;
    a->port = port;
    status_note_clear_if(not_opened); // Discord's reason for refusing the last sign-in stays
    set_running(1);
    status_state("link");
}

static int make_key(char out[37]) // a random UUID, like the desktop app's
{
    unsigned char r[16];
    if (tls_random(NULL, r, sizeof r) != 0)
        return -1;
    r[6] = (r[6] & 0x0f) | 0x40;
    r[8] = (r[8] & 0x3f) | 0x80;
    for (int i = 0, n = 0; i < 16; i++)
        n += snprintf(out + n, 37 - (size_t)n, i == 4 || i == 6 || i == 8 || i == 10 ? "-%02x" : "%02x", r[i]);
    return 0;
}

// The code and its key for the user token. Asked once for each code: Discord gets stricter with repeats.
static const char *exchange(const char *key, const char *code, char *out, size_t cap)
{
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "key", key);
    cJSON_AddStringToObject(b, "handoff_token", code);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    if (!body)
        return "Can't reach Discord.";
    http_response res = http_post_json("/auth/handoff/exchange", body, NULL);
    storage_wipe(body, strlen(body));
    free(body);
    cJSON *j = res.body ? cJSON_Parse(res.body) : NULL;
    char *token = cJSON_GetStringValue(cJSON_GetObjectItem(j, "token"));
    const cJSON *error = cJSON_GetObjectItem(j, "code");
    int r = -1;
    if (res.status == 200 && token && *token && strlen(token) < cap) {
        r = 0;
        for (const char *p = token; *p; p++)
            if (*p <= ' ' || *p > '~')
                r = -1; // it goes into a header
    }
    // Discord's error number says why; no secret in it.
    LOG("link login: Discord answered %d, code %d", res.status, cJSON_IsNumber(error) ? error->valueint : 0);
    log_errors(cJSON_GetObjectItem(j, "errors"), "", 0);
    const char *why = NULL;
    if (r == 0)
        snprintf(out, cap, "%s", token);
    else if (res.status < 0)
        why = "Can't reach Discord.";
    else if (code_expired(&res, j))
        why = two_lines;
    else if (cJSON_GetObjectItem(j, "captcha_key"))
        why = "Discord wants to check that you're human, and Dcord can't show that check. Try the QR code.";
    else
        why = not_accepted;
    if (token)
        storage_wipe(token, strlen(token));
    cJSON_Delete(j);
    if (res.body)
        storage_wipe(res.body, res.body_len);
    free(res.body);
    return why;
}

// What the browser brought. Discord is asked before it gets its answer: Dcord's browser closes on a yes.
// NULL when signed in, else the reason for the person there.
static const char *take(const char *target, void *ctx)
{
    struct attempt *a = ctx;
    if (a->theirs) {
        if (!a->opened || strcmp(target, "/rpc?start") != 0)
            return "This sign-in has ended. Start again in Dcord.";
        a->named = 1;
        return "https://discord.com/login";
    }
    char code[1024];
    const char *why = read_code(target, code, sizeof code);
    if (!why && (!a->opened || a->stop())) // from a browser that an earlier attempt opened
        why = "This sign-in has ended. Start again in Dcord.";
    for (int i = 0; !why && i < a->new_codes; i++)
        if (strcmp(code, a->refused[i]) == 0) // that page was loaded again: not worth asking Discord
            why = a->reloads++ < RELOADS ? login_url(a) : not_accepted;
    if (!why) {
        status_note(NULL);
        status_state("connecting");
        LOG("link login: a code %d s after the browser opened", a->opened ? (int)((tls_now_ms() - a->opened) / 1000) : -1);
        a->asked = 1;
        why = exchange(a->key, code, a->out, a->cap);
        // A code counts only for the internet address it was made from (docs.discord.food). A network with two lines
        // may give the browser one address and us the other. The browser is signed in by now: it gets a new code by itself.
        if (why == two_lines && !own_browser && a->new_codes < NEW_CODES && !a->stop() && make_key(a->key) == 0) {
            snprintf(a->refused[a->new_codes++], sizeof a->refused[0], "%s", code);
            storage_wipe(code, sizeof code);
            LOG("link login: back for new code %d of %d", a->new_codes, NEW_CODES);
            a->asked = 0;
            status_state("link");
            return login_url(a);
        }
        a->result = why ? -1 : 0;
        status_note(why);
    }
    storage_wipe(code, sizeof code);
    return why;
}

int link_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void), int theirs)
{
    struct attempt a = {.stop = stop, .user = user, .out = out, .cap = cap, .result = -1, .theirs = theirs};
    taken_over = theirs;
    status_login_theirs(theirs);
    status_qr(NULL);
    status_state("link_wait");
    const int r = make_key(a.key) == 0 ? loopback_wait(ready, take, done, stopped, &a) : -2;
    set_running(0);
    if (r == -2)
        status_note(not_opened);
    storage_wipe(a.key, sizeof a.key);
    storage_wipe(a.url, sizeof a.url);
    storage_wipe(a.refused, sizeof a.refused);
    storage_wipe(a.rejected, sizeof a.rejected);
    unkept = a.result == 0;
    return a.result;
}

void link_auth_end(const char *token, int (*stop)(void))
{
    for (int i = 0, ended = 0; i < 3 && !ended && (i == 0 || !(quitting || stop())); i++) { // the next user does not wait for more than one
        http_response end = http_post_json("/auth/logout", "{\"provider\":null,\"voip_provider\":null}", token);
        LOG("link login: account not kept, sign out answered %d", end.status);
        ended = (end.status >= 200 && end.status < 300) || end.status == 401; // 401: gone already
        free(end.body);
        if (!ended && !quitting)
            sleep(1);
    }
}

void link_auth_quit(void)
{
    quitting = 1;
    for (int i = 0; i < 50 && unkept; i++)
        usleep(100000);
    if (unkept)
        LOG("link login: quit before Discord answered the sign out");
}

static int confirm(const char *token, int32_t user, int (*stop)(void))
{
    http_response me = http_request("GET", "/users/@me", NULL, token);
    cJSON *j = me.status == 200 && me.body ? cJSON_Parse(me.body) : NULL;
    const char *own = cJSON_GetStringValue(cJSON_GetObjectItem(j, "username"));
    const char *shown = cJSON_GetStringValue(cJSON_GetObjectItem(j, "global_name"));
    char name[172] = ""; // only the username is one person's alone
    if (own && *own)
        snprintf(name, sizeof name, "%s%s@%s", shown ? shown : "", shown && *shown ? " " : "", own);
    int given = 0;
    if (*name) {
        set_asking(1);
        status_note(NULL);
        status_user(name, 0, 0);
        status_state("confirm");
        const int64_t deadline = tls_now_ms() + ANSWER_MS;
        while (!set_asking(1) && !stop() && !quitting && tls_now_ms() < deadline)
            usleep(100000);
        given = set_asking(0);
    } else {
        LOG("link login: account check answered %d", me.status);
        status_note(me.status < 0 ? "Can't reach Discord." : not_accepted);
    }
    cJSON_Delete(j);
    free(me.body);
    if (given == 1 && !stop()) {
        status_state("connecting");
        return 0;
    }
    status_state("link_wait");
    status_user("", 0, 0);
    // Discord made this session for Dcord, and nobody wants it. The browser's own one stays; if it is this one, only
    // "Use another account" ends it: a lost network, no answer or another user is no wish to sign out there.
    if (!taken_over || (given == 2 && !stop()))
        link_auth_end(token, stop);
    if (given == 2 && !own_browser && !taken_over && !quitting && !stop()) // the login page would go straight on with the same account
        status_note(browser_auth_open("https://discord.com/channels/@me", user) == 0 ? sign_out_here : sign_out_there);
    return -1;
}

int link_auth_confirm(const char *token, int32_t user, int (*stop)(void))
{
    const int r = confirm(token, user, stop);
    unkept = 0;
    return r;
}
