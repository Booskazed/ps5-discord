// SPDX-License-Identifier: AGPL-3.0-or-later
// The second way to Discord (src/tls_unblock.h). "live": really asks discord.com, with no account.
#include "blocked_network.h"
#define CONNECT_WAY try_way
static int fair_ms = 6000;
#define DOH_FAIR_MS fair_ms
#include "../src/tls.h"
static int try_way(int way, tls_conn *c, const char *host, const char *port, int64_t deadline_ms, tls_cancel_fn cancel,
                   void *ctx, int dns_failed);
#include "../src/tls.c"

#include <assert.h>
#include <stdarg.h>

void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    puts("");
}

static int pretend, usual_works, other_works, tries;
static struct { int way; int64_t at, end; } tried[4];
static int try_way(int way, tls_conn *c, const char *host, const char *port, int64_t deadline_ms, tls_cancel_fn cancel,
                   void *ctx, int dns_failed)
{
    if (!pretend)
        return connect_way(way, c, host, port, deadline_ms, cancel, ctx, dns_failed);
    memset(c, 0, sizeof *c);
    mbedtls_net_init(&c->net);
    mbedtls_ssl_init(&c->ssl);
    c->deadline_ms = deadline_ms;
    tried[tries].way = way, tried[tries].at = tls_now_ms(), tried[tries++].end = deadline_ms;
    usleep(20000);
    return (way ? other_works : usual_works) ? 0 : -1;
}

// Which way is tried, in what order, and with how much time.
static void order(void)
{
    static const struct { int usual, other, late, ret, n, ways[2]; } steps[] = {
        {1, 1, 0, 0, 1, {0}},    // a normal line: nothing else happens
        {0, 0, 0, -1, 2, {0, 1}}, // no network: the usual way stays the first
        {1, 1, 0, 0, 1, {0}},
        {0, 1, 0, 0, 2, {0, 1}}, // an outage or a block
        {1, 1, 0, 0, 1, {1}},    // for a while
        {1, 1, 1, 0, 1, {0}},    // then the usual one again
        {0, 1, 0, 0, 2, {0, 1}},
        {1, 0, 0, 0, 2, {1, 0}}, // the other one fails: the usual one at once
        {1, 1, 0, 0, 1, {0}},
    };
    pretend = 1;
    for (size_t i = 0; i < sizeof steps / sizeof *steps; i++) {
        tls_conn c;
        const int64_t span = i % 2 ? 5000 : 30000, end = tls_now_ms() + span;
        usual_works = steps[i].usual, other_works = steps[i].other, tries = 0;
        if (steps[i].late)
            other_until = tls_now_ms() - 1;
        assert(tls_connect_deadline(&c, "discord.com", "443", end) == steps[i].ret && tries == steps[i].n);
        for (int k = 0; k < tries; k++)
            assert(tried[k].way == steps[i].ways[k]);
        assert(tried[0].end == end); // all of its time
        if (tries == 2) {
            const int64_t more = span < 15000 ? span : 15000;
            assert(tried[1].end >= tried[1].at + more - 100 && tried[1].end <= tried[1].at + more);
            assert(steps[i].ret != 0 || c.deadline_ms > tried[1].at + span - 100); // then all of it for the answer
        } else
            assert(c.deadline_ms == end);
        assert(other_until <= tls_now_ms() + OTHER_WAY_MS);
        tls_close(&c);
    }
    pretend = 0;
}

static void hosts(void)
{
    assert(discord_host("discord.com") && discord_host("remote-auth-gateway.discord.gg") && discord_host("cdn.discordapp.com") &&
           discord_host("india123.discord.media"));
    assert(!discord_host("notdiscord.com") && !discord_host("discord.com.example.org") && !discord_host("github.com") &&
           !discord_host("com") && !discord_host(""));
}

static int asked, stop_now;
static int count_asking(void *unused)
{
    (void)unused;
    asked++;
    return stop_now;
}

