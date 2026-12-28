// Sign in with a browser, over real sockets: what it brings back, Discord's answers, whose account.
#include "../src/link_auth.c"

#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SAID PS5_AGENT_START "14.40) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/13.0 Safari/605.1.15"
#define REQUEST 16384
#define KEY "052a4f74-99be-4308-ad52-779cc1e60b30"
// As Discord's page builds it: encodeURIComponent(JSON.stringify({cmd, args, evt, nonce})).
#define LINK(args) "/rpc?v=1&payload=%7B%22cmd%22%3A%22BROWSER_HANDOFF%22%2C%22args%22%3A%7B" args \
    "%7D%2C%22nonce%22%3A%22n%22%7D&callback=https%3A%2F%2Fdiscord.com%2Fhandoff%3Fdone%3Dtrue"
#define GOOD LINK("%22handoffToken%22%3A%22co.de%2B1%22%2C%22fingerprint%22%3A%22f%22")

static char state[16], asked[256];
static const char *_Atomic last_note;
static const char *reply;
static int reply_status, exchanges, me_status, signed_out, tries_needed, expired; // how many codes are too old
static unsigned keys, later_keys; // every key after the first of an attempt differs
static const char *me;
static char person[64];
static atomic_int up;

int tls_random(void *unused, unsigned char *out, size_t len)
{
    (void)unused;
    for (size_t i = 0; i < len; i++)
        out[i] = (unsigned char)(i * 37 + 5 + (later_keys ? keys * 16 : 0));
    keys++;
    return 0;
}
static atomic_int skipped; // seconds the test does not wait for
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ((int64_t)t.tv_sec + skipped) * 1000 + t.tv_nsec / 1000000;
}
void status_qr(const char *url) { assert(!url); }
static atomic_int confirming;
void status_state(const char *s)
{
    snprintf(state, sizeof state, "%s", s);
    confirming = !strcmp(s, "confirm");
    up = !strcmp(s, "link");
}
static int returning;
void status_login_returning(void) { returning = 1; }
void status_note(const char *note) { last_note = note; }
void status_user(const char *name, int g, int d) { (void)g, (void)d; snprintf(person, sizeof person, "%s", name); }
void status_note_clear_if(const char *note) { if (last_note && !strcmp(last_note, note)) last_note = NULL; }
static int theirs_flag;
void status_login_theirs(int on) { theirs_flag = on; }
// The PS5 browser's own sign-in, as it is saved.
static const char *_Atomic in_browser;
static atomic_int looked;
int browser_storage_token(const char *path, char *out, size_t cap)
{
    assert(!strcmp(path, "/user/home/0000004d/webkit/shell/local/https_discord.com_0.localstorage"));
    looked++;
    if (!in_browser)
        return -1;
    snprintf(out, cap, "%s", in_browser);
    return 0;
}
static atomic_int their_status, their_asks, stops_meanwhile, stop_now;
void storage_wipe(void *p, size_t n) { memset(p, 0, n); }
static char logged[4096];
void log_printf(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    assert(!strstr(line, KEY) && !strstr(line, "co.de") && !strstr(line, "user.token") && !strstr(line, "their.") && !strstr(line, "http://"));
    snprintf(logged + strlen(logged), sizeof logged - strlen(logged), "%s\n", line);
}
http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    if (token && !strncmp(token, "their.", 6)) { // under this browser's name from the first request on
        char agent[AGENT_MAX];
        props_agent(token, agent);
        assert(!strcmp(agent, SAID) && !strcmp(method, "GET") && !strcmp(path, "/users/@me"));
        their_asks++;
        stop_now |= stops_meanwhile; // the person picked another way while Discord was asked
        return (http_response){.status = !strcmp(token, "their.old") ? 401 : their_status};
    }
    if (token) { // link_auth_confirm()
        assert(!strcmp(token, "user.token"));
        const int get = !strcmp(method, "GET");
        assert(!strcmp(path, get ? "/users/@me" : "/auth/logout"));
        signed_out += !get;
        return (http_response){.status = get ? me_status : signed_out < tries_needed ? -1 : 204, .body = get && me ? strdup(me) : NULL};
    }
    assert(!strcmp(method, "POST") && !strcmp(path, "/auth/handoff/exchange"));
    snprintf(asked, sizeof asked, "%s", json);
    ++exchanges;
    if (expired && expired--)
        return (http_response){.status = 400, .body = strdup("{\"code\":50035,\"errors\":{\"handoff_token\":{\"_errors\":["
                                                             "{\"code\":\"TOKEN_EXPIRED\",\"message\":\"m\"}]}}}")};
    return (http_response){.status = reply_status, .body = reply ? strdup(reply) : NULL,
                           .body_len = reply ? strlen(reply) : 0};
}

