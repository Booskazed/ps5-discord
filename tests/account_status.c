// SPDX-License-Identifier: AGPL-3.0-or-later
// Saving your Discord status (src/account_status.c) against a made-up Discord: only the status may
// change, whatever else is in the settings; when in doubt nothing is written, and never "saved".
#include <assert.h>
#include <stdarg.h>
#include "../src/account_status.c"

static char logged[4096];
void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const size_t n = strlen(logged);
    vsnprintf(logged + n, sizeof logged - n, fmt, ap);
    va_end(ap);
}

typedef struct {
    uint8_t *data;
    size_t len;
} bytes;

static void add(bytes *b, const void *p, size_t n)
{
    b->data = realloc(b->data, b->len + n + 1);
    assert(b->data);
    if (n)
        memcpy(b->data + b->len, p, n);
    b->len += n;
}
static void add_varint(bytes *b, uint64_t v)
{
    uint8_t t[10];
    add(b, t, (size_t)(put_varint(t, v) - t));
}
static void add_number(bytes *b, unsigned field_number, uint64_t v)
{
    add_varint(b, field_number << 3 | WIRE_VARINT);
    add_varint(b, v);
}
static void add_fixed64(bytes *b, unsigned field_number, uint64_t v)
{
    add_varint(b, field_number << 3 | WIRE_64);
    add(b, &v, 8);
}
static void add_bytes(bytes *b, unsigned field_number, const void *p, size_t n)
{
    add_varint(b, (uint64_t)field_number << 3 | WIRE_BYTES);
    add_varint(b, n);
    add(b, p, n);
}
static void add_group(bytes *b, unsigned field_number, bytes *group)
{
    add_bytes(b, field_number, group->data, group->len);
    free(group->data);
    *group = (bytes){0};
}

static char SECRET[] = "a custom text nobody may read";

static void add_status(bytes *group, const char *status)
{
    bytes box = {0};
    add_bytes(&box, 1, status, strlen(status));
    add_group(group, STATUS, &box);
}
// Everything of the group but the status and its times, in the order it has to come back.
static void add_others(bytes *group)
{
    bytes custom = {0}, show = {0};
    add_bytes(&custom, 1, SECRET, strlen(SECRET));
    add_fixed64(&custom, 4, 1800000000000); // the custom status has an end time of its own
    add_group(group, 2, &custom);
    add_number(&show, 1, 0);
    add_group(group, 3, &show);
    add_number(group, 900, 77); // fields this code does not know
    add_bytes(group, 901, "\0\xff", 2);
    const uint32_t odd = 0xdeadbeef;
    add_varint(group, 902 << 3 | WIRE_32);
    add(group, &odd, 4);
}
static void add_versions(bytes *all, uint32_t version)
{
    bytes v = {0};
    add_number(&v, 1, 14);
    add_number(&v, DATA_VERSION, version);
    add_group(all, VERSIONS, &v);
}
static bytes settings(const char *status, uint32_t version, int timed)
{
    bytes all = {0}, group = {0};
    add_versions(&all, version);
    add_bytes(&all, 13, "appearance", 10);
    if (timed)
        add_fixed64(&group, STATUS_EXPIRES, 1790000000000);
    add_status(&group, status);
    if (timed) {
        bytes created = {0};
        add_number(&created, 1, 1780000000000);
        add_group(&group, STATUS_CREATED, &created);
    }
    add_others(&group);
    add_bytes(&all, 28, "labs", 4);
    add_group(&all, STATUS_GROUP, &group);
    return all;
}

static char *encode(const uint8_t *p, size_t n)
{
    size_t cap = n / 3 * 4 + 8, len;
    char *s = malloc(cap);
    assert(s && mbedtls_base64_encode((unsigned char *)s, cap, &len, p, n) == 0);
    return s;
}

// Discord: what it holds, and how it answers.
static struct {
    bytes all;
    int gets, patches;
    int get_status[4], patch_status; // 0: 200
    int stale;                       // so many writes find newer settings
    int lost;                        // the write counts, its answer never comes
    int ignored;                     // the write is not answered and does not count
    int stop_at;                     // this request is not sent: a newer pick
    char *sent;                      // the group of the last write, base64
} discord;

static void discord_is(bytes all)
{
    free(discord.all.data);
    free(discord.sent);
    memset(&discord, 0, sizeof discord);
    discord.all = all;
    logged[0] = 0;
}