// A network that lets nobody ask Cloudflare or Google: one host waits for them, the next ones do not.
static void quiet(void)
{
    struct in_addr at[10];
    stop_now = 1;
    assert(doh_lookup("discord.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && asked > 0 && doh_quiet == 0); // called off: says nothing
    stop_now = 0;
    assert(doh_lookup("discord.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && doh_quiet == 0); // hardly any time: neither
    fair_ms = 0;
    doh_answered = tls_now_ms() + 1000; // another lookup got an answer meanwhile
    assert(doh_lookup("discord.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && doh_quiet == 0);
    doh_answered = 0;
    assert(doh_lookup("discord.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && doh_quiet > tls_now_ms());
    asked = 0;
    assert(doh_lookup("cdn.discordapp.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && asked == 0);
    doh_quiet = tls_now_ms() - 1; // a minute later
    assert(doh_lookup("cdn.discordapp.com", at, tls_now_ms() + 2, count_asking, NULL) == 0 && asked > 0);
    doh_quiet = 0;
    fair_ms = 6000;
}

static void answers(void)
{
    struct in_addr at[10];
    const char *good = "{\"Status\":0,\"Answer\":[{\"name\":\"x\",\"type\":5,\"data\":\"other.example.\"},"
                       "{\"type\":1,\"data\":\"162.159.128.233\"},{\"type\":1,\"data\": \"162.159.137.232\"}]}";
    assert(doh_parse(good, at) == 2 && at[0].s_addr == inet_addr("162.159.128.233") &&
           at[1].s_addr == inet_addr("162.159.137.232"));
    assert(doh_parse("", at) == 0 && doh_parse("\"data\":\"999.1.1.1\"", at) == 0 && doh_parse("\"data\":\"1.2.3.4", at) == 0);
    char many[1024] = "";
    for (int i = 0; i < 20; i++)
        strcat(many, "\"data\":\"1.2.3.4\",");
    assert(doh_parse(many, at) == 10);
}

// The first message goes out as two whole records, the name in neither; joined they are the message again.
static void split(void)
{
    int s[2];
    unsigned char hello[600], out[700];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    static const char *const names[] = {"discord.com", "remote-auth-gateway.discord.gg", "a.b.discord.media"};
    for (int i = 0; i < 6; i++) {
        const char *name = names[i % 3];
        const size_t n = strlen(name), place = i < 3 ? 6 : 600 - n;
        memset(hello, 'a', sizeof hello);
        hello[0] = 22, hello[1] = 3, hello[2] = 1, hello[3] = 595 >> 8, hello[4] = 595 & 255, hello[5] = 1;
        memcpy(hello + place, name, n);
        tls_conn c = {.net.fd = s[0], .wake_fd = -1, .split = name};
        assert(hello_bio_send(&c, hello, sizeof hello) == (int)sizeof hello && block_cuts == 0);
        assert(read(s[1], out, sizeof out) == 605);
        const size_t a = (size_t)out[3] << 8 | out[4], b = (size_t)out[5 + a + 3] << 8 | out[5 + a + 4];
        assert(a > 0 && b > 0 && a + b == 595 && memcmp(out + 5 + a, hello, 3) == 0);
        assert(memcmp(out + 5, hello + 5, a) == 0 && memcmp(out + 10 + a, hello + 5 + a, b) == 0);
    }
    // After the hello nothing is cut: an encrypted record may have the hello's number in the same place.
    unsigned char later[50] = {22, 3, 3, 0, 45, 16};
    tls_conn done = {.net.fd = s[0], .wake_fd = -1, .split = "discord.com"};
    for (int i = 0; i < 2; i++, later[5] = 1) {
        assert(hello_bio_send(&done, later, sizeof later) == (int)sizeof later);
        assert(read(s[1], out, sizeof out) == (ssize_t)sizeof later && memcmp(out, later, sizeof later) == 0);
    }
    tls_conn c = {.net.fd = s[0], .wake_fd = -1};
    assert(hello_bio_send(&c, hello, sizeof hello) < 0 && block_cuts == 1); // the usual way is cut
    close(s[0]);
    close(s[1]);
}

static int ask(const char *host, int64_t ms)
{
    tls_conn c;
    char reply[64] = "";
    const int64_t from = tls_now_ms();
    int ret = tls_connect_deadline(&c, host, "443", ms ? from + ms : 0);
    if (ret == 0) {
        char head[256];
        int n = snprintf(head, sizeof head, "GET /api/v9/gateway HTTP/1.0\r\nHost: %s\r\nUser-Agent: Mozilla/5.0\r\n\r\n", host);
        assert(tls_write_all(&c, head, (size_t)n) == 0);
        assert(tls_read(&c, reply, sizeof reply - 1) > 9 && strncmp(reply, "HTTP/1.", 7) == 0);
        reply[strcspn(reply, "\r\n")] = 0;
    }
    tls_close(&c);
    printf("%s: %d after %d ms, way %d, cuts %d, false addresses %d: %s\n", host, ret, (int)(tls_now_ms() - from),
           other_until > tls_now_ms(), (int)block_cuts, (int)block_lookups, reply);
    return ret;
}

static void live(void)
{
    static const char *const names[] = {"discord.com", "remote-auth-gateway.discord.gg", "cdn.discordapp.com", "gateway.discord.gg"};
    assert(tls_global_init() == 0);
    for (int kind = 0; kind < 4; kind++) { // open, name cut, false address, both
        block_names = kind & 1;
        block_dns = kind >> 1;
        other_until = 0;
        memset(doh_cache, 0, sizeof doh_cache);
        printf("-- names cut: %d, false addresses: %d\n", block_names, block_dns);
        for (int i = 0; i < 4; i++)
            assert(ask(names[i], i ? 30000 : 12000) == 0);
        assert((other_until > tls_now_ms()) == (kind != 0));
    }
    block_dns = block_names = 0; // home again
    assert(ask("discord.com", 12000) == 0);
    for (unsigned i = 0; i < DOH_SERVERS; i++) {
        struct in_addr at[10];
        int n = doh_ask(i, "discord.com", at, tls_now_ms() + 5000, NULL, NULL);
        printf("%s gives %d addresses\n", doh_servers[i].ip, n);
        assert(n > 0);
    }
    assert(ask("api.github.com", 6000) == 0);
}

int main(int argc, char **argv)
{
    hosts();
    answers();
    quiet();
    split();
    order();
    if (argc > 1 && !strcmp(argv[1], "live"))
        live();
    puts("tls unblock ok");
    return 0;
}
