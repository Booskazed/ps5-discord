// SPDX-License-Identifier: AGPL-3.0-or-later
// The captcha page's server over real sockets: only its secret path, no wait on a silent client.
#include "../src/captcha.c"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

static char shown[128];
static atomic_int up, stopped, browser_opened, qr_gone;

int tls_random(void *unused, unsigned char *out, size_t len)
{
    (void)unused;
    for (size_t i = 0; i < len; i++)
        out[i] = (unsigned char)(i * 37 + 5);
    return 0;
}
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
int browser_auth_open(const char *url, int32_t owner)
{
    assert(owner == 17);
    assert(!strcmp(url, shown)); // the LAN address, never 127.0.0.1
    browser_opened = 1;
    return 0;
}
void status_captcha(const char *url) { snprintf(shown, sizeof shown, "%s", url); }
void status_state(const char *state) { assert(!strcmp(state, "login")); up = 1; }
void status_qr(const char *url) { assert(!url); ++qr_gone; }
void status_note(const char *note) { (void)note; }
void log_printf(const char *fmt, ...) { (void)fmt; }
static int stop(void *ctx) { (void)ctx; return stopped; }
static void *solve(void *rqdata) { return captcha_solve("site-key", rqdata, 17, *(const char *)rqdata ? 2 : 1, stop, NULL); }

static int dial(void)
{
    struct sockaddr_in a = {.sin_family = AF_INET};
    char ip[32];
    int port;
    assert(sscanf(shown, "http://%31[0-9.]:%d/", ip, &port) == 2);
    a.sin_port = htons((uint16_t)port);
    assert(inet_pton(AF_INET, ip, &a.sin_addr) == 1);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0);
    return fd;
}

static void expect(int fd, const char *want)
{
    static char reply[16384];
    size_t len = 0;
    for (ssize_t r; len < sizeof reply - 1 && (r = recv(fd, reply + len, sizeof reply - 1 - len, 0)) > 0;)
        len += (size_t)r;
    reply[len] = 0;
    if (!strstr(reply, want)) {
        fprintf(stderr, "wanted \"%s\" in: %.300s\n", want, reply);
        abort();
    }
    close(fd);
}

static void ask(const char *method, const char *path, const char *body, const char *want)
{
    char request[1024];
    int n = snprintf(request, sizeof request, "%s %s HTTP/1.1\r\nHost: x\r\ncontent-length: %zu\r\n\r\n%s", method,
                     path, strlen(body), body);
    int fd = dial();
    assert(send(fd, request, (size_t)n, 0) == n);
    expect(fd, want);
}

int main(void)
{
    alarm(60); // a wait below must not hang the suite
    assert(captcha_safe("P1_eyJ0.a-b+/=") && !captcha_safe("a\r\nX: 1") && !captcha_safe("a'b") &&
           !captcha_safe("</script>") && !captcha_safe("\xc3\xa9"));
    assert(!captcha_solve("k'", "", 17, 1, stop, NULL) && !up && captcha_open() == -1);

    pthread_t t;
    void *solution;
    assert(pthread_create(&t, NULL, solve, "rq+data=") == 0);
    while (!up)
        usleep(1000);
    const char *path = strchr(shown + 7, '/');
    assert(strlen(path) == 33 && !browser_opened);
    const int64_t begun = tls_now_ms();
    int silent[CLIENTS + 2]; // more than there is room for: the oldest make way
    for (int i = 0; i < CLIENTS + 2; i++)
        silent[i] = dial();
    ask("GET", path, "", "sitekey:'site-key'");
    ask("GET", path, "", "d='rq+data='");
    ask("GET", path, "", "accept your answer. Check 2 of up to 3.");
    assert(tls_now_ms() - begun < CLIENT_MS / 2);
    ask("GET", "/", "", "404");
    ask("GET", "/favicon.ico", "", "404");
    ask("DELETE", path, "", "404");
    char longer[64];
    snprintf(longer, sizeof longer, "%s0", path);
    ask("POST", longer, "stolen", "404");
    ask("POST", path, "", "400");
    ask("POST", path, "a\r\nX: 1", "400");
    int fd = dial();
    const char *huge = "POST / HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n";
    assert(send(fd, huge, strlen(huge), 0) > 0);
    expect(fd, "400");
    assert(captcha_open() == 0);
    while (!browser_opened)
        usleep(1000);
    // The answer, in two pieces.
    char head[256];
    int n = snprintf(head, sizeof head, "POST %s HTTP/1.1\r\nContent-Length: 10\r\n\r\nP1_ab", path);
    fd = dial();
    assert(send(fd, head, (size_t)n, 0) == n);
    usleep(50000);
    assert(send(fd, "cdefg", 5, 0) == 5);
    expect(fd, "200 OK");
    assert(pthread_join(t, &solution) == 0 && solution && !strcmp(solution, "P1_abcdefg") && qr_gone == 1 && captcha_open() == -1);
    free(solution);
    for (int i = 0; i < CLIENTS + 2; i++)
        close(silent[i]);

    up = 0;
    assert(pthread_create(&t, NULL, solve, "") == 0);
    while (!up)
        usleep(1000);
    stopped = 1;
    assert(pthread_join(t, &solution) == 0 && !solution && qr_gone == 2 && captcha_open() == -1);
    puts("captcha: secret path, silent clients, split answer, refusals and cancel passed");
    return 0;
}