static http_response text(int status, const char *b64, int out_of_date)
{
    const size_t cap = (b64 ? strlen(b64) : 0) + 80;
    http_response r = {.status = status, .body = malloc(cap)};
    assert(r.body);
    r.body_len = (size_t)(b64 ? snprintf(r.body, cap, "{\"settings\":\"%s\"%s}", b64, out_of_date ? ",\"out_of_date\":true" : "")
                              : snprintf(r.body, cap, "{\"message\":\"no\"}"));
    return r;
}

static uint32_t version_now(void)
{
    field v, n;
    span all = {discord.all.data, discord.all.data + discord.all.len};
    assert(only_field(all, VERSIONS, WIRE_BYTES, &v) == 1 && only_field(v.bytes, DATA_VERSION, WIRE_VARINT, &n) == 1);
    return (uint32_t)n.value;
}

// As the notes on Discord's settings say: a group that is sent takes the place of the old one.
static void apply(span sent, uint32_t version)
{
    field group, f;
    assert(only_field(sent, STATUS_GROUP, WIRE_BYTES, &group) == 1);
    assert(group.whole.at == sent.at && group.whole.end == sent.end); // no other group is ever sent
    bytes next = {0};
    span old = {discord.all.data, discord.all.data + discord.all.len};
    add_versions(&next, version);
    while (next_field(&old, &f) == 1)
        if (f.number != VERSIONS && f.number != STATUS_GROUP)
            add(&next, f.whole.at, (size_t)(f.whole.end - f.whole.at));
    add(&next, sent.at, (size_t)(sent.end - sent.at));
    free(discord.all.data);
    discord.all = next;
}

static http_response ask(void *ctx, const char *method, const char *json)
{
    (void)ctx;
    if (discord.stop_at && discord.gets + discord.patches + 1 == discord.stop_at)
        return (http_response){0};
    if (!strcmp(method, "GET")) {
        assert(!json);
        const int status = discord.get_status[discord.gets++ & 3];
        if (status < 0)
            return (http_response){.status = -1};
        char *b64 = encode(discord.all.data, discord.all.len);
        http_response r = text(status ? status : 200, status ? NULL : b64, 0);
        free(b64);
        return r;
    }
    assert(!strcmp(method, "PATCH"));
    discord.patches++;
    cJSON *in = cJSON_Parse(json);
    const char *b64 = cJSON_GetStringValue(cJSON_GetObjectItem(in, "settings"));
    const cJSON *version = cJSON_GetObjectItem(in, "required_data_version");
    assert(b64 && cJSON_IsNumber(version) && cJSON_GetArraySize(in) == 2);
    free(discord.sent);
    discord.sent = strdup(b64);
    http_response r;
    if (discord.stale > 0) { // changed elsewhere since the read: thrown away
        discord.stale--;
        const uint32_t now = version_now() + 1;
        SECRET[0] = (char)('A' + now % 26); // the custom status too
        free(discord.all.data);
        discord.all = settings("dnd", now, 0);
    }
    if (discord.patch_status || discord.ignored)
        r = discord.ignored ? (http_response){.status = -1} : text(discord.patch_status, NULL, 0);
    else {
        const int stale = version->valuedouble < version_now();
        if (!stale) {
            size_t cap;
            span sent;
            uint8_t *raw = decode(b64, &cap, &sent);
            assert(raw);
            apply(sent, version_now() + 1);
            free(raw);
        }
        char *all = encode(discord.all.data, discord.all.len);
        r = discord.lost ? (http_response){.status = -1} : text(200, all, stale);
        free(all);
    }
    cJSON_Delete(in);
    return r;
}

static const char *status_now(void)
{
    char *b64 = encode(discord.all.data, discord.all.len);
    const char *s = account_status_read(b64).status;
    free(b64);
    return s ? s : "-";
}

static account_status_result save(const char *status)
{
    account_status saved;
    const account_status_result r = account_status_save(status, ask, NULL, &saved);
    if (r == ACCOUNT_STATUS_SAVED)
        assert(!strcmp(saved.status, status) && !saved.timed && saved.version == version_now());
    // Only numbers and plain words in the log: no text of the settings, also not in base64.
    assert(!strstr(logged, SECRET) && !strstr(logged, "appearance"));
    for (const char *p = logged; *p; p += strcspn(p, " \n") ? strcspn(p, " \n") : 1)
        assert(strcspn(p, " \n") < 12);
    return r;
}