static char opened[256];
static atomic_int browser_up;
int browser_auth_open(const char *url, int32_t owner)
{
    assert(owner == 77);
    snprintf(opened, sizeof opened, "%s", url);
    browser_up = 1;
    return 0;
}

static int own_port, own_there; // Dcord's own browser
static char own_key[40];
int browser_auth_open_own(int port, const char *key, int32_t owner)
{
    assert(owner == 77);
    if (!own_there)
        return -1;
    own_port = port;
    snprintf(own_key, sizeof own_key, "%s", key);
    browser_up = 1;
    return 0;
}

static atomic_int other_user; // on screen: seen once the question is answered
static int stop(void) { return stop_now || (other_user && !confirming); }
static char token[64];
static int theirs;
static void *login(void *unused)
{
    (void)unused;
    return (void *)(intptr_t)link_auth_login(token, sizeof token, 77, stop, theirs);
}

static void *confirm_account(void *unused)
{
    (void)unused;
    return (void *)(intptr_t)link_auth_confirm("user.token", 77, stop);
}

static int dial(const char *ip, int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    assert(inet_pton(AF_INET, ip, &a.sin_addr) == 1);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0)
        return fd;
    close(fd);
    return -1;
}

static int listen_here(int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    return bind(fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(fd, 1) == 0 ? fd : -1;
}

static int port_told(void) // to Discord's page, in the address the browser was opened with
{
    int port = own_there ? own_port : 0;
    if (theirs) {
        assert(sscanf(opened, "http://127.0.0.1:%d/rpc?start", &port) == 1);
        return port;
    }
    if (!own_there) {
        char want[256];
        sscanf(opened, "https://discord.com/login?rpc=%d", &port);
        snprintf(want, sizeof want, "https://discord.com/login?rpc=%d&redirect_to=%%2Fhandoff%%3Frpc%%3D%d%%26key%%3D" KEY,
                 port, port);
        assert(!strcmp(opened, want));
    } else
        assert(!opened[0] && !strcmp(own_key, KEY));
    assert(port >= 6463 && port <= 6472); // the ports Discord's page may use
    return port;
}

static char got[16384]; // the last answer
static void expect(int fd, const char *want)
{
    size_t len = 0;
    for (ssize_t r; len < sizeof got - 1 && (r = recv(fd, got + len, sizeof got - 1 - len, 0)) > 0;)
        len += (size_t)r;
    got[len] = 0;
    if (!strstr(got, want)) {
        fprintf(stderr, "wanted \"%s\" in: %.300s\n", want, got);
        abort();
    }
    close(fd);
}

static void ask(const char *method, const char *target, const char *want)
{
    static char request[2 * REQUEST];
    int n = snprintf(request, sizeof request, "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nUser-Agent: " SAID "\r\n\r\n", method, target);
    int fd = dial("127.0.0.1", port_told());
    assert(n < (int)sizeof request && fd >= 0 && send(fd, request, (size_t)n, MSG_NOSIGNAL) == n);
    expect(fd, want);
}

static pthread_t begin(int browser) // one attempt
{
    pthread_t t;
    up = stop_now = browser_up = 0;
    token[0] = opened[0] = 0;
    assert(link_auth_open() == -1); // no attempt
    assert(pthread_create(&t, NULL, login, NULL) == 0);
    while (!up)
        usleep(1000);
    if (browser) {
        assert(!browser_up && link_auth_open() == 0);
        while (!browser_up)
            usleep(1000);
    }
    return t;
}
static int end(pthread_t t)
{
    void *r;
    assert(pthread_join(t, &r) == 0);
    return (int)(intptr_t)r;
}

int main(void)
{
    alarm(60); // a wait below must not hang the suite
    char code[64];
    assert(!read_code(GOOD, code, sizeof code) && !strcmp(code, "co.de+1"));
    assert(strstr(read_code(LINK("%22fingerprint%22%3A%22f%22"), code, sizeof code), "not signed in"));
    const char *wrong[] = {"", "/rpc?", "/rpc?payload=%7", "/rpc?payload=%7B%22cmd%22%3A%22OTHER%22%7D", "/rpc?payload=%00%00",
                           "/rpc?payload=[1]"};
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++)
        assert(strstr(read_code(wrong[i], code, sizeof code), "didn't work"));
    assert(read_code(GOOD, code, 7)); // no room: refused, not cut

    // The whole way, with more silent clients than there is room for.
    reply_status = 200;
    reply = "{\"user\":{\"id\":\"1\"},\"token\":\"user.token\"}";
    pthread_t t = begin(1);
    int silent[10];
    for (int i = 0; i < 10; i++)
        assert((silent[i] = dial("127.0.0.1", port_told())) >= 0);
    assert(dial("127.0.0.2", port_told()) == -1); // this one address only: the network finds nothing
    ask("GET", "/favicon.ico", "404");
    ask("GET", "/", "404");
    ask("POST", GOOD, "404");
    ask("GET", "/rpc?hello", "400 Bad Request");
    ask("GET", LINK("%22fingerprint%22%3A%22f%22"), "not signed in");
    static char huge[REQUEST + 2] = "/rpc?";
    memset(huge + 5, 'a', LOOPBACK_TARGET_MAX); // too long an address, then headers without an end
    ask("GET", huge, "bad request");
    static char endless[LOOPBACK_TARGET_MAX + 8192] = "GET /rpc?a HTTP/1.1\r\nX: ";
    memset(endless + 24, 'a', sizeof endless - 24);
    int long_one = dial("127.0.0.1", port_told());
    assert(send(long_one, endless, sizeof endless, 0) == (ssize_t)sizeof endless);
    expect(long_one, "bad request");
    assert(!exchanges);
    int fd = dial("127.0.0.1", port_told()); // in two pieces
    assert(send(fd, "GET " GOOD, 24, 0) == 24);
    usleep(50000);
    static const char rest[] = GOOD " HTTP/1.1\r\nHost: x\r\n\r\n";
    assert(send(fd, rest + 20, sizeof rest - 21, 0) == (ssize_t)sizeof rest - 21);
    expect(fd, "Close the browser");
    assert(end(t) == 0 && !strcmp(token, "user.token") && !last_note && exchanges == 1);
    assert(!strcmp(asked, "{\"key\":\"" KEY "\",\"handoff_token\":\"co.de+1\"}"));
    assert(strstr(logged, "s after the browser opened"));
    for (int i = 0; i < 10; i++)
        close(silent[i]);

    // Discord's refusals: asked once, a reason each, no token.
    const struct { int status; const char *body, *note; } no[] = {
        {-1, NULL, "Can't reach Discord."},
        {400, "{\"captcha_key\":[\"captcha-required\"],\"captcha_sitekey\":\"s\"}", "QR code"},
        {404, "{\"message\":\"x\",\"code\":10000}", not_accepted},
        {200, "{\"user\":{}}", not_accepted},
        {200, "{\"token\":\"a\\r\\nX: 1\"}", not_accepted},
        {200, "<html>", not_accepted}};
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) {
        reply_status = no[i].status;
        reply = no[i].body;
        exchanges = 0;
        t = begin(1);
        ask("GET", GOOD, no[i].note); // the browser is told, too
        assert(end(t) == -1 && exchanges == 1 && !token[0] && last_note && strstr(last_note, no[i].note));
    }

    reply_status = 400;
    reply = "{\"code\":50035,\"errors\":{\"handoff_token\":{\"_errors\":[{\"code\":\"SOME_REASON\",\"message\":\"co.de\"}]},"
            "\"key\":{\"_errors\":[{\"code\":\"co.de+1\"}]}}}";
    logged[0] = 0;
    t = begin(1);
    ask("GET", GOOD, "400 Bad Request");
    assert(end(t) == -1 && strstr(logged, "answered 400, code 50035") && strstr(logged, "field handoff_token: SOME_REASON"));
    assert(!strstr(logged, "field key"));

    // A code from this network's other internet line: the browser goes back for a new one with a new key, twice at most.
    static const char *codes[] = {GOOD, LINK("%22handoffToken%22%3A%22co.de2%22"), LINK("%22handoffToken%22%3A%22co.de3%22")};
    static const char back[] = "302 Found\r\nLocation: https://discord.com/login?rpc=6463&redirect_to=%2Fhandoff%3Frpc%3D6463%26key%3D";
    for (int too_old = 1; too_old <= 3; too_old++) {
        reply_status = 200;
        reply = "{\"token\":\"user.token\"}";
        expired = too_old, later_keys = 1, keys = exchanges = 0;
        t = begin(1);
        char old_asked[256] = "", promised[37] = "";
        for (int i = 0; i < too_old && i < 2; i++) {
            ask("GET", codes[i], back);
            char next[37], used[37]; // the key it goes back with is the one the next code is used with
            assert(sscanf(strstr(got, "%26key%3D") + 9, "%36s", next) == 1);
            assert(!asked[0] || sscanf(asked, "{\"key\":\"%36[^\"]", used) == 1);
            assert(strcmp(next, used) && (!i || !strcmp(used, promised)));
            snprintf(promised, sizeof promised, "%s", next);
            for (int j = 0; j <= i; j++) { // loaded again, also the first one: Discord is not asked again
                ask("GET", codes[j], back);
                assert(!strncmp(strstr(got, "%26key%3D") + 9, promised, 36));
            }
            assert(exchanges == i + 1 && strncmp(asked, old_asked, 46) && !last_note && !strcmp(state, "link"));
            snprintf(old_asked, sizeof old_asked, "%s", asked);
        }
        ask("GET", codes[too_old < 3 ? too_old : 2], too_old < 3 ? "200 OK" : two_lines);
        assert(end(t) == (too_old < 3 ? 0 : -1) && exchanges == (too_old < 3 ? too_old + 1 : 3) && strncmp(asked, old_asked, 46));
        assert(strstr(asked, promised));
        assert(!!token[0] == (too_old < 3) && (too_old < 3 ? !last_note : last_note == two_lines));
    }
    // While the browser is on its way back: Browser login opens it again with the new key, and a stop ends it.
    expired = 1, keys = exchanges = 0;
    t = begin(1);
    for (int i = 0; i <= RELOADS; i++)
        ask("GET", GOOD, back);
    char next[256];
    assert(sscanf(strstr(got, "Location: ") + 10, "%255s", next) == 1);
    ask("GET", GOOD, not_accepted); // a browser that keeps loading it is not sent round for ever
    char first[256];
    snprintf(first, sizeof first, "%s", opened);
    browser_up = 0;
    assert(link_auth_open() == 0);
    while (!browser_up)
        usleep(1000);
    assert(strcmp(first, opened) && !strcmp(next, opened));
    stop_now = 1;
    assert(end(t) == -1 && exchanges == 1 && !token[0]);
    later_keys = 0;
    // Any other answer ends it: a word like it elsewhere, another number, a captcha, too many requests.
    static const char *others[] = {
        "{\"code\":50035,\"errors\":{\"key\":{\"_errors\":[{\"code\":\"TOKEN_EXPIRED\"}]}}}",
        "{\"code\":50014,\"errors\":{\"handoff_token\":{\"_errors\":[{\"code\":\"TOKEN_EXPIRED\"}]}}}",
        "{\"captcha_key\":[\"x\"],\"code\":50035,\"errors\":{\"handoff_token\":{\"_errors\":[{\"code\":\"TOKEN_EXPIRED\"}]}}}",
        "{\"code\":50035,\"errors\":{\"handoff_token\":{\"_errors\":[{\"code\":\"TOKEN_EXPIRED\"}]}}}"};
    for (int i = 0; i < 4; i++) {
        reply_status = i == 3 ? 429 : 400;
        reply = others[i];
        exchanges = 0;
        t = begin(1);
        ask("GET", GOOD, "400 Bad Request");
        assert(end(t) == -1 && exchanges == 1 && last_note && last_note != two_lines);
    }
    // Dcord's own browser wants a yes or a no.
    own_there = 1, expired = 1, exchanges = 0;
    t = begin(1);
    ask("GET", GOOD, two_lines);
    assert(end(t) == -1 && exchanges == 1);
    own_there = own_browser = returning = 0;
    reply_status = 404, reply = "{}";
    t = begin(1);
    ask("GET", GOOD, not_accepted);
    assert(end(t) == -1);

    // No browser opens by itself, and cancelling asks nothing and leaves the last refusal's reason.
    exchanges = 0;
    t = begin(0);
    usleep(600000);
    assert(!browser_up);
    snprintf(opened, sizeof opened, "https://discord.com/login?rpc=6463&redirect_to=%%2Fhandoff%%3Frpc%%3D6463%%26key%%3D" KEY);
    ask("GET", GOOD, "has ended"); // a browser left from an earlier attempt
    assert(!exchanges);
    stop_now = 1;
    assert(end(t) == -1 && !exchanges && last_note && !strcmp(last_note, not_accepted));

    // None of Discord's ports is free: said at once, and forgotten when one is.
    int taken[10];
    for (int i = 0; i < 10; i++)
        assert((taken[i] = listen_here(6463 + i)) >= 0);
    stop_now = 0;
    assert(link_auth_login(token, sizeof token, 77, stop, 0) == -1 && !strcmp(last_note, not_opened) && !strcmp(state, "link_wait"));
    for (int i = 0; i < 10; i++)
        close(taken[i]);
    t = begin(0);
    assert(!last_note);
    stop_now = 1;
    assert(end(t) == -1);

    // Dcord's own browser: the port and the key, no address, and a yes only after Discord's.
    assert(!returning); // the PS5's browser leaves the app open
    own_there = 1;
    for (int good = 1; good >= 0; good--) {
        reply_status = good ? 200 : 400;
        reply = "{\"token\":\"user.token\"}";
        t = begin(1);
        ask("GET", GOOD, good ? "200 OK" : "400 Bad Request");
        assert(end(t) == good - 1 && !!token[0] == good && returning);
    }
    // "Use another account" there needs no sign-out in a browser: it keeps nothing.
    stop_now = 0;
    me = "{\"username\":\"nice\"}", me_status = 200;
    tries_needed = 1, signed_out = opened[0] = confirming = 0;
    last_note = NULL;
    assert(pthread_create(&t, NULL, confirm_account, NULL) == 0);
    while (!confirming)
        usleep(1000);
    assert(link_auth_answer(0) == 0 && end(t) == -1 && signed_out == 1 && !opened[0] && !last_note);
    own_there = own_browser = 0;

    // Whose account: asked before anything is kept, and a session nobody wants is ended.
    const struct { const char *me; int status, press, kept, out; const char *note, *opens; } ask_who[] = {
        {"{\"global_name\":\"Nice Name\",\"username\":\"nice\"}", 200, 1, 1, 0, NULL, ""},
        {"{\"global_name\":null,\"username\":\"nice\"}", 200, 0, 0, 1, sign_out_here, "https://discord.com/channels/@me"},
        {"{\"username\":\"nice\"}", 200, -1, 0, 1, NULL, ""}, // another console user came on screen
        {NULL, 401, -1, 0, 1, not_accepted, ""}, {NULL, -1, -1, 0, 1, "Can't reach Discord.", ""}};
    for (size_t i = 0; i < sizeof ask_who / sizeof *ask_who; i++) {
        tries_needed = i == 1 ? 2 : 1; // the first sign-out finds no network
        me = ask_who[i].me, me_status = ask_who[i].status;
        last_note = NULL;
        signed_out = stop_now = opened[0] = person[0] = state[0] = 0;
        assert(link_auth_answer(1) == -1); // nothing is asked
        assert(pthread_create(&t, NULL, confirm_account, NULL) == 0);
        if (me) {
            while (!confirming)
                usleep(1000);
            assert(!strcmp(person, i ? "@nice" : "Nice Name @nice") && !signed_out);
            if (ask_who[i].press >= 0)
                assert(link_auth_answer(ask_who[i].press) == 0 && link_auth_answer(1) == -1);
            else
                stop_now = 1;
        }
        assert((end(t) == 0) == ask_who[i].kept && signed_out == (ask_who[i].out ? tries_needed : 0));
        assert(last_note == ask_who[i].note || (last_note && ask_who[i].note && !strcmp(last_note, ask_who[i].note)));
        assert(!strcmp(opened, ask_who[i].opens) && link_auth_answer(1) == -1);
        assert(!strcmp(state, i ? "link_wait" : "connecting"));
    }
    // The browser's own sign-in: only "Use another account" ends it, no lost network, other user or missing answer.
    taken_over = 1;
    for (int i = 0; i < 4; i++) { // no network; another user; another account; the other user pressed that
        tries_needed = 1, signed_out = stop_now = confirming = opened[0] = 0;
        last_note = NULL;
        me = i ? "{\"username\":\"nice\"}" : NULL, me_status = i ? 200 : -1;
        assert(pthread_create(&t, NULL, confirm_account, NULL) == 0);
        while (i && !confirming)
            usleep(1000);
        if (i == 1)
            stop_now = 1;
        else if (i >= 2) {
            other_user = i == 3;
            assert(link_auth_answer(0) == 0);
        }
        assert(end(t) == -1 && signed_out == (i == 2) && !opened[0]);
        other_user = 0;
    }
    // Dcord quits at the question: the new session is ended once and no browser opens; the browser's own one stays.
    for (int own = 0; own < 2; own++) {
        taken_over = own;
        signed_out = stop_now = confirming = opened[0] = 0;
        last_note = NULL;
        unkept = 1; // as link_auth_login() leaves it
        assert(pthread_create(&t, NULL, confirm_account, NULL) == 0);
        while (!confirming)
            usleep(1000);
        link_auth_quit();
        assert(!unkept && signed_out == !own); // it waited for that
        assert(end(t) == -1 && !opened[0]);
        quitting = 0;
    }
    link_auth_quit(); // nothing to end: no wait
    quitting = taken_over = 0;
    stop_now = 0;

    // The browser's own sign-in: it says its name on the way to Discord, then what it saves is taken.
    theirs = 1;
    their_status = 200;
    in_browser = "their.old"; // one Discord ended, left from before
    looked = 0;
    t = begin(0);
    usleep(300000);
    assert(!looked && theirs_flag); // nothing is read before the person opened the browser
    assert(link_auth_open() == 0);
    while (!browser_up)
        usleep(1000);
    skipped += 5; // a browser that takes long to start: nothing is read before it said its name
    usleep(1200000);
    assert(!looked && !their_asks);
    ask("GET", GOOD, "has ended"); // not from this way
    ask("GET", "/rpc?start", "302 Found\r\nLocation: https://discord.com/login\r\n");
    char name[AGENT_MAX];
    props_new_agent(name);
    assert(!strcmp(name, SAID));
    while (last_note != theirs_rejected)
        usleep(1000);
    usleep(2500000);
    assert(their_asks == 1); // the same one is not asked about again
    in_browser = "their.new";
    assert(end(t) == 0 && !strcmp(token, "their.new") && their_asks == 2 && !last_note && !strcmp(state, "connecting"));
    // No answer: asked again after a while, and a stop takes nothing.
    their_status = -1;
    their_asks = 0;
    t = begin(1);
    ask("GET", "/rpc?start", "302 Found");
    while (!their_asks)
        usleep(1000);
    usleep(300000); // it has noted when to ask again
    skipped += 25;
    usleep(1200000);
    assert(their_asks == 1 && last_note != theirs_rejected);
    skipped += 6;
    while (their_asks < 2)
        usleep(1000);
    // Not for ever.
    skipped += 600;
    usleep(1200000);
    const int by_then = looked;
    skipped += 60;
    usleep(1200000);
    assert(looked == by_then && their_asks <= 3);
    stop_now = 1;
    assert(end(t) == -1 && !token[0]);
    // Another way was picked while Discord was asked: its yes comes too late.
    their_status = 200;
    their_asks = 0;
    stops_meanwhile = 1;
    t = begin(1);
    ask("GET", "/rpc?start", "302 Found");
    assert(end(t) == -1 && their_asks == 1 && !token[0] && strcmp(state, "connecting"));
    stops_meanwhile = 0;

    puts("browser sign-in: answer, exchange, refusals, ports, account question and cancel passed");
    return 0;
}
