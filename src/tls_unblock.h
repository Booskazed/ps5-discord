// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Some internet providers block Discord (Turkey since October 2024). Measured there: discord.com gets a false
// address, or the connection is cut once its name is read in the first TLS message, which is not encrypted yet.
// So Discord's hosts have a second way: ask for the address over HTTPS, and send that first message in two
// parts with the name cut in half. The usual way comes first and keeps all its time; only when it has failed is the
// second one tried. If that works, it comes first for ten minutes: an outage ends, too. Certificates are checked
// the same in both.
#define OTHER_WAY_MS (10 * 60 * 1000)
#ifndef CONNECT_WAY
#define CONNECT_WAY connect_way
#endif

static _Atomic int64_t other_until; // so long Discord's connections start with the second way

static int discord_host(const char *host)
{
    static const char *const names[] = {"discord.com", "discord.gg", "discordapp.com", "discordapp.net", "discord.media"};
    const size_t len = strlen(host);
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        const size_t n = strlen(names[i]);
        if (len >= n && strcmp(host + len - n, names[i]) == 0 && (len == n || host[len - n - 1] == '.'))
            return 1;
    }
    return 0;
}

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len);

static int send_all(tls_conn *c, const unsigned char *p, size_t len)
{
    while (len > 0) {
        int n = tls_bio_send(c, p, len);
        if (n <= 0)
            return n < 0 ? n : MBEDTLS_ERR_NET_SEND_FAILED;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

// buf starts with a ClientHello record: it goes out as two records split inside the name, its first byte in a packet of its own.
static int send_split_hello(tls_conn *c, const unsigned char *buf, size_t len)
{
    const char *word = strstr(c->split, "discord") ? "discord" : c->split; // what a filter looks for
    const size_t end = 5 + ((size_t)buf[3] << 8 | buf[4]), n = strlen(word);
    unsigned char part[2048];
    if (end > len || end - 5 < 2 || end > sizeof part)
        return tls_bio_send(c, buf, len);
    size_t cut = 5 + (end - 5) / 2;
    for (size_t i = 5; i + n <= end; i++)
        if (memcmp(buf + i, word, n) == 0) {
            cut = i + n / 2;
            break;
        }
    int on = 1, r;
    setsockopt(c->net.fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on); // else both could share a packet
    memcpy(part, buf, cut);
    part[3] = (unsigned char)((cut - 5) >> 8);
    part[4] = (unsigned char)(cut - 5);
    if ((r = send_all(c, part, 1)) != 0 || (r = send_all(c, part + 1, cut - 1)) != 0) // some read only the first packet
        return r;
    memcpy(part, buf, 3);
    part[3] = (unsigned char)((end - cut) >> 8);
    part[4] = (unsigned char)(end - cut);
    memcpy(part + 5, buf + cut, end - cut);
    if ((r = send_all(c, part, 5 + end - cut)) != 0 || (r = send_all(c, buf + end, len - end)) != 0)
        return r;
    return (int)len;
}

static int hello_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    tls_conn *c = ctx;
    if (c->split && len > 6 && buf[0] == 22) {
        if (buf[5] == 1)
            return send_split_hello(c, buf, len);
        c->split = NULL; // the hello is through: what comes now may be encrypted, and a 1 there means nothing
    }
    return tls_bio_send(c, buf, len);
}

static int connect_once(tls_conn *c, const char *host, const char *port, int64_t deadline_ms, tls_cancel_fn cancel,
                        void *ctx, const struct in_addr *at, int n_at, int split);

// The IPv4 addresses in a DNS answer as JSON (Google's and Cloudflare's format).
static int doh_parse(const char *p, struct in_addr out[10])
{
    int n = 0;
    while (n < 10 && (p = strstr(p, "\"data\":")) != NULL) {
        char ip[16];
        int used = 0;
        p += 7;
        if (sscanf(p, " \"%15[0-9.]\"%n", ip, &used) == 1 && used && inet_pton(AF_INET, ip, &out[n]) == 1)
            n++;
    }
    return n;
}

static struct { char host[256]; struct in_addr at[10]; int n; int64_t until; } doh_cache[16];
static pthread_mutex_t doh_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic unsigned doh_first; // the server that answered last
static _Atomic int64_t doh_quiet;  // none answered: not asked again until then, or each new host would wait for them
static _Atomic int64_t doh_answered; // when one last did
#define DOH_QUIET_MS 60000
#ifndef DOH_FAIR_MS
#define DOH_FAIR_MS 6000 // time for one of each provider; less says nothing about them: the caller had no time left
#endif

static const struct { const char *ip, *name, *path; } doh_servers[] = {
    {"1.1.1.1", "cloudflare-dns.com", "/dns-query"}, {"8.8.8.8", "dns.google", "/resolve"},
    {"1.0.0.1", "cloudflare-dns.com", "/dns-query"}, {"8.8.4.4", "dns.google", "/resolve"}};
enum { DOH_SERVERS = sizeof doh_servers / sizeof *doh_servers };

static int doh_ask(unsigned i, const char *host, struct in_addr out[10], int64_t end, tls_cancel_fn cancel, void *ctx)
{
    struct in_addr server;
    char text[8192];
    size_t used = 0;
    tls_conn c;
    inet_pton(AF_INET, doh_servers[i].ip, &server);
    int n = snprintf(text, sizeof text, "GET %s?name=%s&type=A HTTP/1.0\r\nHost: %s\r\nAccept: application/dns-json\r\n\r\n",
                     doh_servers[i].path, host, doh_servers[i].name);
    int ok = connect_once(&c, doh_servers[i].name, "443", end, cancel, ctx, &server, 1, 1) == 0 &&
             tls_write_all(&c, text, (size_t)n) == 0;
    while (ok && used < sizeof text - 1 && (n = tls_read(&c, text + used, sizeof text - 1 - used)) > 0)
        used += (size_t)n;
    tls_close(&c);
    text[ok ? used : 0] = 0;
    return strncmp(text, "HTTP/1.", 7) == 0 && strncmp(text + 8, " 200", 4) == 0 ? doh_parse(text, out) : 0;
}

static int doh_lookup(const char *host, struct in_addr out[10], int64_t deadline_ms, tls_cancel_fn cancel, void *ctx)
{
    int n = 0;
    unsigned slot = 0;
    pthread_mutex_lock(&doh_lock);
    for (unsigned i = 0; i < 16 && !n; i++)
        if (doh_cache[i].until > tls_now_ms() && strcmp(doh_cache[i].host, host) == 0)
            memcpy(out, doh_cache[i].at, sizeof doh_cache[i].at), n = doh_cache[i].n;
    pthread_mutex_unlock(&doh_lock);
    if (n || strlen(host) >= sizeof doh_cache[0].host || host[strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")] || doh_quiet > tls_now_ms())
        return n;
    const int64_t start = tls_now_ms();
    int64_t end = start + CONNECT_MS;
    if (deadline_ms > 0 && tls_now_ms() + (deadline_ms - tls_now_ms()) / 2 < end) // the connection needs time, too
        end = tls_now_ms() + (deadline_ms - tls_now_ms()) / 2;
    const unsigned first = doh_first;
    for (unsigned i = 0; i < DOH_SERVERS && !n && !(cancel && cancel(ctx)); i++) {
        const int64_t left = end - tls_now_ms();
        if (left <= 0)
            break;
        const unsigned s = (first + i) % DOH_SERVERS;
        if ((n = doh_ask(s, host, out, tls_now_ms() + (left < 3000 ? left : 3000), cancel, ctx)) > 0) {
            doh_first = s;
            doh_answered = tls_now_ms();
            doh_quiet = 0;
        }
    }
    if (!n) {
        if (!(cancel && cancel(ctx)) && tls_now_ms() - start >= DOH_FAIR_MS && doh_answered < start) // not when another lookup got through
            doh_quiet = tls_now_ms() + DOH_QUIET_MS;
        return 0;
    }
    pthread_mutex_lock(&doh_lock);
    for (unsigned i = 1; i < 16; i++) // the oldest
        if (doh_cache[i].until < doh_cache[slot].until)
            slot = i;
    snprintf(doh_cache[slot].host, sizeof doh_cache[slot].host, "%s", host);
    memcpy(doh_cache[slot].at, out, sizeof doh_cache[slot].at);
    doh_cache[slot].n = n;
    doh_cache[slot].until = tls_now_ms() + 300000;
    pthread_mutex_unlock(&doh_lock);
    return n;
}

static int connect_way(int way, tls_conn *c, const char *host, const char *port, int64_t deadline_ms,
                       tls_cancel_fn cancel, void *ctx, int dns_failed)
{
    struct in_addr at[10] = {{0}};
    int n = way ? doh_lookup(host, at, deadline_ms, cancel, ctx) : 0;
    if (dns_failed && !n) { // the system's lookup has just failed: not once more
        memset(c, 0, sizeof *c);
        mbedtls_net_init(&c->net);
        mbedtls_ssl_init(&c->ssl);
        return MBEDTLS_ERR_NET_UNKNOWN_HOST;
    }
    return connect_once(c, host, port, deadline_ms, cancel, ctx, at, n, way); // no answer: the system's address
}

// The second try adds 15 s at most while nothing answers. Once it is connected, the caller gets all of its time
// again, as the deadline in c.
static int connect_discord(tls_conn *c, const char *host, const char *port, int64_t deadline_ms, tls_cancel_fn cancel,
                           void *ctx)
{
    const int64_t start = tls_now_ms(), span = deadline_ms - start;
    const int first = other_until > start;
    const int ret = CONNECT_WAY(first, c, host, port, deadline_ms, cancel, ctx, 0);
    if (ret == 0 || (cancel && cancel(ctx)) || (deadline_ms > 0 && span <= 0))
        return ret;
    const int dns_failed = c->dns_failed, date = c->cert_date_invalid;
    tls_close(c);
    const int64_t end = deadline_ms > 0 ? tls_now_ms() + (span < 15000 ? span : 15000) : deadline_ms;
    if (CONNECT_WAY(!first, c, host, port, end, cancel, ctx, dns_failed) == 0) {
        if (deadline_ms > 0)
            c->deadline_ms = tls_now_ms() + span;
        other_until = first ? 0 : tls_now_ms() + OTHER_WAY_MS;
        LOG("tls: %s answers %s", host, first ? "the usual way again" : "only the other way: an outage, or this network blocks Discord");
        return 0;
    }
    c->dns_failed |= dns_failed; // neither works: the first one's error is the one to show
    c->cert_date_invalid |= date;
    return ret;
}