// Refused before anything is sent, and the settings are as they were.
static void refused(bytes all)
{
    uint8_t *before = malloc(all.len + 1);
    const size_t n = all.len;
    memcpy(before, all.data, n);
    discord_is(all);
    assert(save("invisible") == ACCOUNT_STATUS_FAILED && discord.patches == 0);
    assert(discord.all.len == n && memcmp(discord.all.data, before, n) == 0);
    free(before);
}

int main(void)
{
    // Only the status changes: the rest of its group comes back byte for byte, the other groups are
    // not sent. The end time of the old status goes, the custom status keeps its own.
    static const char *const all[] = {"online", "idle", "dnd", "invisible"};
    for (int timed = 0; timed < 2; timed++)
        for (int from = 0; from < 4; from++)
            for (int to = 0; to < 4; to++) {
                discord_is(settings(all[from], 41, timed));
                assert(save(all[to]) == ACCOUNT_STATUS_SAVED);
                assert(!strcmp(status_now(), all[to]));
                if (from == to && !timed) { // it is that already: nothing is written
                    assert(discord.patches == 0);
                    continue;
                }
                assert(discord.patches == 1 && discord.gets == 1 && version_now() == 42);
                bytes want = {0}, group = {0};
                add_versions(&want, 42);
                add_bytes(&want, 13, "appearance", 10);
                add_bytes(&want, 28, "labs", 4);
                add_status(&group, all[to]);
                add_others(&group);
                add_group(&want, STATUS_GROUP, &group);
                assert(want.len == discord.all.len && memcmp(want.data, discord.all.data, want.len) == 0);
                free(want.data);
            }

    // No status group yet: only the status is written.
    bytes b = {0}, g = {0};
    add_versions(&b, 7);
    add_bytes(&b, 13, "appearance", 10);
    discord_is(b);
    assert(save("invisible") == ACCOUNT_STATUS_SAVED && !strcmp(status_now(), "invisible"));
    assert(!strcmp(discord.sent, "Wg0KCwoJaW52aXNpYmxl")); // 5a 0d 0a 0b 0a 09 "invisible"

    // Not safe to change: twice the group, no version or two, a group of another type.
    b = settings("online", 3, 0);
    add_bytes(&b, STATUS_GROUP, "", 0);
    refused(b);
    b = settings("online", 3, 0);
    add_versions(&b, 4);
    refused(b);
    b = (bytes){0};
    add_status(&g, "online");
    add_group(&b, STATUS_GROUP, &g);
    refused(b);
    b = (bytes){0};
    add_versions(&b, 3);
    add_number(&b, STATUS_GROUP, 1);
    refused(b);

    // Cut off anywhere, or with a length that is too long: refused. The group is last, and a cut
    // right before it only makes settings without one.
    b = settings("online", 3, 1);
    const size_t full = b.len;
    field group;
    assert(only_field((span){b.data, b.data + b.len}, STATUS_GROUP, WIRE_BYTES, &group) == 1);
    const size_t start = (size_t)(group.whole.at - b.data);
    free(b.data);
    for (size_t n = start + 1; n < full; n++) {
        b = settings("online", 3, 1);
        b.len = n;
        refused(b);
    }
    b = settings("online", 3, 0);
    add(&b, "\xf2\x01\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01", 12); // a field of 2^64 - 1 bytes
    refused(b);
    b = settings("online", 3, 0);
    add(&b, "\x0b", 1); // the old "start group" type
    refused(b);
    b = settings("online", 3, 0);
    add(&b, "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", 12); // a number that never ends
    refused(b);
    b = settings("online", 3, 0);
    add(&b, "\xa0\x06\x80\x80\x80\x80\x80\x80\x80\x80\x80\x02", 12); // a number of more than 64 bits
    refused(b);

    // Any one byte wrong: never a crash (sanitizers), and what is sent is one whole group or nothing.
    for (size_t i = 0; i < full; i++)
        for (int bit = 0; bit < 8; bit++) {
            b = settings("online", 3, 1);
            b.data[i] ^= (uint8_t)(1 << bit);
            char *b64 = encode(b.data, b.len);
            size_t cap;
            account_status now;
            char *json = change(b64, "invisible", &cap, &now);
            cJSON *body = cJSON_Parse(json);
            assert(!json == !body);
            if (body) {
                span sent;
                field only;
                uint8_t *raw = decode(cJSON_GetStringValue(cJSON_GetObjectItem(body, "settings")), &cap, &sent);
                assert(raw && only_field(sent, STATUS_GROUP, WIRE_BYTES, &only) == 1);
                assert(only.whole.at == sent.at && only.whole.end == sent.end);
                now = status_of(sent);
                assert(is_picked(&now, "invisible"));
                free(raw);
            }
            cJSON_Delete(body);
            free(json);
            free(b64);
            free(b.data);
        }

    // Very large settings are fine up to what Discord takes, and refused above.
    char *big = calloc(1, SETTINGS_MAX);
    b = settings("online", 3, 0);
    add_bytes(&b, 50, big, SETTINGS_MAX / 4 * 3 - 4096);
    discord_is(b);
    assert(save("idle") == ACCOUNT_STATUS_SAVED && strlen(discord.sent) < 512);
    b = settings("online", 3, 0);
    add_bytes(&b, 50, big, SETTINGS_MAX);
    refused(b);
    free(big);

    // Changed elsewhere between the read and the write: read again, at most three times.
    discord_is(settings("online", 3, 0));
    discord.stale = 2;
    assert(save("invisible") == ACCOUNT_STATUS_SAVED && discord.patches == 3 && discord.gets == 3);
    assert(!strcmp(status_now(), "invisible"));
    g = (bytes){0}; // and with the custom status of the last read, not of the first
    add_status(&g, "invisible");
    add_others(&g);
    field last;
    assert(only_field((span){discord.all.data, discord.all.data + discord.all.len}, STATUS_GROUP, WIRE_BYTES, &last) == 1);
    assert((size_t)(last.bytes.end - last.bytes.at) == g.len && memcmp(last.bytes.at, g.data, g.len) == 0);
    free(g.data);
    discord_is(settings("online", 3, 0));
    discord.stale = 9;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 3);
    assert(!strcmp(status_now(), "dnd"));

    // The same, and then no more answer: "nothing was changed" would be a guess.
    discord_is(settings("online", 3, 0));
    discord.stale = 1;
    discord.get_status[1] = -1;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 1);

    // Sent, but no answer: looked up, not guessed.
    discord_is(settings("online", 3, 0));
    discord.lost = 1;
    assert(save("invisible") == ACCOUNT_STATUS_SAVED && discord.patches == 1 && discord.gets == 2);
    discord_is(settings("online", 3, 0));
    discord.ignored = 1;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 1 && discord.gets == 2);
    discord_is(settings("invisible", 3, 1)); // still the one that ends by itself: that is not it
    discord.ignored = 1;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 1);
    discord_is(settings("online", 3, 0));
    discord.lost = 1;
    discord.get_status[1] = -1;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 1);
    discord_is(settings("online", 3, 0));
    discord.patch_status = 502;
    discord.get_status[1] = 502;
    assert(save("invisible") == ACCOUNT_STATUS_UNCONFIRMED && discord.patches == 1);

    // Refused by Discord, too many requests, or no answer to the read: not saved, and not tried again.
    static const int no[] = {400, 401, 403, 429};
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) {
        discord_is(settings("online", 3, 0));
        discord.patch_status = no[i];
        assert(save("invisible") == ACCOUNT_STATUS_FAILED && discord.patches == 1 && discord.gets == 1);
        discord_is(settings("online", 3, 0));
        discord.get_status[0] = no[i];
        assert(save("invisible") == ACCOUNT_STATUS_FAILED && discord.patches == 0 && discord.gets == 1);
    }
    discord_is(settings("online", 3, 0));
    discord.get_status[0] = -1;
    assert(save("invisible") == ACCOUNT_STATUS_FAILED && discord.patches == 0);

    // A newer pick came: stopped before the read, before the write, and before looking it up.
    for (int at = 1; at <= 3; at++) {
        discord_is(settings("online", 3, 0));
        discord.stop_at = at;
        discord.lost = 1;
        assert(save("invisible") == ACCOUNT_STATUS_DROPPED && discord.patches == (at == 3));
    }

    assert(!account_status_read(NULL).status && !account_status_read("").status && !account_status_read("no base64!").status);
    assert(!account_status_known(NULL) && !account_status_known("offline") && !account_status_known("onlin"));
    assert(!strcmp(account_status_known("dnd"), "dnd"));
    discord_is((bytes){0});
    puts("account status: only the status changes, nothing odd is written, no false \"saved\"");
    return 0;
}
