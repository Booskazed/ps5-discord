// Host self-checks for the pure parts: websocket framing and zlib-stream reassembly.
// make test
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <zlib.h>

#include <stdlib.h>
#include <unistd.h>

#include <cJSON.h>

#include "../src/chat.h"
#include "../src/gateway.h"
#include "../src/http.h"
#include "../src/overlay.h"
#include "../src/png_circle.h"
#include "../src/ratelimit.h"
#include "../src/status.h"
#include "../src/resample.h"
#include "../src/voice.h"
#include "../src/video_rx.h"
#include "../src/voice_audio.h"
#include "../src/voice_proto.h"
#include "../src/web.h"
#include "../src/ws.h"
#include "../src/zstream.h"

// Account generations survive missed starting/login observations. Normal gateway
// reconnect/READY state changes must not look like another account.
static double status_session_value(void)
{
    char *body = status_json(0, NULL);
    cJSON *j = cJSON_Parse(body);
    cJSON *session = cJSON_GetObjectItemCaseSensitive(j, "session");
    assert(cJSON_IsNumber(session));
    double value = session->valuedouble;
    cJSON_Delete(j);
    free(body);
    return value;
}

static void test_status_session(void)
{
    double before = status_session_value();
    status_session_begin(); // first sign-in
    assert(status_session_value() == before + 1);
    status_state("connecting");
    status_state("ready");
    assert(status_session_value() == before + 1);
    status_state("connecting"); // normal reconnect, including a fresh READY
    status_state("ready");
    assert(status_session_value() == before + 1);
    status_session_unsaved();
    status_note(NULL); // gateway clears sign-in notes
    char *unsaved = status_json(0, NULL);
    cJSON *warning = cJSON_Parse(unsaved);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(warning, "session_unsaved")));
    cJSON_Delete(warning);
    free(unsaved);
    status_session_begin(); // switch away
    status_state("ready");
    status_session_begin(); // switch back to the same Discord account
    status_state("ready");
    assert(status_session_value() == before + 3);
    status_session_begin(); // rejected token: sign in again on the same console user
    assert(status_session_value() == before + 4);
    char *body = status_json(0, NULL);
    cJSON *j = cJSON_Parse(body);
    assert(!cJSON_GetObjectItem(j, "session_unsaved"));
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "starting") == 0);
    cJSON_Delete(j);
    free(body);
}

static void test_ws_frame(void)
{
    unsigned char out[300];
    // RFC 6455 5.7 example: "Hello", mask 37 fa 21 3d
    size_t n = ws_frame(out, WS_TEXT, "Hello", 5, 0x37fa213d);
    const unsigned char want[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
    assert(n == sizeof want && memcmp(out, want, n) == 0);

    char big[200] = {0};
    n = ws_frame(out, WS_BINARY, big, sizeof big, 0);
    assert(n == 4 + 4 + sizeof big && out[1] == (0x80 | 126) && out[2] == 0 && out[3] == 200);
}

// Compress messages like the gateway does: one deflate stream, sync flush per message.
static size_t pack(z_stream *z, const char *msg, unsigned char *out, size_t cap)
{
    z->next_in = (Bytef *)msg;
    z->avail_in = (uInt)strlen(msg);
    z->next_out = out;
    z->avail_out = (uInt)cap;
    assert(deflate(z, Z_SYNC_FLUSH) == Z_OK);
    return cap - z->avail_out;
}

static void test_zstream(void)
{
    z_stream d = {0};
    assert(deflateInit(&d, Z_DEFAULT_COMPRESSION) == Z_OK);
    zstream s;
    assert(zstream_init(&s) == 0);
    unsigned char buf[4096];

    const char *a = "{\"op\":10,\"d\":{\"heartbeat_interval\":41250}}";
    size_t n = pack(&d, a, buf, sizeof buf);
    assert(zstream_feed(&s, buf, n) == 1 && strcmp(s.out, a) == 0);

    // Second message split across two websocket messages: shared context, partial first.
    const char *b = "{\"op\":0,\"t\":\"READY\",\"s\":1,\"d\":{}}";
    n = pack(&d, b, buf, sizeof buf);
    assert(zstream_feed(&s, buf, n - 3) == 0);
    assert(zstream_feed(&s, buf + n - 3, 3) == 1 && strcmp(s.out, b) == 0);

    // Output larger than one 64 KiB step.
    static char large[200000];
    for (size_t i = 0; i < sizeof large - 1; i++)
        large[i] = 'a' + (char)(i * 7 % 26);
    static unsigned char packed[300000];
    n = pack(&d, large, packed, sizeof packed);
    assert(zstream_feed(&s, packed, n) == 1 && s.out_len == strlen(large) && strcmp(s.out, large) == 0);

    zstream_free(&s);
    deflateEnd(&d);
}

static void test_chat_premium(void)
{
    chat_reset();
    assert(chat_premium_type() == -1);
    const char *values[] = {"0", "1", "2", "3", "99", "null", "\"2\"", "1.5", "1e30"};
    const int expected[] = {0, 1, 2, 3, 99, -1, -1, -1, -1};
    for (unsigned i = 0; i < sizeof values / sizeof *values; i++) {
        cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"1\"}}");
        cJSON *user = cJSON_GetObjectItem(ready, "user");
        cJSON_AddItemToObject(user, "premium_type", cJSON_Parse(values[i]));
        chat_dispatch("READY", ready);
        assert(chat_premium_type() == expected[i]);
        // A new READY without premium_type must not retain the old subscription.
        cJSON_DeleteItemFromObject(user, "premium_type");
        chat_dispatch("READY", ready);
        assert(chat_premium_type() == -1);
        cJSON_AddNumberToObject(user, "premium_type", 2);
        chat_dispatch("READY", ready);
        assert(chat_premium_type() == 2);
        chat_reset();
        assert(chat_premium_type() == -1);
        cJSON_Delete(ready);
    }
}

static void test_chat(void)
{
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},"
        "\"users\":[{\"id\":\"2\",\"username\":\"bob\",\"global_name\":\"Bob\"}],"
        "\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"G\",\"owner_id\":\"9\"},"
        "\"roles\":[{\"id\":\"10\",\"permissions\":\"3072\"},{\"id\":\"16\",\"permissions\":\"0\"}],"
        "\"channels\":["
        "{\"id\":\"11\",\"name\":\"general\",\"type\":0,\"position\":0},"
        "{\"id\":\"12\",\"name\":\"Voice\",\"type\":2,\"position\":1},"
        "{\"id\":\"13\",\"name\":\"staff\",\"type\":0,\"permission_overwrites\":"
        "[{\"id\":\"10\",\"type\":0,\"allow\":\"0\",\"deny\":\"1024\"}]},"
        "{\"id\":\"14\",\"name\":\"news\",\"type\":5,\"permission_overwrites\":"
        "[{\"id\":\"10\",\"type\":0,\"allow\":\"0\",\"deny\":\"2048\"}]},"
        "{\"id\":\"15\",\"name\":\"club\",\"type\":0,\"permission_overwrites\":"
        "[{\"id\":\"10\",\"type\":0,\"allow\":\"0\",\"deny\":\"1024\"},"
        "{\"id\":\"16\",\"type\":0,\"allow\":\"1024\",\"deny\":\"0\"}]}]}],"
        "\"merged_members\":[[{\"user_id\":\"1\",\"roles\":[\"16\"]}]],"
        "\"private_channels\":[{\"id\":\"20\",\"type\":1,\"recipient_ids\":[\"2\"]}]}");
    cJSON_AddItemToObject(ready, "read_state", cJSON_Parse(
        "{\"entries\":[{\"id\":\"11\"},{\"id\":\"20\",\"mention_count\":null},"
        "{\"id\":\"14\",\"mention_count\":3}]}"));
    cJSON_AddItemToObject(ready, "sessions", cJSON_Parse(
        "[{\"session_id\":\"ps5\",\"status\":\"unknown\"},{\"session_id\":\"pc\",\"status\":\"dnd\"}]"));
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    // Your own status: Discord's "all" session wins, one that only says "unknown" changes nothing.
    assert(chat_own_status() == 'd');
    static const struct { const char *sessions; char want; } own[] = {
        {"[{\"session_id\":\"pc\",\"status\":\"online\"},{\"session_id\":\"all\",\"status\":\"idle\"}]", 'i'},
        {"[{\"session_id\":\"ps5\",\"status\":\"unknown\"}]", 'i'}, {"[]", 'i'},
        {"[{\"session_id\":\"a\",\"status\":\"\"},{\"session_id\":\"b\",\"status\":\"idle\"},{\"session_id\":\"c\",\"status\":\"online\"}]", 'o'},
        {"[{\"session_id\":\"ps5\",\"status\":\"invisible\"}]", 'n'},
        {"[{\"session_id\":\"ps5\",\"status\":\"online\"}]", 'o'}};
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) {
        cJSON *sessions = cJSON_Parse(own[i].sessions);
        chat_dispatch("SESSIONS_REPLACE", sessions);
        cJSON_Delete(sessions);
        assert(chat_own_status() == own[i].want);
    }
    // R20-17: current server text targets, permission/category filtering, DM fallback, pages.
    chat_target destinations[4];int target_total = 0;
    int nt = chat_target_page("12", "", 0, destinations, 4, &target_total);
    assert(nt == 4 && target_total == 4);
    assert(!strcmp(destinations[0].chan, "11") && !strcmp(destinations[0].title, "#general"));
    assert(destinations[1].readonly && !strcmp(destinations[1].chan, "14"));
    assert(!strcmp(destinations[2].chan, "15") && !strcmp(destinations[3].title, "Bob"));
    nt = chat_target_page("20", "12", 3, destinations, 1, &target_total);
    assert(nt == 1 && target_total == 4 && !strcmp(destinations[0].chan, "20"));
    assert(chat_target_page("12", "", 4, destinations, 4, &target_total) == 0);
    assert(chat_target_page("12", "", -1, destinations, 4, &target_total) == 0);
    const char *bad_ids[] = {"", "bad/id", "123456789012345678901234"};
    for (size_t i = 0; i < sizeof bad_ids / sizeof *bad_ids; i++) {
        cJSON *channel = cJSON_CreateObject();
        cJSON_AddStringToObject(channel, "id", bad_ids[i]);cJSON_AddStringToObject(channel, "guild_id", "10");
        cJSON_AddStringToObject(channel, "name", "Malformed");cJSON_AddNumberToObject(channel, "type", 0);
        chat_dispatch("CHANNEL_CREATE", channel);cJSON_Delete(channel);
    }
    nt = chat_target_page("12", "", 0, destinations, 4, &target_total);
    assert(nt == 4 && target_total == 4);
    // Someone passes through voice: remembered, then nobody refers to them any more.
    const long v0 = chat_tree_version();
    cJSON *vs = cJSON_Parse("{\"user_id\":\"7\",\"channel_id\":\"12\",\"guild_id\":\"10\","
                            "\"member\":{\"user\":{\"id\":\"7\",\"username\":\"passerby\"}}}");
    chat_dispatch("VOICE_STATE_UPDATE", vs);
    cJSON_ReplaceItemInObject(vs, "channel_id", cJSON_CreateNull());
    chat_dispatch("VOICE_STATE_UPDATE", vs);
    cJSON_Delete(vs);
    assert(v0 > 0 && chat_tree_version() == v0 + 2); // each change moves the version (/api/chat?v=)
    cJSON *typing = cJSON_Parse("{\"channel_id\":\"11\",\"guild_id\":\"10\",\"user_id\":\"2\"}");
    chat_dispatch("TYPING_START", typing);    // nothing the tree holds: no new version
    chat_dispatch("PRESENCE_UPDATE", typing); // a server member's status: not kept either
    cJSON_Delete(typing);
    assert(chat_tree_version() == v0 + 2);
    char *t = chat_tree_json();
    assert(!strstr(t, "passerby")); // pruned: not a friend, DM recipient or in voice
    char vs_text[48];
    snprintf(vs_text, sizeof vs_text, "\"version\":%ld", v0 + 2);
    assert(strstr(t, vs_text));
    assert(t && strstr(t, "\"name\":\"G\"") && strstr(t, "general"));
    assert(strstr(t, "\"rooms\":[{\"id\":\"12\"")); // voice channels become rooms
    assert(strstr(t, "\"global_name\":\"Bob\"")); // DM recipients land in users
    assert(!strstr(t, "staff"));                       // denied VIEW_CHANNEL: hidden
    assert(strstr(t, "\"club\""));                    // a role of ours allows it back
    assert(strstr(strstr(t, "\"news\""), "\"can_send\":false")); // read-only
    assert(strstr(strstr(t, "\"general\""), "\"can_send\":true"));
    cJSON *decoded = cJSON_Parse(t);
    cJSON *reads = cJSON_GetObjectItem(decoded, "reads");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(reads, "11"), "mentions")) == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(reads, "20"), "mentions")) == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(reads, "14"), "mentions")) == 3);
    cJSON_Delete(decoded);
    free(t);

    cJSON *m = cJSON_Parse("{\"id\":\"30\",\"channel_id\":\"11\",\"content\":\"hi\","
                           "\"author\":{\"id\":\"2\",\"username\":\"bob\",\"email\":\"x\"}}");
    chat_dispatch("MESSAGE_CREATE", m);
    cJSON_Delete(m);
    char *e = chat_events_json(0, 0);
    assert(e && strstr(e, "\"next\":1") && strstr(e, "\"content\":\"hi\"") && !strstr(e, "email"));
    free(e);
    e = chat_events_json(1, 0);
    assert(e && strstr(e, "\"events\":[]"));
    free(e);
    time_t before = time(NULL);
    e = chat_events_json(1, 1000); // nothing new: the long poll waits, then answers empty
    assert(e && strstr(e, "\"events\":[]") && time(NULL) - before >= 1);
    free(e);
    e = chat_events_json(99, 5000); // past the end (core restarted): answers at once
    assert(e && time(NULL) - before <= 3);
    free(e);
    t = chat_tree_json();
    assert(strstr(t, "\"last_message_id\":\"30\"")); // the channel moved to the top
    free(t);

    cJSON *g = cJSON_Parse("{\"id\":\"40\",\"name\":\"New\",\"owner_id\":\"1\",\"members\":[{\"user\":{\"id\":\"1\"},"
                           "\"roles\":[]}],\"channels\":[{\"id\":\"41\",\"name\":\"lobby\",\"type\":0}]}");
    chat_dispatch("GUILD_CREATE", g);
    t = chat_tree_json();
    assert(strstr(t, "\"name\":\"New\"") && strstr(t, "lobby")); // a server created live shows up
    free(t);
    cJSON *last = cJSON_Parse("{\"id\":\"45\",\"name\":\"Last\"}");
    chat_dispatch("GUILD_CREATE", last);
    chat_dispatch("GUILD_CREATE", g); // Discord sends a server again: it keeps its place
    t = chat_tree_json();
    assert(strstr(t, "\"name\":\"New\"") && strstr(t, "\"name\":\"Last\"") > strstr(t, "\"name\":\"New\""));
    free(t);
    chat_dispatch("GUILD_DELETE", last);
    cJSON_Delete(last);
    cJSON *ch = cJSON_Parse("{\"id\":\"42\",\"guild_id\":\"40\",\"name\":\"fresh\",\"type\":0}");
    chat_dispatch("CHANNEL_CREATE", ch);
    t = chat_tree_json();
    assert(strstr(t, "fresh")); // a channel made while running shows up
    free(t);
    chat_dispatch("CHANNEL_DELETE", ch);
    cJSON_Delete(ch);
    t = chat_tree_json();
    assert(!strstr(t, "fresh"));
    free(t);
    chat_dispatch("GUILD_DELETE", g);
    cJSON_Delete(g);
    t = chat_tree_json();
    assert(!strstr(t, "lobby"));
    free(t);
    // Review P2: read-only announcements cannot consume the bounded recent slots.
    cJSON *other = cJSON_Parse(
        "{\"id\":\"50\",\"name\":\"Other\",\"owner_id\":\"9\",\"roles\":[{\"id\":\"50\",\"permissions\":\"3072\"}],\"chann"
        "els\":[{\"id\":\"51\",\"name\":\"news\",\"type\":5,\"last_message_id\":\"999999\",\"permission_overwrites\""
        ":[{\"id\":\"50\",\"type\":0,\"allow\":\"0\",\"deny\":\"2048\"}]},{\"id\":\"52\",\"name\":\"chat\",\"type\":0,\"last"
        "_message_id\":\"88888\"}]}");
    assert(other);chat_dispatch("GUILD_CREATE", other);
    nt = chat_target_page("12", "", 3, destinations, 4, &target_total);
    assert(nt == 2 && target_total == 5 && !strcmp(destinations[0].chan, "52"));
    assert(!strcmp(destinations[1].chan, "20"));
    chat_dispatch("GUILD_DELETE", other);cJSON_Delete(other);
    // R20-17: recents use newest snowflake order, bounded to eight; pages cover them all.
    for (int i = 0; i < 12; i++) {
        char row[200];
        snprintf(row, sizeof row, "{\"id\":\"%d\",\"type\":3,\"name\":\"Group %d\","
                 "\"recipient_ids\":[\"2\"],\"last_message_id\":\"%d\"}", 100+i, i, 10000+i);
        cJSON *dm = cJSON_Parse(row);assert(dm);chat_dispatch("CHANNEL_CREATE", dm);cJSON_Delete(dm);
    }
    nt = chat_target_page("12", "", 3, destinations, 4, &target_total);
    assert(nt == 4 && target_total == 11 && !strcmp(destinations[0].chan, "111"));
    assert(!strcmp(destinations[3].chan, "108"));
    nt = chat_target_page("12", "", 7, destinations, 4, &target_total);
    assert(nt == 4 && !strcmp(destinations[3].chan, "104"));

}

// The "notify" the newest event got (chat.c notify_kind).
static int last_notify(const char *message)
{
    cJSON *m = cJSON_Parse(message);
    chat_dispatch("MESSAGE_CREATE", m);
    cJSON_Delete(m);
    char *e = chat_events_json(0, 0);
    cJSON *j = cJSON_Parse(e), *ev = cJSON_GetObjectItem(j, "events");
    int n = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(ev, cJSON_GetArraySize(ev) - 1), "notify"));
    cJSON_Delete(j);
    free(e);
    return n;
}

static int yes(void) { return 1; }
static int no(void) { return 0; }

// Discord's notification settings, then the app's: 0 nothing, 1 server, 2 mention, 3 DM.
static void test_notify(void)
{
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},"
        "\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"G\",\"owner_id\":\"1\","
        "\"default_message_notifications\":1},\"roles\":[{\"id\":\"10\",\"permissions\":\"3072\"}],"
        "\"channels\":[{\"id\":\"11\",\"name\":\"general\",\"type\":0},"
        "{\"id\":\"15\",\"name\":\"club\",\"type\":0}]}],"
        "\"private_channels\":[{\"id\":\"20\",\"type\":1,\"recipient_ids\":[\"2\"]},"
        "{\"id\":\"21\",\"type\":1,\"recipient_ids\":[\"2\"]}],"
        "\"user_guild_settings\":{\"entries\":["
        "{\"guild_id\":\"10\",\"muted\":false,\"message_notifications\":3,\"suppress_everyone\":true,"
        "\"channel_overrides\":[{\"channel_id\":\"11\",\"muted\":false,\"message_notifications\":0},"
        "{\"channel_id\":\"15\",\"muted\":true,\"mute_config\":{\"end_time\":\"2001-01-01T00:00:00+00:00\"},"
        "\"message_notifications\":3}]},"
        "{\"guild_id\":null,\"channel_overrides\":[{\"channel_id\":\"20\",\"muted\":true,\"mute_config\":null}]}]}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    const char *bob = "\"author\":{\"id\":\"2\",\"username\":\"bob\"}";
    char m[512];
    snprintf(m, sizeof m, "{\"id\":\"50\",\"type\":0,\"guild_id\":\"10\",\"channel_id\":\"11\",\"content\":\"a\",%s}", bob);
    assert(last_notify(m) == 1); // the channel says all messages; the app follows Discord
    chat_set_private(yes); // a stream shows the screen: nothing, whatever the message
    assert(last_notify(m) == 0);
    chat_set_private(no);
    assert(last_notify(m) == 1);
    chat_set_private(NULL);
    snprintf(m, sizeof m, "{\"id\":\"51\",\"type\":0,\"guild_id\":\"10\",\"channel_id\":\"15\",\"content\":\"b\",%s}", bob);
    assert(last_notify(m) == 0); // its mute ran out; the server's default is mentions only
    snprintf(m, sizeof m, "{\"id\":\"52\",\"type\":0,\"guild_id\":\"10\",\"channel_id\":\"15\",\"content\":\"<@1>\","
             "\"mentions\":[{\"id\":\"1\"}],%s}", bob);
    assert(last_notify(m) == 2);
    snprintf(m, sizeof m, "{\"id\":\"53\",\"type\":0,\"guild_id\":\"10\",\"channel_id\":\"15\",\"content\":\"@everyone\","
             "\"mention_everyone\":true,%s}", bob);
    assert(last_notify(m) == 0); // @everyone suppressed for this server
    snprintf(m, sizeof m, "{\"id\":\"54\",\"type\":7,\"guild_id\":\"10\",\"channel_id\":\"11\",\"content\":\"\",%s}", bob);
    assert(last_notify(m) == 0); // a join, not a message
    snprintf(m, sizeof m, "{\"id\":\"55\",\"type\":0,\"channel_id\":\"20\",\"content\":\"c\",%s}", bob);
    assert(last_notify(m) == 0); // a muted DM
    snprintf(m, sizeof m, "{\"id\":\"56\",\"type\":0,\"channel_id\":\"21\",\"content\":\"d\",%s}", bob);
    assert(last_notify(m) == 3);
}

static cJSON *parse_free(char *s)
{
    cJSON *j = cJSON_Parse(s);
    free(s);
    assert(j);
    return j;
}

static void test_gcm(void)
{
    // Expected packet from an independent AES-GCM (python cryptography): key 00..1f,
    // counter 0x01020304, nonce = counter then 8 zero bytes, AAD = the 12-byte header.
    uint8_t key[32];
    for (int i = 0; i < 32; i++)
        key[i] = (uint8_t)i;
    const uint8_t want[47] = {
        0x80, 0x78, 0x00, 0x2a, 0x00, 0x00, 0x03, 0xe8, 0xde, 0xad, 0xbe, 0xef, // header (clear)
        0x4e, 0x25, 0xa8, 0x2e, 0x37, 0xf7, 0x0a, 0x10, 0x96, 0x82, 0xb7, 0x8b, 0x81, 0xf2, 0x84, // ciphertext
        0xed, 0xbe, 0xa5, 0x34, 0xe2, 0x79, 0xd0, 0xcb, 0xe0, 0xe6, 0x7c, 0xbe, 0x90, 0xc5, 0xe8, 0x5f, // ... tag
        0x01, 0x02, 0x03, 0x04}; // counter, big-endian
    const uint8_t plain[27] = {0x80, 0x78, 0x00, 0x2a, 0x00, 0x00, 0x03, 0xe8, 0xde, 0xad, 0xbe, 0xef,
                               'o', 'p', 'u', 's', ' ', 'f', 'r', 'a', 'm', 'e', ' ', '0', '1', '2', '3'};
    uint8_t sealed[64], opened[64];
    assert(voice_gcm_seal(key, 0x01020304, plain, sizeof plain, sealed, sizeof sealed) == sizeof want);
    assert(memcmp(sealed, want, sizeof want) == 0);
    assert(voice_gcm_open(key, sealed, sizeof want, opened, sizeof opened) == sizeof plain);
    assert(memcmp(opened, plain, sizeof plain) == 0);
    sealed[13] ^= 1; // a flipped ciphertext bit: the tag fails
    assert(voice_gcm_open(key, sealed, sizeof want, opened, sizeof opened) == 0);
    sealed[13] ^= 1;
    sealed[sizeof want - 1] ^= 1; // a flipped counter changes the nonce: the tag fails
    assert(voice_gcm_open(key, sealed, sizeof want, opened, sizeof opened) == 0);

    // CSRCs and the extension preamble are part of the clear header (rtpsize).
    uint8_t csrc[] = {0x82, 0x78, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 'x'};
    assert(voice_rtp_header_len(csrc, sizeof csrc) == 20);
    uint8_t ext[] = {0x90, 0x78, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0xbe, 0xde, 0, 1, 0, 0, 0, 0, 'x'};
    assert(voice_rtp_header_len(ext, sizeof ext) == 16); // the body is encrypted, not clear
    assert(voice_rtp_header_len(ext, 15) == 0);  // preamble cut short
    assert(voice_rtp_header_len(ext, 8) == 0);
}

// Discord's receiver reports about our stream: report blocks, NACK, PLI, REMB, and the
// RTCP transport encryption (8 clear bytes).
static void test_rtcp(void)
{
    const uint32_t ours = 8760;
    uint8_t p[] = {
        0x81, 201, 0, 7, 0, 0, 0, 1,                 // RR, one block, from SSRC 1
        0, 0, 0x22, 0x38, 64, 0xff, 0xff, 0xfe,      // about 8760: fraction 64/256, cumulative -2
        0, 0, 0, 0, 0, 0, 0x01, 0x2c, 0, 0, 0, 0, 0, 0, 0, 0, // jitter 300
        0x81, 205, 0, 3, 0, 0, 0, 1, 0, 0, 0x22, 0x38, // generic NACK for 8760
        0x00, 0x10, 0x00, 0x05,                      // PID 16 and two more (BLP bits 0, 2)
        0x81, 206, 0, 2, 0, 0, 0, 1, 0, 0, 0x22, 0x38, // PLI for 8760
        0x8f, 206, 0, 5, 0, 0, 0, 1, 0, 0, 0, 0, 'R', 'E', 'M', 'B', 1, (2 << 2) | 0, 0x01, 0x00, 0, 0, 0x22, 0x38,
    };
    rtcp_stats st = {0};
    assert(rtcp_parse(p, sizeof p, ours, &st) == 0);
    assert(st.reports == 1 && st.max_fraction == 64 && st.cumulative == -2 && st.max_jitter == 300);
    assert(st.nack_packets == 3 && st.pli == 1 && st.fir == 0 && st.remb_bps == 256 << 2);
    uint16_t nacks[RTCP_NACK_MAX + 1];
    size_t n_nacks = 99;
    rtcp_stats extracted = {0};
    assert(rtcp_parse_nacks(p, sizeof p, ours, &extracted, nacks, RTCP_NACK_MAX, &n_nacks) == 0);
    assert(n_nacks == 3 && nacks[0] == 16 && nacks[1] == 17 && nacks[2] == 19);
    assert(extracted.nack_packets == st.nack_packets && extracted.reports == st.reports && extracted.pli == st.pli);
    rtcp_stats other = {0};
    assert(rtcp_parse(p, sizeof p, 1234, &other) == 0 && !other.reports && !other.nack_packets && !other.pli);
    assert(rtcp_parse_nacks(p, sizeof p, 1234, &other, nacks, RTCP_NACK_MAX, &n_nacks) == 0 && !n_nacks);
    assert(rtcp_parse(p, sizeof p - 3, ours, &other) == -1); // truncated
    assert(rtcp_parse_nacks(p, sizeof p - 3, ours, &other, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    assert(n_nacks == 0); // a valid NACK before a malformed compound tail must not trigger RTX

    rtcp_stats before = st;
    nacks[0] = 0xbeef;
    assert(rtcp_parse_nacks(p, sizeof p - 1, ours, &st, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    assert(!memcmp(&st, &before, sizeof st) && nacks[0] == 0xbeef && !n_nacks);
    uint8_t report[52] = {0x81, 200, 0, 12};
    assert(rtcp_parse(report, sizeof report, ours, &st) == 0);
    for (unsigned pt = 200; pt <= 201; ++pt) {
        unsigned fixed = pt == 200 ? 28 : 8;
        report[0] = 0x81; report[1] = pt; report[3] = fixed / 4 - 1;
        assert(rtcp_parse(report, fixed, ours, &st) == -1);
        report[0] = 0x80; report[3] = 0;
        assert(rtcp_parse(report, 4, ours, &st) == -1);
    }
    uint8_t remb[] = {0x8f,206,0,5,0,0,0,1,0,0,0,0,'R','E','M','B',1,0,0,1,0,0,0x22,0x38};
    const uint32_t mantissas[] = {0, 1, 2, 0x20000, 0x3ffff};
    for (unsigned i = 0; i < sizeof mantissas / sizeof *mantissas; ++i) {
        uint64_t expected = mantissas[i];
        for (unsigned exp = 0; exp < 64; ++exp) {
            remb[17] = (exp << 2) | (mantissas[i] >> 16);
            remb[18] = mantissas[i] >> 8; remb[19] = mantissas[i];
            assert(rtcp_parse(remb, sizeof remb, ours, &st) == 0 && st.remb_bps == expected);
            expected *= 2;
            if (expected > UINT32_MAX) expected = UINT32_MAX;
        }
    }
    remb[18] = remb[19] = 0; remb[17] = 63 << 2;
    assert(rtcp_parse(remb, sizeof remb, ours, &st) == 0 && !st.remb_bps);
    remb[19] = 1; before = st;
    assert(rtcp_parse(remb, sizeof remb, 1234, &st) == 0 && !memcmp(&st, &before, sizeof st));
    remb[16] = 2;
    assert(rtcp_parse(remb, sizeof remb, ours, &st) == -1 && !memcmp(&st, &before, sizeof st));

    uint8_t wrap[] = {0x81, 205, 0, 3, 0, 0, 0, 1, 0, 0, 0x22, 0x38, 0xff, 0xff, 0x80, 0x03};
    rtcp_stats wrapped = {0};
    assert(rtcp_parse_nacks(wrap, sizeof wrap, ours, &wrapped, nacks, RTCP_NACK_MAX, &n_nacks) == 0);
    assert(n_nacks == 4 && nacks[0] == 65535 && nacks[1] == 0 && nacks[2] == 1 && nacks[3] == 15);
    assert(wrapped.nack_packets == 4);
    nacks[1] = 0xdead;
    assert(rtcp_parse_nacks(wrap, sizeof wrap, ours, &wrapped, nacks, 1, &n_nacks) == 0);
    assert(n_nacks == 1 && nacks[0] == 65535 && nacks[1] == 0xdead && wrapped.nack_packets == 8);
    nacks[0] = 0xdead;
    assert(rtcp_parse_nacks(wrap, sizeof wrap, ours, &wrapped, nacks, 0, &n_nacks) == 0);
    assert(n_nacks == 0 && nacks[0] == 0xdead && wrapped.nack_packets == 12);
    assert(rtcp_parse_nacks(wrap, sizeof wrap, ours, &wrapped, NULL, RTCP_NACK_MAX, &n_nacks) == 0);
    assert(n_nacks == 0 && wrapped.nack_packets == 16);

    uint8_t many[12 + 17 * 4] = {0x81, 205, 0, sizeof many / 4 - 1, 0, 0, 0, 1, 0, 0, 0x22, 0x38};
    for (unsigned i = 0; i < 17; i++) {
        unsigned pid = i * 32;
        many[12 + 4 * i] = (uint8_t)(pid >> 8);
        many[13 + 4 * i] = (uint8_t)pid;
        many[14 + 4 * i] = many[15 + 4 * i] = 0xff;
    }
    rtcp_stats bounded = {0};
    nacks[RTCP_NACK_MAX] = 0xdead;
    assert(rtcp_parse_nacks(many, sizeof many, ours, &bounded, nacks, RTCP_NACK_MAX + 1, &n_nacks) == 0);
    assert(n_nacks == RTCP_NACK_MAX && nacks[RTCP_NACK_MAX] == 0xdead && bounded.nack_packets == 17 * 17);
    for (size_t i = 0; i < n_nacks; i++)
        assert(nacks[i] == (i / 17) * 32 + i % 17);

    uint8_t padded[20];
    memcpy(padded, wrap, sizeof wrap);
    padded[0] |= 0x20;
    padded[3] = 4;
    memset(padded + 16, 0, 4);
    padded[19] = 4;
    rtcp_stats padding = {0};
    assert(rtcp_parse_nacks(padded, sizeof padded, ours, &padding, nacks, RTCP_NACK_MAX, &n_nacks) == 0);
    assert(n_nacks == 4 && padding.nack_packets == 4); // padding cannot become another PID
    padded[19] = 0;
    assert(rtcp_parse_nacks(padded, sizeof padded, ours, &padding, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    padded[19] = 1;
    assert(rtcp_parse_nacks(padded, sizeof padded, ours, &padding, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    assert(n_nacks == 0); // incomplete FCI after removing padding
    assert(rtcp_parse_nacks(wrap, 4, ours, &padding, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    uint8_t short_nack[] = {0x81, 205, 0, 1, 0, 0, 0, 1};
    assert(rtcp_parse_nacks(short_nack, sizeof short_nack, ours, &padding, nacks, RTCP_NACK_MAX, &n_nacks) == -1);
    assert(n_nacks == 0); // no media SSRC or FCI
    uint8_t key[32] = {7}, opened[128], plain[16] = {0x80, 201, 0, 1, 0, 0, 0, 9, 1, 2, 3, 4, 5, 6, 7, 8};
    assert(voice_gcm_open_rtcp(key, plain, sizeof plain, opened, sizeof opened) == 0); // no room for tag and counter
}

static void test_rtx(void)
{
    voice_rtx_cache *cache = calloc(1, sizeof *cache);
    assert(cache);
    assert(!voice_rtx_find(cache, 0) && !voice_rtx_find(cache, 65535));
    uint8_t payload[] = {0x7c, 0x85, 0xaa, 0xbb};
    assert(voice_rtx_store(cache, 65535, 0x11223344, 1, payload, sizeof payload) == 1);
    payload[0] = 0; // the source frame may be freed before its NACK arrives
    voice_rtx_packet *p = voice_rtx_find(cache, 65535);
    assert(p && p->len == sizeof payload && p->last_rtx_ms == -1 && p->payload[0] == 0x7c);
    const uint8_t want[] = {0x80, 0xe6, 0x12, 0x34, 0x11, 0x22, 0x33, 0x44,
                            0x55, 0x66, 0x77, 0x88, 0xff, 0xff, 0x7c, 0x85, 0xaa, 0xbb};
    uint8_t out[14 + VOICE_VIDEO_MTU + 3];
    assert(voice_rtx_build(p, 102, 0x55667788, 0x1234, out, sizeof out) == sizeof want);
    assert(!memcmp(out, want, sizeof want));
    out[0] = 0x5a;
    assert(voice_rtx_build(p, 102, 0x55667788, 0x1234, out, sizeof want - 1) == 0 && out[0] == 0x5a);
    p->marker = 0;
    assert(voice_rtx_build(p, 102, 0x55667788, 0, out, sizeof out) == sizeof want);
    assert(out[1] == 102 && out[2] == 0 && out[3] == 0 && out[12] == 0xff && out[13] == 0xff);

    uint8_t full[VOICE_VIDEO_MTU + 3];
    for (size_t i = 0; i < sizeof full; i++)
        full[i] = (uint8_t)i;
    assert(voice_rtx_store(cache, 0, 99, 0, full, sizeof full) == 1);
    p = voice_rtx_find(cache, 0);
    assert(p && p->seq == 0 && p->ts == 99 && !p->marker);
    assert(voice_rtx_build(p, 102, 1, 65535, out, sizeof out) == sizeof out);
    assert(out[2] == 0xff && out[3] == 0xff && out[12] == 0 && out[13] == 0);
    assert(!memcmp(out + 14, full, sizeof full));
    uint8_t key[32] = {9}, sealed[sizeof out + 20], opened[sizeof out];
    assert(voice_gcm_seal(key, 7, out, sizeof out, sealed, sizeof sealed) == sizeof sealed);
    assert(voice_gcm_open(key, sealed, sizeof sealed, opened, sizeof opened) == sizeof opened);
    assert(!memcmp(out, opened, sizeof out));
    assert(voice_rtx_store(cache, 0, 100, 1, full, sizeof full + 1) == 0 && p->ts == 99);
    assert(voice_rtx_store(cache, 0, 100, 1, full, 0) == 0 && p->ts == 99);
    p->len = sizeof full + 1;
    assert(voice_rtx_build(p, 102, 1, 0, out, sizeof out) == 0);
    p->len = 0;
    assert(voice_rtx_build(p, 102, 1, 0, out, sizeof out) == 0);

    // Fill across sequence wrap, then overwrite exactly the oldest slot.
    for (unsigned i = 0; i < VOICE_RTX_PACKETS; i++)
        assert(voice_rtx_store(cache, (uint16_t)(65000 + i), i, i & 1, payload, sizeof payload) == 1);
    for (unsigned i = 0; i < VOICE_RTX_PACKETS; i++) {
        p = voice_rtx_find(cache, (uint16_t)(65000 + i));
        assert(p && p->ts == i && p->marker == (int)(i & 1) && p->last_rtx_ms == -1);
    }
    p = voice_rtx_find(cache, 65000);
    p->last_rtx_ms = 123;
    uint16_t newest = (uint16_t)(65000 + VOICE_RTX_PACKETS);
    assert(voice_rtx_store(cache, newest, 1024, 1, payload, sizeof payload) == 1);
    assert(!voice_rtx_find(cache, 65000));
    p = voice_rtx_find(cache, newest);
    assert(p && p->ts == 1024 && p->last_rtx_ms == -1);
    free(cache);
}

static void test_ip_discovery(void)
{
    uint8_t req[74], rep[74] = {0};
    assert(voice_ip_discovery_request(req, 0x01020304) == 74);
    assert(req[0] == 0 && req[1] == 1 && req[2] == 0 && req[3] == 70 && req[4] == 1 && req[7] == 4);
    rep[1] = 2;
    rep[3] = 70;
    memcpy(rep + 8, "203.0.113.7", 11);
    rep[72] = 0xc3;
    rep[73] = 0x50; // port 50000
    char addr[64];
    uint16_t port = 0;
    assert(voice_ip_discovery_parse(rep, 74, addr, &port) == 0 && strcmp(addr, "203.0.113.7") == 0 && port == 50000);
    rep[1] = 1;
    assert(voice_ip_discovery_parse(rep, 74, addr, &port) != 0); // a request, not a reply
    rep[1] = 2;
    memset(rep + 8, 'x', 64);
    assert(voice_ip_discovery_parse(rep, 74, addr, &port) != 0); // no terminating NUL
    assert(voice_ip_discovery_parse(rep, 73, addr, &port) != 0);
}

// Nobody answers the first try; the second one starts with the other packets and gets its address, the third is as usual.
static void test_voice_discover(void)
{
    char addr[64];
    uint16_t port = 0;
    uint8_t in[1300], rep[74] = {0, 2, 0, 70};
    memcpy(rep + 8, "203.0.113.7", 11);
    rep[73] = 80;
    for (int call = 0; call < 3; call++) {
        int s[2];
        struct timeval tv = {.tv_usec = 1000};
        assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, s) == 0);
        assert(setsockopt(s[0], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0);
        if (call)
            assert(send(s[1], rep, sizeof rep, 0) == sizeof rep);
        assert(voice_discover(s[0], 1, NULL, addr, &port) == (call ? 0 : -1));
        if (call == 1) // 1182 bytes follow its header
            assert(recv(s[1], in, sizeof in, MSG_DONTWAIT) == 1200 && in[0] == 0xc3 && in[4] == 1 && in[16] == 0x44 && in[17] == 0x9e);
        for (int b = 0; call == 1 && b < 2; b++)
            assert(recv(s[1], in, sizeof in, MSG_DONTWAIT) == 1 && in[0] == b);
        for (int i = 0; i < (call ? 1 : 5); i++)
            assert(recv(s[1], in, sizeof in, MSG_DONTWAIT) == 74 && in[1] == 1);
        assert(recv(s[1], in, sizeof in, MSG_DONTWAIT) == -1);
        close(s[0]);
        close(s[1]);
    }
    assert(port == 80 && strcmp(addr, "203.0.113.7") == 0);
    int s[2]; // nothing can be sent: given up at once
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, s) == 0 && close(s[1]) == 0);
    const int64_t from = tls_now_ms();
    assert(voice_discover(s[0], 1, NULL, addr, &port) == -1 && tls_now_ms() - from < 150);
    close(s[0]);
}

static void test_voice_json(void)
{
    cJSON *j = parse_free(voice_json_identify("41", "2", "sess", "tok", 1));
    cJSON *d = cJSON_GetObjectItem(j, "d");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "server_id")), "41") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "session_id")), "sess") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "token")), "tok") == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "max_dave_protocol_version")) == 1);
    cJSON_Delete(j);

    j = parse_free(voice_json_heartbeat(123456, 9));
    d = cJSON_GetObjectItem(j, "d");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 3);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "t")) == 123456);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "seq_ack")) == 9);
    cJSON_Delete(j);

    j = parse_free(voice_json_select_udp("203.0.113.7", 50000, VOICE_MODE_GCM));
    d = cJSON_GetObjectItem(j, "d");
    cJSON *data = cJSON_GetObjectItem(d, "data");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 1);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "protocol")), "udp") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(data, "address")), "203.0.113.7") == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(data, "port")) == 50000);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(data, "mode")), "aead_aes256_gcm_rtpsize") == 0);
    cJSON_Delete(j);

    j = parse_free(voice_json_resume("41", "sess", "tok", 7));
    d = cJSON_GetObjectItem(j, "d");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 7);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "server_id")), "41") == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "seq_ack")) == 7);
    cJSON_Delete(j);

    j = parse_free(voice_json_transition(23, 0x1234));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 23);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "d"), "transition_id")) == 0x1234);
    cJSON_Delete(j);
}

static void test_bin_frame(void)
{
    const uint8_t frame[] = {0x00, 0x2a, 25, 'a', 'b', 'c'};
    voice_bin b;
    assert(voice_bin_parse(frame, sizeof frame, &b) == 0);
    assert(b.seq == 42 && b.op == 25 && b.len == 3 && memcmp(b.payload, "abc", 3) == 0);
    assert(voice_bin_parse(frame, 2, &b) != 0);
    const uint8_t wrap[] = {0xff, 0xff, 30};
    assert(voice_bin_parse(wrap, sizeof wrap, &b) == 0 && b.seq == 65535 && b.op == 30 && b.len == 0);
    uint8_t out[8];
    assert(voice_bin_build(out, sizeof out, 26, (const uint8_t *)"kp", 2) == 3 && out[0] == 26 && out[1] == 'k');
    assert(voice_bin_build(out, 2, 26, (const uint8_t *)"kp", 2) == 0);
}

// The voice state machine without a socket: a join, the server's confirmation (no server
// details yet, so no thread starts), a leave. Runs before any thread exists.
void voice_test_join_timeout(void);
static int no_call(const char *id) { (void)id; return 0; }
static int in_call(const char *id) { (void)id; return 1; }

static int voice_shows(const char *state, const char *channel)
{
    cJSON *j = parse_free(voice_state_json());
    const int same = !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), state) &&
                     !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), channel);
    cJSON_Delete(j);
    return same;
}

static void test_voice_state(void)
{
    voice_op4 op;
    cJSON *j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "idle") == 0);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(j, "mute")) && cJSON_IsFalse(cJSON_GetObjectItem(j, "deaf")));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "since_ms")) == 0);
    cJSON_Delete(j);
    voice_refuse("Not in a call.");
    j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "refused")), "Not in a call.") == 0);
    cJSON_Delete(j);
    voice_refuse("");
    assert(voice_set_flags(0, -1) == -1); // not in a call
    assert(voice_take_request(&op) == 0);

    voice_set_self("1");
    assert(voice_call_id() == 0);
    voice_join(NULL, "55"); // a DM call
    const unsigned first_call = voice_call_id();
    assert(first_call != 0);
    assert(voice_take_request(&op) == 1 && strcmp(op.channel, "55") == 0 && op.guild[0] == 0 && op.mute == 1);
    assert(voice_take_request(&op) == 0); // sent once
    j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "joining") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), "55") == 0);
    cJSON_Delete(j);

    cJSON *vs = cJSON_Parse("{\"user_id\":\"9\",\"channel_id\":\"77\",\"session_id\":\"x\"}");
    voice_on_state(vs); // someone else: ignored
    cJSON_Delete(vs);
    vs = cJSON_Parse("{\"user_id\":\"1\",\"channel_id\":\"55\",\"session_id\":\"abc\",\"guild_id\":null}");
    voice_on_state(vs); // our state: joining until the server details arrive
    assert(voice_call_id() == first_call);
    cJSON_Delete(vs);
    j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "joining") == 0);
    cJSON_Delete(j);

    assert(voice_set_flags(0, 1) == 0);
    assert(voice_take_request(&op) == 1 && strcmp(op.channel, "55") == 0 && op.mute == 0 && op.deaf == 1);
    assert(voice_set_flags(1, 0) == 0);
    voice_take_request(&op);

    voice_leave();
    assert(voice_take_request(&op) == 1 && op.channel[0] == 0); // leave: op 4 with null channel
    j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "idle") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), "") == 0);
    cJSON_Delete(j);

    // R6-2: timed-out unconfirmed intent must never rejoin on a later READY.
    voice_join("9", "denied");assert(voice_take_request(&op));
    voice_test_join_timeout();
    assert(voice_take_request(&op) && !op.channel[0]);
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "error"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), ""));
    cJSON_Delete(j);
    // Dismissed: idle, and nothing goes to Discord (a leave could end a call on the phone).
    // The failed join's late answer brings nothing back, before or after, not even at a later READY.
    cJSON *late = cJSON_Parse("{\"user_id\":\"1\",\"guild_id\":\"9\",\"channel_id\":\"denied\",\"session_id\":\"late\"}");
    voice_on_state(late);
    voice_dismiss_error();
    assert(voice_shows("idle", "") && !voice_take_request(&op));
    voice_on_state(late);cJSON_Delete(late);
    assert(voice_shows("idle", "") && !voice_take_request(&op));
    cJSON *ready_after = cJSON_Parse("{\"session_id\":\"after-dismiss\",\"guilds\":[]}");
    voice_on_ready(ready_after);cJSON_Delete(ready_after);
    assert(voice_shows("idle", "") && !voice_take_request(&op));
    // A join that has started since is not touched.
    voice_join("9", "next");assert(voice_take_request(&op) && !strcmp(op.channel, "next"));
    voice_dismiss_error();
    assert(voice_shows("joining", "next") && !voice_take_request(&op));
    voice_leave();(void)voice_take_request(&op);
    voice_join("9", "denied");assert(voice_take_request(&op));
    voice_test_join_timeout();assert(voice_take_request(&op) && !op.channel[0]);
    cJSON *later_ready = cJSON_Parse("{\"session_id\":\"after-timeout\",\"guilds\":[]}");
    voice_on_ready(later_ready);cJSON_Delete(later_ready);
    assert(!voice_take_request(&op));voice_leave();(void)voice_take_request(&op);

    // A fresh gateway session leaves only the ghost our own previous run left, and
    // rejoins the wanted call. The same account in a call elsewhere is left alone.
    char dir[] = "/tmp/voice-ready-XXXXXX";
    assert(mkdtemp(dir));
    voice_init(dir);
    cJSON *ready = cJSON_Parse("{\"session_id\":\"A\",\"guilds\":[]}");
    voice_on_ready(ready); // first run: nothing to leave
    cJSON_Delete(ready);
    assert(voice_take_request(&op) == 0);
    ready = cJSON_Parse("{\"session_id\":\"B\",\"guilds\":[{\"id\":\"9\",\"voice_states\":"
                        "[{\"user_id\":\"1\",\"session_id\":\"X\",\"channel_id\":\"56\"}]}]}");
    voice_on_ready(ready); // in voice on another device: no leave
    cJSON_Delete(ready);
    assert(voice_take_request(&op) == 0);
    // Nor is a leave sent that the line dropped, unless our own last session is still listed in a call.
    const char *later[] = {
        "{\"session_id\":\"B2\",\"guilds\":[{\"id\":\"9\",\"voice_states\":[{\"user_id\":\"1\",\"session_id\":\"X\",\"channel_id\":\"56\"}]}]}",
        "{\"session_id\":\"B3\",\"guilds\":[],\"calls\":[{\"voice_states\":[{\"user_id\":\"1\",\"session_id\":\"B2\"}]}]}",
        "{\"session_id\":\"B\",\"guilds\":[{\"id\":\"9\",\"voice_states\":[{\"user_id\":\"1\",\"session_id\":\"B3\"}]}]}"};
    for (int own = 0; own < 3; own++) {
        voice_leave();
        assert(voice_take_request(&op) && !op.channel[0]);
        voice_request_lost();
        ready = cJSON_Parse(later[own]);
        voice_on_ready(ready);
        cJSON_Delete(ready);
        assert(voice_take_request(&op) == (own > 0) && !op.channel[0] && !strcmp(op.guild, own == 2 ? "9" : ""));
    }
    ready = cJSON_Parse("{\"session_id\":\"C\",\"guilds\":[{\"id\":\"9\",\"voice_states\":"
                        "[{\"user_id\":\"1\",\"session_id\":\"B\",\"channel_id\":\"56\"}]}]}");
    voice_on_ready(ready); // our previous run's ghost: leave it
    cJSON_Delete(ready);
    assert(voice_take_request(&op) == 1 && op.channel[0] == 0 && strcmp(op.guild, "9") == 0);
    voice_join("9", "56");
    const unsigned next_call = voice_call_id();
    assert(next_call != 0 && next_call != first_call);
    voice_take_request(&op);
    ready = cJSON_Parse("{\"session_id\":\"D\",\"guilds\":[]}");
    voice_on_ready(ready); // reconnected mid-call: rejoin
    assert(voice_call_id() == next_call);
    cJSON_Delete(ready);
    assert(voice_take_request(&op) == 1 && strcmp(op.channel, "56") == 0 && strcmp(op.guild, "9") == 0);
    char file[64];
    snprintf(file, sizeof file, "%s/voice_session", dir);
    remove(file);
    rmdir(dir);
    j = parse_free(voice_state_json());
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "joining") == 0);
    cJSON_Delete(j);
    voice_leave();
    voice_take_request(&op);

    // A Rooms join was sent, a mute change queued it again, and the call ended before the answer.
    voice_join_live(NULL, "71");
    voice_check_live_join(in_call);
    assert(voice_take_request(&op) && !strcmp(op.channel, "71") && voice_set_flags(1, 0) == 0);
    assert(!voice_take_request(&op) && voice_request_pending()); // queued after the check: not sent unchecked
    voice_check_live_join(no_call);
    assert(voice_take_request(&op) && !op.channel[0]);
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "error"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "error")), "The call has ended."));
    cJSON_Delete(j);
    // The same for a switch: we stay in the old call, which was still connecting.
    cJSON *in = cJSON_Parse("{\"user_id\":\"1\",\"session_id\":\"D\",\"channel_id\":\"70\"}");
    cJSON *server = cJSON_Parse("{\"channel_id\":\"70\",\"token\":\"t\",\"endpoint\":\"127.0.0.1:9\"}");
    voice_join(NULL, "70");
    voice_take_request(&op);
    voice_on_state(in);
    voice_join_live(NULL, "71"); // in the old call, its server not known yet
    voice_check_live_join(no_call);
    assert(voice_take_request(&op) && !strcmp(op.channel, "70"));
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "joining"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), "70"));
    cJSON_Delete(j);
    voice_on_server(server);
    voice_join_live(NULL, "71");
    voice_check_live_join(no_call);
    assert(voice_take_request(&op) && !strcmp(op.channel, "70"));
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "connecting"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), "70"));
    cJSON_Delete(j);
    // Discord repeats the old channel while the switch waits: the switch is still dropped.
    voice_join_live(NULL, "71");
    voice_on_state(in);
    voice_check_live_join(no_call);
    assert(voice_take_request(&op) && !strcmp(op.channel, "70"));
    cJSON_Delete(in);
    cJSON_Delete(server);

    // A switch whose server details come before the room is confirmed: they are used, not dropped.
    voice_join(NULL, "72");
    voice_take_request(&op);
    server = cJSON_Parse("{\"channel_id\":\"72\",\"token\":\"u\",\"endpoint\":\"127.0.0.1:9\"}");
    voice_on_server(server);
    in = cJSON_Parse("{\"user_id\":\"1\",\"session_id\":\"D\",\"channel_id\":\"72\"}");
    voice_on_state(in);
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "connecting"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "channel")), "72"));
    cJSON_Delete(j);
    // Discord ends the call while a mute change waits to be sent: it must not join again.
    assert(voice_set_flags(0, -1) == 0 && voice_request_pending());
    cJSON *out = cJSON_Parse("{\"user_id\":\"1\",\"channel_id\":null}");
    voice_on_state(out);
    assert(!voice_wanted() && !voice_take_request(&op));
    // Left before Discord answered the join: the late answer does not bring the call back.
    voice_join(NULL, "72");
    voice_take_request(&op);
    voice_leave();
    assert(voice_take_request(&op) && !op.channel[0]);
    voice_on_state(in);
    voice_on_server(server);
    assert(!voice_wanted());
    voice_on_state(out);
    voice_join(NULL, "72"); // and the next join works as ever
    voice_take_request(&op);
    voice_on_state(in);
    voice_on_server(server);
    j = parse_free(voice_state_json());
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")), "connecting"));
    cJSON_Delete(j);
    // Joined again while Discord still lists us: a leave goes out before the join. Left once more, that
    // first leave's answer neither takes the new leave back nor lets the join's answer in.
    for (int sent = 0; sent < 2; sent++) {
        voice_leave();
        voice_join(NULL, "72");
        assert(voice_take_request(&op) && op.leave_first && !strcmp(op.channel, "72"));
        voice_leave();
        assert(!sent || (voice_take_request(&op) && !op.channel[0]));
        voice_on_state(out);
        assert(sent || (voice_take_request(&op) && !op.channel[0]));
        voice_on_state(in);
        voice_on_server(server);
        assert(!voice_wanted());
    }
    voice_on_state(out);
    // Joined on a phone before our leave went out: that leave must not end the phone's call.
    voice_join(NULL, "72");
    voice_take_request(&op);
    voice_leave();
    cJSON *phone = cJSON_Parse("{\"user_id\":\"1\",\"session_id\":\"phone\",\"channel_id\":\"72\"}");
    voice_on_state(phone);
    assert(!voice_take_request(&op) && !voice_wanted());
    voice_on_state(out);
    cJSON_Delete(phone);
    cJSON_Delete(in);
    cJSON_Delete(out);
    cJSON_Delete(server);
    voice_leave();
    assert(voice_wait_stopped(10000) == 0);
    voice_take_request(&op);
}

static void unexpected_alert(const char *title, const char *body, const char *icon, int urgent)
{
    (void)title;
    (void)body;
    (void)icon;
    (void)urgent;
    assert(0 && "unexpected call alert");
}

static void test_calls(void)
{
    cJSON *c = cJSON_Parse("{\"channel_id\":\"20\",\"message_id\":\"77\",\"ringing\":[\"2\"],"
                           "\"voice_states\":[{\"user_id\":\"2\",\"channel_id\":\"20\",\"self_deaf\":true,\"self_stream\":true,\"self_video\":false}]}");
    chat_dispatch("CALL_CREATE", c);
    cJSON_Delete(c);
    char *t = chat_tree_json();
    assert(strstr(t, "\"calls\":{\"20\":{\"ringing\":[\"2\"],\"message_id\":\"77\",\"caller\":\"\"}}"));
    assert(strstr(t, "\"self_deaf\":true"));  // the voice state keeps deafen for the app
    assert(strstr(t, "\"self_stream\":true") && strstr(t, "\"self_video\":false")); // and who is live or on camera
    free(t);
    assert(chat_call_active("20") && !chat_call_active("99"));
    char me[32];
    assert(chat_me_id(me, sizeof me) && strcmp(me, "1") == 0);
    char *e = chat_events_json(0, 0);
    assert(e && strstr(e, "\"t\":\"CALL\"") && strstr(e, "\"channel\":\"20\""));
    free(e);

    // The ring message's author becomes the caller, and a re-sent call keeps it.
    c = cJSON_Parse("{\"id\":\"77\",\"channel_id\":\"20\",\"type\":3,\"content\":\"\",\"author\":{\"id\":\"2\"}}");
    chat_dispatch("MESSAGE_CREATE", c);
    cJSON_Delete(c);
    c = cJSON_Parse("{\"channel_id\":\"20\",\"message_id\":\"77\",\"ringing\":[]}");
    chat_dispatch("CALL_UPDATE", c);
    cJSON_Delete(c);
    t = chat_tree_json();
    assert(strstr(t, "\"calls\":{\"20\":{\"ringing\":[],\"message_id\":\"77\",\"caller\":\"2\"}}"));
    free(t);

    c = cJSON_Parse("{\"channel_id\":\"20\"}");
    chat_dispatch("CALL_DELETE", c);
    cJSON_Delete(c);
    t = chat_tree_json();
    assert(strstr(t, "\"calls\":{}") && !chat_call_active("20"));
    free(t);

    c = cJSON_Parse("{\"user\":{\"id\":\"1\"},\"calls\":[{\"channel_id\":\"21\",\"message_id\":\"78\",\"ringing\":[],"
                    "\"voice_states\":[{\"user_id\":\"2\",\"channel_id\":\"21\"}]},{\"channel_id\":\"22\",\"ringing\":[\"3\"]}]}");
    chat_set_alert(unexpected_alert);
    cJSON *seen = parse_free(chat_events_json(0, 0));
    const long next = (long)cJSON_GetNumberValue(cJSON_GetObjectItem(seen, "next"));
    cJSON_Delete(seen);
    chat_dispatch("READY", c);
    // A new session in place of the old one: what was sent in between never comes, so the app
    // must load its chats again.
    seen = parse_free(chat_events_json(next, 0));
    assert(cJSON_IsTrue(cJSON_GetObjectItem(seen, "gap")));
    cJSON_Delete(seen);
    chat_set_alert(NULL);
    cJSON_Delete(c);
    assert(chat_call_active("21") && chat_call_active("22"));
    t = chat_tree_json();
    assert(strstr(t, "\"21\":{\"ringing\":[],\"message_id\":\"78\",\"caller\":\"\"}"));
    assert(strstr(t, "\"21\":[{\"user_id\":\"2\""));
    free(t);
}

static void test_ratelimit(void)
{
    char limited[] = "{\"message\":\"You are being rate limited.\",\"retry_after\":0.75,\"global\":false}";
    char too_long[] = "{\"retry_after\":30}";
    char ok[] = "{\"id\":\"1\"}";
    http_response a = {.status = 429, .body = limited}, b = {.status = 429, .body = too_long},
                  c = {.status = 200, .body = ok}, d = {.status = 429, .body = ok};
    assert(ratelimit_retry_after(&a, 5.0) == 0.75); // retried after Discord's wait
    assert(ratelimit_retry_after(&b, 5.0) == 0);    // too long to hold the request
    assert(ratelimit_retry_after(&c, 5.0) == 0);    // not limited
    assert(ratelimit_retry_after(&d, 5.0) == 0);    // limited without a wait: not retried
    assert(ratelimit_retry_after(NULL, 5.0) == 0);
}

// Voice audio: Opus, VAD, RTP (with the extension and padding), the transport packet, the
// playback queue and mixer, the loopback rule of the audio socket.
static void test_audio(void)
{
    OpusEncoder *e = vau_encoder_new();
    OpusDecoder *d = vau_decoder_new();
    assert(e && d);
    // A square tone, ten frames. The decoded energy of the later frames must be near the input.
    int16_t pcm[VAU_FRAME], out[2 * VAU_FRAME];
    uint8_t opus[VAU_MAX_PKT];
    double in_e = 0, out_e = 0;
    for (int f = 0; f < 10; f++) {
        for (int i = 0; i < VAU_FRAME; i++)
            pcm[i] = (f * VAU_FRAME + i) % 100 < 50 ? 6000 : -6000;
        int n = opus_encode(e, pcm, VAU_FRAME, opus, sizeof opus);
        assert(n > 0 && (f < 5 || n < 200)); // 64 kbps is about 160 bytes per 20 ms once warmed up
        assert(opus_decode(d, opus, n, out, VAU_FRAME, 0) == VAU_FRAME);
        if (f >= 5)
            for (int i = 0; i < VAU_FRAME; i++) {
                in_e += (double)pcm[i] * pcm[i];
                out_e += (double)out[2 * i] * out[2 * i];
            }
    }
    double ratio = out_e / in_e;
    assert(ratio > 0.5 && ratio < 2.0);
    // A lost packet comes back from the copy in the next one (a rising tone, so frames differ).
    double same = 0, want = 0, back = 0;
    for (int f = 0; f < 12; f++) {
        for (int i = 0; i < VAU_FRAME; i++) {
            const double t = (f * VAU_FRAME + i) / 48000.0;
            pcm[i] = (int16_t)(8000 * sin(2 * M_PI * (200 + 400 * t) * t));
        }
        int n = opus_encode(e, pcm, VAU_FRAME, opus, sizeof opus);
        assert(n > 0);
        if (f == 10) // lost
            continue;
        if (f == 11) {
            assert(opus_packet_has_lbrr(opus, n) == 1);
            assert(opus_decode(d, opus, n, out, VAU_FRAME, 1) == VAU_FRAME);
            opus_int32 ahead;
            opus_encoder_ctl(e, OPUS_GET_LOOKAHEAD(&ahead));
            for (int i = 0; i < VAU_FRAME; i++) {
                const double t = (10 * VAU_FRAME + i - ahead) / 48000.0;
                const double x = 8000 * sin(2 * M_PI * (200 + 400 * t) * t);
                same += x * out[2 * i], want += x * x, back += (double)out[2 * i] * out[2 * i];
            }
        } else {
            assert(opus_decode(d, opus, n, out, VAU_FRAME, 0) == VAU_FRAME);
        }
    }
    assert(same / sqrt(want * back) > 0.9);
    opus_encoder_destroy(e);
    opus_decoder_destroy(d);

    // VAD: speech starts it (soft speech at the controller's mic too), and it holds for
    // 800 ms after the last speech frame so it does not drop out between words.
    vau_vad v = {0};
    int16_t quiet[VAU_FRAME] = {0}, loud[VAU_FRAME], soft[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++) {
        loud[i] = i % 100 < 50 ? 6000 : -6000;
        soft[i] = i % 100 < 50 ? 200 : -200;
    }
    assert(vau_vad_frame(&v, quiet, VAU_FRAME) == 0);
    assert(vau_vad_frame(&v, loud, VAU_FRAME) == 1);
    for (int i = 0; i < 39; i++)
        assert(vau_vad_frame(&v, quiet, VAU_FRAME) == 1);
    assert(vau_vad_frame(&v, quiet, VAU_FRAME) == 0);
    assert(vau_vad_frame(&v, soft, VAU_FRAME) == 1);

    // RTP: a plain header, then one with CSRC-less extension (body 4 bytes) and 2 padding octets.
    uint8_t h[12];
    vau_rtp_header(h, 0xfffe, 0x01020304, 0xaabbccdd);
    vau_rtp r;
    assert(vau_rtp_parse(h, 12, &r) == 0 && r.seq == 0xfffe && r.ts == 0x01020304 && r.ssrc == 0xaabbccdd);
    assert(r.off == 12 && r.len == 0);
    uint8_t ext[] = {0xb0, 0x78, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0xbe, 0xde, 0, 1, 0x10, 0x20, 0x30, 0x40,
                     'a', 'b', 'c', 0, 2};
    assert(vau_rtp_parse(ext, sizeof ext, &r) == 0 && r.off == 20 && r.len == 3 && ext[r.off] == 'a');
    ext[1] = 0x79; // not Opus
    assert(vau_rtp_parse(ext, sizeof ext, &r) == -1);
    assert(vau_rtp_parse(h, 11, &r) == -1);

    // Transport: a sealed packet with an extension opens to its Opus payload (ext stripped).
    uint8_t key[32];
    for (int i = 0; i < 32; i++)
        key[i] = (uint8_t)(i * 7 + 3);
    uint8_t sealed[64], got[64];
    ext[1] = 0x78;
    size_t sn = voice_gcm_seal(key, 7, ext, sizeof ext, sealed, sizeof sealed);
    assert(sn == sizeof ext + 20);
    vau_rtp rtp = {0};
    vau_refusal why;
    assert(vau_open_packet(NULL, key, sealed, sn, got, sizeof got, &rtp, &why) == 3 && memcmp(got, "abc", 3) == 0);
    assert(rtp.ssrc == 2 && !rtp.silence); // the ssrc bytes of the ext packet above
    key[0] ^= 1;
    assert(vau_open_packet(NULL, key, sealed, sn, got, sizeof got, &rtp, &why) == 0 && why == VAU_BAD_KEY);
    key[0] ^= 1;
    sealed[1] = 200; // a report, not voice
    assert(vau_open_packet(NULL, key, sealed, sn, got, sizeof got, &rtp, &why) == 0 && why == VAU_NOT_VOICE);
    // The silence frame is never decrypted, and our own send path packs the same way.
    uint8_t silence[3] = {0xf8, 0xff, 0xfe};
    size_t built = vau_build_packet(NULL, key, 9, 1, 960, 3, silence, 3, sealed, sizeof sealed);
    assert(built == 12 + 3 + 20);
    assert(vau_open_packet(NULL, key, sealed, built, got, sizeof got, &rtp, NULL) == 3 && rtp.ssrc == 9 && rtp.silence);

    // The mixer adds and limits (the friends' buffers have tests/voice_jitter.c).
    int16_t one[2 * VAU_FRAME], two[2 * VAU_FRAME], mixed[2 * VAU_FRAME];
    for (int i = 0; i < 2 * VAU_FRAME; i++)
        one[i] = 1000, two[i] = -300;
    int32_t acc[2 * VAU_FRAME] = {0};
    vau_mix_add(acc, one, 100);
    vau_mix_add(acc, one, 100);
    vau_mix_add(acc, two, 100);
    vau_mix_out(acc, mixed);
    assert(mixed[0] == 1700);
    memset(acc, 0, sizeof acc);
    for (int i = 0; i < 2 * VAU_FRAME; i++)
        one[i] = i % 2 ? INT16_MAX : INT16_MIN;
    vau_mix_add(acc, one, 100);
    for (int i = 0; i < 2 * VAU_FRAME; i++)
        assert(acc[i] == one[i]);
    vau_mix_add(acc, one, 0);
    vau_mix_add(acc, one, 50);
    assert(acc[0] == -49152 && acc[1] == 49150);
    memset(acc, 0, sizeof acc);
    for (int i = 0; i < 99; i++)
        vau_mix_add(acc, one, 200);
    assert(acc[0] * 10 / 5 == -12976128 && acc[1] * 10 / 5 == 12975732);
    for (int i = 0; i < 2 * VAU_FRAME; i++)
        acc[i] = i % 2 ? 40000 : -40000;
    vau_mix_out(acc, mixed);
    assert(mixed[0] < -29000 && mixed[0] > -29300);
    assert(mixed[1] == -mixed[0]); // linked channels, with 1 dB of headroom

    // The audio socket serves loopback only.
    assert(vau_loopback(htonl(0x7f000001)));
    assert(!vau_loopback(htonl(0x0a000001)));

    cJSON *j = parse_free(voice_json_speaking(1, 42));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "op")) == 5);
    cJSON *dd = cJSON_GetObjectItem(j, "d");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(dd, "speaking")) == 1);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(dd, "ssrc")) == 42);
    cJSON_Delete(j);
}

// The gateway's reading of close codes and its wait between connections (gateway_run).
static void test_gateway_rules(void)
{
    assert(gateway_close_action(4004) == GATEWAY_STOP); // signed out
    for (int code = 4010; code <= 4014; code++)
        assert(gateway_close_action(code) == GATEWAY_STOP);
    assert(gateway_close_action(4007) == GATEWAY_FRESH && gateway_close_action(4009) == GATEWAY_FRESH);
    assert(gateway_close_action(1000) == GATEWAY_KEEP && gateway_close_action(4000) == GATEWAY_KEEP);
    assert(gateway_close_action(-1) == GATEWAY_KEEP); // dropped: resume
    const int waits[] = {1, 2, 4, 8, 15, 15};
    for (int i = 1; i < 6; i++)
        assert(gateway_next_wait(waits[i - 1]) == waits[i]); // never above 15 s
}

static char *dup_text(const char *s, size_t n)
{
    char *b = malloc(n + 1);
    memcpy(b, s, n);
    b[n] = 0;
    return b;
}

// HTTP/1.0 replies as exchange() collects them (reads until close, in any pieces).
static void test_http_parse(void)
{
    const char ok[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n{\"a\":\"x\\r\\n\\r\\ny\"}";
    http_response r = http_parse_reply(dup_text(ok, sizeof ok - 1), sizeof ok - 1);
    assert(r.status == 200 && r.body && strcmp(r.body, "{\"a\":\"x\\r\\n\\r\\ny\"}") == 0);
    free(r.body);
    const char bin[] = "HTTP/1.0 200 OK\r\n\r\n\x89PNG\0\0\x01"; // a picture: body_len, not strlen
    r = http_parse_reply(dup_text(bin, sizeof bin - 1), sizeof bin - 1);
    assert(r.status == 200 && r.body_len == 7 && memcmp(r.body, "\x89PNG\0\0\x01", 7) == 0);
    free(r.body);
    const char empty[] = "HTTP/1.1 204 No Content\r\n\r\n";
    r = http_parse_reply(dup_text(empty, sizeof empty - 1), sizeof empty - 1);
    assert(r.status == 204 && r.body_len == 0 && r.body && !r.body[0]);
    free(r.body);
    const char cut[] = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"; // the connection ended in the head
    r = http_parse_reply(dup_text(cut, sizeof cut - 1), sizeof cut - 1);
    assert(r.status == -1 && !r.body);
    const char junk[] = "<html>no status line</html>\r\n\r\n";
    r = http_parse_reply(dup_text(junk, sizeof junk - 1), sizeof junk - 1);
    assert(r.status == -1 && !r.body);
}

struct rtp_seen {
    size_t count, bytes;
    int markers, fu_starts, fu_ends;
    uint8_t first[4];
};

static void seen_payload(void *user, const uint8_t *p, size_t len, int marker)
{
    struct rtp_seen *s = user;
    assert(len <= 102); // mtu 100, + the FU indicator and header
    if (s->count == 0)
        memcpy(s->first, p, 4);
    s->count++;
    s->bytes += len;
    s->markers += marker;
    if ((p[0] & 0x1f) == 28) {
        s->fu_starts += !!(p[1] & 0x80);
        s->fu_ends += !!(p[1] & 0x40);
        assert((p[1] & 0x1f) == 5); // the fragmented NAL's own type (IDR)
    }
}

// Go Live's packetiser: SPS whole, a 250-byte IDR in three FU-A fragments, one marker.
static void test_h264_packetize(void)
{
    uint8_t au[4 + 8 + 3 + 250];
    size_t n = 0;
    memcpy(au + n, "\0\0\0\1", 4), n += 4;
    memcpy(au + n, "\x67\x42\0\x1f\xaa\xbb\xcc\xdd", 8), n += 8; // SPS (type 7), 4-byte start code
    memcpy(au + n, "\0\0\1", 3), n += 3;                            // 3-byte between slices
    au[n] = 0x65; // IDR (type 5), NRI 3
    for (int i = 1; i < 250; i++)
        au[n + i] = (uint8_t)(i | 1); // no start code inside
    n += 250;
    size_t pos = 0, len;
    const uint8_t *nal = h264_next_nal(au, n, &pos, &len);
    assert(nal == au + 4 && len == 8);
    nal = h264_next_nal(au, n, &pos, &len);
    assert(nal == au + 15 && len == 250);
    assert(!h264_next_nal(au, n, &pos, &len));
    struct rtp_seen s = {0};
    h264_packetize(au, n, 100, seen_payload, &s);
    assert(s.count == 1 + 3 && s.markers == 1 && s.fu_starts == 1 && s.fu_ends == 1);
    assert(s.first[0] == 0x67);                 // the SPS went whole
    assert(s.bytes == 8 + 249 + 3 * 2);         // the IDR's header byte becomes the FU bytes
    struct rtp_seen none = {0};
    h264_packetize((const uint8_t *)"\1\2\3", 3, 100, seen_payload, &none); // no start code: nothing
    assert(none.count == 0);
}

struct h265_seen {
    uint8_t payload[16][1503];
    size_t len[16], count;
    int marker[16];
};

static void seen_h265(void *user, const uint8_t *p, size_t len, int marker)
{
    struct h265_seen *s = user;
    assert(s->count < 16 && len >= 2 && len <= sizeof s->payload[0]);
    memcpy(s->payload[s->count], p, len);
    s->len[s->count] = len;
    s->marker[s->count++] = marker;
}

static void test_h265_packetize(void)
{
    // One single NAL followed by a fragmented key; mixed Annex-B start code sizes.
    uint8_t au[4 + 3 + 3 + 252];
    memcpy(au, "\0\0\0\1\x40\x01\x55\0\0\1", 10);
    uint8_t *nal = au + 10;
    nal[0] = (20 << 1) | 0x81; // exercise F and LayerId MSB preservation
    nal[1] = 0xad; // remaining LayerId and TID
    memset(nal + 2, 0x77, 250);
    struct h265_seen s = {0};
    h265_packetize(au, sizeof au, 100, seen_h265, &s);
    assert(s.count == 4 && s.len[0] == 3 && !s.marker[0]);
    assert(!memcmp(s.payload[0], au + 4, 3));
    size_t off = 2;
    for (size_t i = 1; i < s.count; i++) {
        assert(s.payload[i][0] == (0x81 | (49 << 1)) && s.payload[i][1] == 0xad);
        assert((s.payload[i][2] & 0x3f) == 20);
        assert(!!(s.payload[i][2] & 0x80) == (i == 1));
        assert(!!(s.payload[i][2] & 0x40) == (i == 3));
        assert(s.marker[i] == (i == 3));
        assert(s.len[i] == (i == 3 ? 53u : 103u));
        assert(!memcmp(s.payload[i] + 3, nal + off, s.len[i] - 3));
        off += s.len[i] - 3;
    }
    assert(off == 252);
    // Tiny/invalid inputs: no reads past a header, no zero-chunk loops.
    const uint8_t short_nal[] = {0, 0, 1, 0x40};
    const uint8_t empty[] = {0, 0, 1};
    const uint8_t header[] = {0, 0, 1, 0x28, 1};
    s.count = 0;
    h265_packetize(short_nal, sizeof short_nal, 100, seen_h265, &s);
    h265_packetize(empty, sizeof empty, 100, seen_h265, &s);
    h265_packetize(header, sizeof header, 0, seen_h265, &s);
    h265_packetize(header, sizeof header, 1, seen_h265, &s);
    h265_packetize(NULL, 0, 100, seen_h265, &s);
    h265_packetize((const uint8_t *)"abc", 3, 100, seen_h265, &s);
    assert(!s.count);
    h265_packetize(header, sizeof header, 2, seen_h265, &s);
    assert(!s.count);
    h265_packetize(header, sizeof header, 3, seen_h265, &s);
    assert(s.count == 1 && s.len[0] == 2 && s.marker[0]);
    const uint8_t trailing_bad[] = {0, 0, 1, 0x28, 1, 0, 0, 1, 0x40, 0, 0, 1};
    s.count = 0;
    h265_packetize(trailing_bad, sizeof trailing_bad, 3, seen_h265, &s);
    assert(s.count == 1 && s.marker[0]);
    // A NAL just above mtu still needs two FUs (S and E must never coexist).
    const uint8_t borderline[] = {0,0,1,0x28,1,0x77,0x88};
    s.count = 0;
    h265_packetize(borderline, sizeof borderline, 3, seen_h265, &s);
    assert(s.count == 2 && s.payload[0][2] == (0x80 | 20) && s.payload[1][2] == (0x40 | 20));
    assert(!s.marker[0] && s.marker[1]);
    // Oversized requested MTU is bounded by the packetizer's stack buffer.
    uint8_t big[4 + 3202];
    memcpy(big, "\0\0\0\1\x28\x01", 6);
    memset(big + 6, 0x77, sizeof big - 6);
    s.count = 0;
    h265_packetize(big, sizeof big, (size_t)-1, seen_h265, &s);
    assert(s.count == 3 && s.len[0] == 1503 && s.len[1] == 1503 && s.len[2] == 203);
    assert(!s.marker[0] && !s.marker[1] && s.marker[2]);
}

// The headset's rate conversion: a 1 kHz tone keeps its level from 64 to 48 kHz and from
// 16 to 48 kHz; 12 kHz is removed on the way from 48 to 16 kHz (above its 8 kHz limit).
static double tone_amp(int fin, int up, int down, double f)
{
    static float in[64000], out[64000];
    rs_state r;
    assert(rs_init(&r, up, down) == 0);
    for (int i = 0; i < fin; i++)
        in[i] = 0.5f * (float)sin(2 * M_PI * f * i / fin);
    const int m = rs_process(&r, in, fin, out, 64000), fout = fin * up / down;
    assert(m == fout);
    double s = 0, c = 0;
    for (int i = 200; i < m; i++) {
        s += out[i] * sin(2 * M_PI * f * i / fout);
        c += out[i] * cos(2 * M_PI * f * i / fout);
    }
    return 2 * sqrt(s * s + c * c) / (m - 200);
}

static void test_overlay_line(void)
{
    char line[4096];
    overlay_person p[3] = {{"1", "1_ab", "Ana", 'm'}, {"2", "", "Ki|m,o~", '-'}, {"3", "3_cd", "Mira", 't'}};
    overlay_headset bt = {1, 2, "68:A5:93:5E:57:B2", {"68:A5:93:5E:57:B2", "00:1B:66:00:00:02"}, {"Air;Pods^", "Buds"}};
    overlay_line(line, sizeof line, 'c', 'o', 1, "", 0, "Raid Night", "42:10", "720p", "0.5.5", &bt, p, 3, "");
    // Talking first; the line's separators in a name become spaces.
    assert(strcmp(line, "3|c|o|1||0|Raid Night|42:10|720p|0.5.5|1~68:A5:93:5E:57:B2~68:A5:93:5E:57:B2^Air Pods ;"
                        "00:1B:66:00:00:02^Buds|3~3_cd~Mira~t,1~1_ab~Ana~m,2~~Ki m o ~-") == 0);
    overlay_headset none = {0};
    char room[64] = {0};
    memset(room, 'w', 63);
    overlay_line(line, sizeof line, 'c', 'o', 1, "", 0, room, "", "", "", &none, p, 0, "");
    assert(strstr(line, room));
    const char *settings = "3.10.10.2.5.12.1.2.1.4.1.3.3.10.1.1048575.2.4";
    overlay_line(line, sizeof line, 'c', 'o', 1, "", 0, "Raid", "", "", settings, &none, p, 0, "");
    assert(strstr(line, "|3.10.10.2.5.12.1.2.1.4.1.3.3.10.1.1048575.2.4|0~~|"));
    // Live must not keep mode 1's card up when nobody talks.
    assert(!overlay_glance_enabled(1, 0));
    overlay_line(line, sizeof line, 'c', 'm', overlay_glance_enabled(1, 0), "18:42", 3, "R", "", "", "", &none, p, 0, "");
    assert(strcmp(line, "3|c|m|0|18:42|3|R||||0~~|") == 0);
    // Your Discord status: a second letter after "me", never past the buffer.
    overlay_own_status(line, sizeof line, 0);
    assert(strcmp(line, "3|c|m|0|18:42|3|R||||0~~|") == 0);
    overlay_own_status(line, sizeof line, 'd');
    assert(strcmp(line, "3|c|md|0|18:42|3|R||||0~~|") == 0);
    overlay_own_status(line, (int)strlen(line) + 1, 'i');
    overlay_own_status(line, 0, 'i');
    assert(strcmp(line, "3|c|md|0|18:42|3|R||||0~~|") == 0);
    // More than fits: whole people only.
    overlay_person many[40];
    for (int i = 0; i < 40; i++) {
        snprintf(many[i].id, sizeof many[i].id, "1234567890123456789");
        snprintf(many[i].avatar, sizeof many[i].avatar, "1234567890123456789_0123456789abcdef0123456789abcdef");
        snprintf(many[i].name, sizeof many[i].name, "Ünïcödé %02d", i);
        many[i].flag = '-';
    }
    const int n = overlay_line(line, sizeof line, 'c', 'o', 1, "", 0, "A room", "1:00:00", "1080p", "", &none, many, 40, "");
    assert(n <= 2047 && (int)strlen(line) == n && line[n - 2] == '~' && line[n - 1] == '-');
    usb_headset_device usb[3] = {{0}};
    usb[0].vid = 4660; usb[0].pid = 22136; usb[0].can_record = 1;
    snprintf(usb[0].name, sizeof usb[0].name, "Mic|,;:~%% é");
    usb[1].vid = 4660; usb[1].pid = 22137; usb[1].can_play = 1;
    snprintf(usb[1].name, sizeof usb[1].name, "DAC");
    const int audio_len = overlay_audio_field(line, sizeof line, 1, "AirPods", 1, usb, 3, 4, 4, 4660, 22136, 4660, 22136, NULL, NULL);
    assert(audio_len == (int)strlen(line));
    assert(!strcmp(line, "4660.22136.4660.22136;in:3:0.0.0~Automatic,1.0.0~TV / Controller,3.0.0~AirPods,4.4660.22136~Mic%7C%2C%3B%3A%7E%25 %C3%A9;out:0:0.0.0~Automatic,1.0.0~TV / Controller,3.0.0~AirPods,4.4660.22137~DAC"));
    overlay_audio_field(line, sizeof line, 0, "", 0, usb, 3, 4, 4, 4660, 22137, 4660, 22136, NULL, NULL);
    assert(strstr(line, "4660.22137.4660.22136;in:2:") && strstr(line, ";out:2:"));
    overlay_audio_field(line, sizeof line, 0, "AirPods", 0, usb, 0, 3, 3, 0, 0, 0, 0, NULL, NULL);
    assert(!strcmp(line, "0.0.0.0;in:0:0.0.0~Automatic,1.0.0~TV / Controller;out:2:0.0.0~Automatic,1.0.0~TV / Controller,3.0.0~AirPods"));
    assert(!overlay_audio_field(line, 32, 0, "", 0, usb, 0, 0, 0, 0, 0, 0, 0, NULL, NULL) && !line[0]);
    usb[0].active_in = 1; usb[1].active_out = 1;
    overlay_audio_field(line, sizeof line, 1, "AirPods", 1, usb, 3, 0, 0, 9, 9, 8, 8, "usb_headset", "usb_headset");
    assert(strstr(line, ";out:0:0.0.0~Automatic (DAC),"));
    assert(strstr(line, ";in:0:0.0.0~Automatic (Mic%7C%2C%3B%3A%7E%25 %C3%A9),"));
    overlay_audio_field(line, sizeof line, 1, "AirPods", 1, usb, 3, 0, 0, 0, 0, 0, 0, "bluetooth", "app");
    assert(strstr(line, ";out:0:0.0.0~Automatic (AirPods),"));
    assert(strstr(line, ";in:0:0.0.0~Automatic (TV / Controller),"));
    overlay_audio_field(line, sizeof line, 1, "AirPods", 1, usb, 3, 1, 0, 0, 0, 0, 0, "bluetooth", "app");
    assert(strstr(line, ";out:1:0.0.0~Automatic,")); // a device picked: Automatic names nothing
    overlay_audio_field(line, sizeof line, 1, "AirPods", 1, usb, 3, 0, 0, 0, 0, 0, 0, "controller", "remote_play");
    assert(strstr(line, ";in:0:0.0.0~Automatic (TV / Controller),"));
    assert(strstr(line, ";out:0:0.0.0~Automatic (TV / Controller),"));
    overlay_audio_field(line, sizeof line, 1, "", 0, usb, 0, 2, 2, 0, 0, 0, 0, "app", "app");
    assert(strstr(line, ";in:1:") && strstr(line, ";out:1:") && !strstr(line, "USB controller"));
    const char *long_bt = "xxxxxxxxxxxxxxxxxxxxxxxxxxé long"; // 26 ASCII bytes, then a split UTF-8 character.
    overlay_audio_field(line, sizeof line, 0, long_bt, 1, usb, 0, 0, 0, 0, 0, 0, 0, "bluetooth", "bluetooth");
    assert(strstr(line, "0.0.0~Automatic (xxxxxxxxxxxxxxxxxxxxxxxxxx),"));
    usb_headset_device many_usb[8] = {{0}};
    for (int i = 0; i < 8; i++) {
        many_usb[i].vid = 1; many_usb[i].pid = i + 1;
        many_usb[i].can_record = many_usb[i].can_play = 1;
        snprintf(many_usb[i].name, sizeof many_usb[i].name, "Device %d", i);
    }
    overlay_audio_field(line, sizeof line, 1, "AirPods", 1, many_usb, 8, 4, 4, 1, 8, 1, 8, NULL, NULL);
    assert(strstr(line, ";in:3:") && strstr(line, ";out:3:") && strstr(line, "4.1.8~Device 7"));
    int commas = 0;
    for (const char *p = line; *p; p++) commas += *p == ',';
    assert(commas == 10); // Six per direction, with saved device retained despite inventory order.
    // R14-9: overlay audio picker applies the same USB policy filter as app audio_devices.hpp.
    {
        usb_headset_device pol[2] = {{0}};
        pol[0].vid = 0x1111; pol[0].pid = 0x0001; pol[0].can_play = pol[0].can_record = 1; pol[0].kernel_driver_attached = 0;
        snprintf(pol[0].name, sizeof pol[0].name, "RawDAC");
        pol[1].vid = 0x2222; pol[1].pid = 0x0002; pol[1].can_play = pol[1].can_record = 1; pol[1].kernel_driver_attached = 1;
        snprintf(pol[1].name, sizeof pol[1].name, "Ps5Headset");
        // Policy 0 (Automatic / unsupported only): shows RawDAC, hides PS5-held Ps5Headset.
        overlay_audio_field_policy(line, sizeof line, 0, "", 0, pol, 2, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
        assert(strstr(line, "RawDAC") && !strstr(line, "Ps5Headset"));
        // Policy 1 (Always) and 2 (Manual): show both devices.
        overlay_audio_field_policy(line, sizeof line, 0, "", 0, pol, 2, 1, 0, 0, 0, 0, 0, 0, NULL, NULL);
        assert(strstr(line, "RawDAC") && strstr(line, "Ps5Headset"));
        overlay_audio_field_policy(line, sizeof line, 0, "", 0, pol, 2, 2, 0, 0, 0, 0, 0, 0, NULL, NULL);
        assert(strstr(line, "RawDAC") && strstr(line, "Ps5Headset"));
        // Policy 3 (Off): hides all USB devices.
        overlay_audio_field_policy(line, sizeof line, 0, "", 0, pol, 2, 3, 0, 0, 0, 0, 0, 0, NULL, NULL);
        assert(!strstr(line, "RawDAC") && !strstr(line, "Ps5Headset"));
    }

    // Exercise the same full-line assembly as compose(), with real and worst-case names.
    const char *airpods = "Abhiram’s AirPods Pro - Find";
    snprintf(many_usb[0].name, sizeof many_usb[0].name, "Headphone Zone x ddHiFi DAC");
    snprintf(many_usb[1].name, sizeof many_usb[1].name, "Jabra Evolve2 30 SE");
    memset(many_usb[2].name, 'x', sizeof many_usb[2].name - 1);
    // Long UTF-8 names whose every byte needs escaping on the wire.
    for (int i = 3; i < 8; ++i) {
        many_usb[i].name[0] = 0;
        for (int j = 0; j < 40; ++j) strcat(many_usb[i].name, "’");
    }
    char audio[1440];
    const int full_audio_len = overlay_audio_field(audio, sizeof audio, 1, airpods, 1, many_usb, 8, 4, 4, 1, 1, 1, 3, NULL, NULL);
    assert(full_audio_len == (int)strlen(audio) && full_audio_len < (int)sizeof audio);
    assert(strstr(audio, "Abhiram%E2%80%99s AirPods") && strstr(audio, "Headphone Zone x ddHiFi DAC") &&
           strstr(audio, "Jabra Evolve2 30 SE") && strstr(audio, "xxxxxxxxxxxxxxxxxxxxxxxxxxxx"));
    for (const char *name = audio; *name; ++name)
        if (*name == '%') {
            assert(name[1] && name[2] && strspn(name + 1, "0123456789ABCDEF") >= 2);
            name += 2;
        }
    // Even a small supplied cap either holds complete fields/entries, or emits nothing.
    for (int cap = 1; cap <= 2048; ++cap) {
        char *bounded = malloc((size_t)cap + 1);
        assert(bounded);
        memset(bounded, 0x5a, (size_t)cap + 1);
        int used = overlay_line(bounded, cap - 1, 'c', 'o', 1, "18:42", 8, "A room", "1:00:00", "1080p", "",
                                &bt, many, 40, audio);
        assert(used >= 0 && used < cap && bounded[cap] == 0x5a);
        if (cap == 1) { assert(!used && bounded[0] == 0x5a); free(bounded); continue; }
        assert((int)strlen(bounded) == used);
        if (cap == 2048) assert(used > full_audio_len);
        if (used) {
            const char *tail = bounded + used - full_audio_len;
            assert(tail > bounded && tail[-1] == '|' && !strcmp(tail, audio));
            // The people field ends on a complete entry, even when people were omitted.
            assert(tail[-2] == '|' || (tail[-3] == '~' && tail[-2] == '-'));
            memmove(bounded + 4, bounded + 3, (size_t)used - 2);
            bounded[3] = '7'; // compose()'s heartbeat uses its reserved byte.
            assert((int)strlen(bounded) == used + 1 && used + 1 < cap);
            if (cap == 2048) assert(used + 1 < 2048 && strstr(bounded, "3|c7|"));
        }
        assert(bounded[cap] == 0x5a);
        free(bounded);
    }
    // All-escaped names and maximum IDs still fit the audio encoder's local buffers.
    for (int i = 0; i < 8; ++i) many_usb[i].vid = many_usb[i].pid = 65535;
    many_usb[3].active_out = many_usb[3].active_in = 1;
    const int escaped_len = overlay_audio_field(audio, sizeof audio, 0, many_usb[3].name, 1,
        many_usb + 3, 5, 0, 0, 65535, 65535, 65535, 65535, "usb_headset", "usb_headset");
    assert(escaped_len > 0 && escaped_len == (int)strlen(audio) && escaped_len < (int)sizeof audio);
    assert(strstr(audio, "~Automatic (%E2%80%99%E2%80%99"));
}

// send.bin: the overlay's typed message, and the JSON body it is posted with.
static void write_outbox_to(const char *path, uint64_t magic, uint64_t seq, uint32_t len, const char *channel,
                            const char *text)
{
    static struct {
        uint64_t signature, seq;
        uint32_t len, reserved;
        char channel[24];
        char text[8192];
    } box;
    assert(sizeof box == 8240); // protocol.hpp Outbox
    memset(&box, 0, sizeof box);
    memcpy(box.channel, channel, strlen(channel) < sizeof box.channel ? strlen(channel) : sizeof box.channel);
    box.signature = magic;
    box.seq = seq;
    box.len = len;
    memcpy(box.text, text, strlen(text) < sizeof box.text ? strlen(text) : sizeof box.text);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(&box, 1, sizeof box, f) == sizeof box);
    fclose(f);
}

static void write_outbox(const char *path, uint64_t magic, uint64_t seq, uint32_t len, const char *text)
{
    write_outbox_to(path, magic, seq, len, "", text);
}

static char outbox_chan[24];
static uint64_t read_outbox(const char *path, char *text, size_t cap)
{
    return overlay_read_outbox(path, text, cap, outbox_chan, sizeof outbox_chan);
}

static void test_outbox(void)
{
    static char text[8193];
    const char *path = "build/host/send-test.bin";
    const uint64_t magic = 0x31434f504c564f44ULL;
    const char *msg = "caf\xc3\xa9 \xe2\x82\xac \"quoted\" \\ line\nbreak, and more than 48 characters long";
    write_outbox(path, magic, 77, (uint32_t)strlen(msg), msg);
    assert(read_outbox(path, text, sizeof text) == 77 && strcmp(text, msg) == 0);
    assert(read_outbox(path, text, sizeof text) == 77); // the same file again: the same seq (the feed skips it)
    write_outbox(path, magic ^ 1, 78, 3, "abc"); // wrong magic
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox(path, magic, 79, 8193, "abc"); // longer than the buffer
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox(path, magic, 80, 0, ""); // empty
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox(path, magic, 81, 3, "abc");
    assert(read_outbox(path, text, 3) == 0); // no room for the NUL
    memset(text, 0x78, 8192);
    text[8192] = 0;
    write_outbox(path, magic, 82, 8192, text);
    assert(read_outbox(path, text, sizeof text) == 82 && strlen(text) == 8192);
    FILE *f = fopen(path, "wb"); // a short file
    assert(f && fwrite("short", 1, 5, f) == 5);
    fclose(f);
    assert(read_outbox(path, text, sizeof text) == 0);
    remove(path);
    assert(read_outbox(path, text, sizeof text) == 0); // missing
    // The chat's channel: digits, "" for the call's own chat; anything else is not valid (it goes into a URL).
    write_outbox_to(path, magic, 90, 2, "1234567890123456789", "hi");
    assert(read_outbox(path, text, sizeof text) == 90 && strcmp(text, "hi") == 0 && strcmp(outbox_chan, "1234567890123456789") == 0);
    write_outbox_to(path, magic, 91, 2, "", "hi");
    assert(read_outbox(path, text, sizeof text) == 91 && outbox_chan[0] == 0);
    write_outbox_to(path, magic, 92, 2, "12/../34", "hi");
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox_to(path, magic, 93, 2, "12 34", "hi");
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox_to(path, magic, 94, 2, "123456789012345678901234", "hi"); // 24 digits: no NUL, too long
    assert(read_outbox(path, text, sizeof text) == 0);
    write_outbox_to(path, magic, 95, 2, "12345678901234567890123", "hi"); // 23: the longest
    assert(read_outbox(path, text, sizeof text) == 95);
    write_outbox_to(path, magic, 96, 2, "-1", "hi");
    assert(read_outbox(path, text, sizeof text) == 0);
    remove(path);

    char *json = chat_message_json("123", msg, NULL, NULL, NULL);
    cJSON *j = cJSON_Parse(json);
    assert(j && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "content")), msg) == 0);
    assert(cJSON_IsFalse(cJSON_GetObjectItem(j, "tts")) && cJSON_GetObjectItem(j, "flags")->valueint == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "mobile_network_type")), "unknown") == 0);
    assert(!cJSON_GetObjectItem(j, "nonce") && !cJSON_GetObjectItem(j, "sticker_ids"));
    assert(strstr(json, "\\\"quoted\\\"") && strstr(json, "\\n") && !strchr(json, '\n')); // escaped, one line
    cJSON_Delete(j);
    free(json);
    json = chat_message_json("123", "hi", "42", "7", "9");
    j = cJSON_Parse(json);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(j, "nonce")), "42") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(j, "sticker_ids"), 0)), "7") == 0);
    cJSON *ref = cJSON_GetObjectItem(j, "message_reference");
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(ref, "channel_id")), "123") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(ref, "message_id")), "9") == 0);
    cJSON_Delete(j);
    free(json);
}

// A 6x6 RGB PNG (Sub and Paeth filtered rows) through png_circle, and its output decoded.
static void test_png_circle(void)
{
    unsigned char raw[6 * 19];
    for (int y = 0; y < 6; y++) {
        raw[y * 19] = y % 2 ? 4 : 1; // Paeth, Sub: the deltas below are what each filter adds
        for (int x = 0; x < 18; x++)
            raw[y * 19 + 1 + x] = x < 3 ? (x == 0 ? 200 : 40) : 0;
    }
    unsigned char z[256];
    z_stream d = {0};
    assert(deflateInit(&d, 9) == Z_OK);
    d.next_in = raw;
    d.avail_in = sizeof raw;
    d.next_out = z;
    d.avail_out = sizeof z;
    assert(deflate(&d, Z_FINISH) == Z_STREAM_END);
    const size_t zn = sizeof z - d.avail_out;
    deflateEnd(&d);
    unsigned char png[512];
    size_t n = 0;
    static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    memcpy(png, sig, 8);
    n = 8;
    const unsigned char ihdr[13] = {0, 0, 0, 6, 0, 0, 0, 6, 8, 2, 0, 0, 0};
    struct { const char *kind; const unsigned char *data; size_t len; } chunks[] = {
        {"IHDR", ihdr, 13}, {"IDAT", z, zn}, {"IEND", NULL, 0}};
    for (int i = 0; i < 3; i++) {
        png[n++] = 0; png[n++] = 0; png[n++] = (unsigned char)(chunks[i].len >> 8); png[n++] = (unsigned char)chunks[i].len;
        memcpy(png + n, chunks[i].kind, 4);
        if (chunks[i].len)
            memcpy(png + n + 4, chunks[i].data, chunks[i].len);
        const uLong crc = crc32(0, png + n, 4 + (uInt)chunks[i].len);
        n += 4 + chunks[i].len;
        png[n++] = (unsigned char)(crc >> 24); png[n++] = (unsigned char)(crc >> 16);
        png[n++] = (unsigned char)(crc >> 8); png[n++] = (unsigned char)crc;
    }
    unsigned char *px = NULL;
    int w = 0, h = 0;
    assert(png_decode(png, n, &px, &w, &h) == 0 && w == 6 && h == 6);
    assert(px[0] == 200 && px[1] == 40 && px[3] == 255 && px[4] == 200); // Sub: each pixel adds its left one
    free(px);
    char *buf = NULL;
    size_t len = 0;
    FILE *out = open_memstream(&buf, &len);
    assert(png_circle(png, n, 32, out) == 0);
    fclose(out);
    assert(png_decode((unsigned char *)buf, len, &px, &w, &h) == 0 && w == 32 && h == 32);
    assert(px[3] == 0);                          // a corner: outside the circle
    assert(px[(16 * 32 + 16) * 4 + 3] == 255);   // the middle
    free(px);
    free(buf);
}

static void test_resample(void)
{
    assert(fabs(tone_amp(64000, 3, 4, 1000) - 0.5) < 0.01);
    assert(fabs(tone_amp(16000, 3, 1, 1000) - 0.5) < 0.01);
    assert(fabs(tone_amp(48000, 1, 3, 1000) - 0.5) < 0.01);
    assert(tone_amp(48000, 1, 3, 12000) < 0.05);
    rs_state r;
    assert(fabs(tone_amp(8000, 6, 1, 1000) - 0.5) < 0.01);
    assert(rs_init(&r, 7, 1) == -1);
}

// ---- the overlay's Chat and Mentions feed ----
static int lines_of(const char *feed, char kind)
{
    int n = 0;
    for (const char *p = feed; *p; p = strchr(p, '\n') + 1)
        n += *p == kind;
    return n;
}

static int room_joins;
// CALL_DELETE from the gateway thread while a join runs: it must wait for the join.
static atomic_int room_ending, room_ended;
static void *end_room(void *arg)
{
    cJSON *d = cJSON_Parse("{\"channel_id\":\"21\"}");
    atomic_store(&room_ending, 1);
    chat_dispatch("CALL_DELETE", d);
    cJSON_Delete(d);
    atomic_store(&room_ended, 1);
    return arg;
}
static pthread_t room_ender;
static void join_while_ending(const char *guild, const char *channel)
{
    assert(!guild && !strcmp(channel, "21"));
    assert(!pthread_create(&room_ender, NULL, end_room, NULL));
    while (!atomic_load(&room_ending)) usleep(1000);
    usleep(50000);
    assert(!atomic_load(&room_ended));
}

static void joined_room(const char *guild, const char *channel)
{
    if (guild) {
        assert(!strcmp(guild, "10"));
        assert(!strcmp(channel, "31") || !strcmp(channel, "35") || !strcmp(channel, "38"));
    } else assert(!strcmp(channel, "21"));
    room_joins++;
}

static void test_rooms(void)
{
    pthread_mutex_t setup = PTHREAD_MUTEX_INITIALIZER;
    assert(!web_room_lock(&setup, 1)); // HTTP
    const char *busy = web_room_lock(&setup, 0); // overlay during setup
    assert(busy && !strcmp(busy, "Setup is running"));
    pthread_mutex_unlock(&setup);
    assert(!web_room_lock(&setup, 0));
    pthread_mutex_unlock(&setup);
    pthread_mutex_destroy(&setup);

    // Identical refusals change chat.bin even without a Rooms page.
    static overlay_chat result;
    char first[256], again[256];
    overlay_join_result(&result, "21", busy);
    uint64_t seq = result.join_seq;
    assert(seq && overlay_chat_feed(first, sizeof first, &result, 0));
    overlay_join_result(&result, "21", busy);
    assert(result.join_seq > seq && overlay_chat_feed(again, sizeof again, &result, 0));
    assert(strcmp(first, again) && strstr(again, "\t21\tSetup is running\n"));
    seq = result.join_seq;
    memset(&result, 0, sizeof result); // account reset
    overlay_join_result(&result, "21", NULL);
    assert(result.join_seq > seq && overlay_chat_feed(again, sizeof again, &result, 0));
    assert(lines_of(again, 'J') == 1 && strstr(again, "\t21\t\n"));

    char guild[21], channel[21];
    assert(overlay_parse_join("join 0 21", guild, channel) && !*guild && !strcmp(channel, "21"));
    assert(overlay_parse_join("join 12345678901234567890 12345678901234567890", guild, channel));
    assert(!strcmp(guild, "12345678901234567890") && !strcmp(channel, guild));
    const char *bad[] = {"join", "join 0", "join  21", "join 0  21", "join 1 21 ", "join -1 21",
                         "join 1 +21", "join 0 0", "join 00 21", "join 0 021", "join 0 21x", "join 1x 21",
                         "join 123456789012345678901 2", "join 1 123456789012345678901", "join 0\t21"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        assert(!overlay_parse_join(bad[i], guild, channel));

    chat_room page[OVERLAY_ROOMS];
    int total, live, offset = 0;
    chat_reset();
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) < 0);
    cJSON *d = cJSON_Parse("{\"user\":{\"id\":\"1\"},\"users\":[{\"id\":\"2\",\"username\":\"Bob\"}],"
        "\"private_channels\":[{\"id\":\"20\",\"type\":1},{\"id\":\"21\",\"type\":3,\"name\":\"Crew\"},"
        "{\"id\":\"22\",\"type\":3,\"recipient_ids\":[\"2\"]}],"
        "\"guilds\":[{\"id\":\"10\",\"name\":\"Night Shift\",\"owner_id\":\"1\",\"channels\":[]}]}");
    chat_dispatch("READY", d);cJSON_Delete(d);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 0 && !total && !live);
    assert(!chat_join_room("", "21", joined_room));
    for (int i = 20; i <= 22; i++) {
        char call[160];
        snprintf(call, sizeof call, "{\"channel_id\":\"%d\",\"message_id\":\"%d\"}", i, i);
        d = cJSON_Parse(call);chat_dispatch("CALL_CREATE", d);cJSON_Delete(d);
        assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == i-20);
    }
    assert(!strcmp(page[0].name, "Bob") && !strcmp(page[1].name, "Crew"));
    assert(!page[1].guild[0] && !strcmp(page[1].server, "Group call") && live == 2);
    assert(page[0].count == 1 && page[1].count == 1 && !page[1].names[0]);
    assert(!chat_join_room("", "20", joined_room) && chat_join_room("", "21", joined_room));
    for (int i = 30; i <= 38; i++) {
        char json[160];
        snprintf(json, sizeof json, "{\"guild_id\":\"10\",\"id\":\"%d\",\"type\":2,\"name\":\"Raid %d\"}", i, i);
        d = cJSON_Parse(json);chat_dispatch("CHANNEL_CREATE", d);cJSON_Delete(d);
        if (i == 38) continue; // visible but empty
        for (int j = 0; j < (i == 31 ? 4 : 1); j++) {
            snprintf(json, sizeof json, "{\"guild_id\":\"10\",\"channel_id\":\"%d\",\"user_id\":\"%d\"}", i, i*10+j);
            d = cJSON_Parse(json);chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
        }
        if (i == 31) assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 4);
    }
    assert(chat_room_page("30", "", &offset, page, OVERLAY_ROOMS, &total, &live) == OVERLAY_ROOMS && total == 11 && live == 10);
    assert(page[0].ours && !page[1].ours && !page[3].ours);
    assert(!strcmp(page[0].chan, "30") && !strcmp(page[1].chan, "22") && !strcmp(page[2].chan, "21"));
    assert(!strcmp(page[3].chan, "31") && !strcmp(page[3].server, "Night Shift") && page[3].count == 4);
    assert(!strcmp(page[3].names, "Someone, Someone, Someone"));
    offset = 5;
    assert(chat_room_page("30", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 6 && !strcmp(page[4].chan, "37"));
    assert(!strcmp(page[5].chan, "38") && !page[5].count && !page[5].names[0] && live == 10);
    assert(chat_room_page("37", "37", &offset, page, OVERLAY_ROOMS, &total, &live) == 8 && !offset && !strcmp(page[0].chan, "37"));
    assert(chat_join_room("10", "31", joined_room) && !chat_join_room("11", "31", joined_room));
    assert(chat_join_room("10", "38", joined_room) && !chat_join_room("", "31", joined_room));
    d = cJSON_Parse("{\"channel_id\":\"21\",\"user_id\":\"2\"}");chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == OVERLAY_ROOMS);
    assert(!strcmp(page[1].chan, "21") && page[1].count == 1 && !strcmp(page[1].names, "Bob"));
    assert(chat_join_room("", "21", join_while_ending) && !pthread_join(room_ender, NULL) && room_ended);
    // Stale voice seats must never turn a join-only request into a new call or a ring.
    assert(!chat_call_active("21") && !chat_join_room("", "21", joined_room) && room_joins == 3);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == OVERLAY_ROOMS && total == 10 && live == 9);
    assert(!strcmp(page[0].chan, "22") && !strcmp(page[1].chan, "31"));

    // Empty stages disappear. Hidden channels and missing CONNECT stay out of both sections.
    chat_reset();
    d = cJSON_Parse("{\"user\":{\"id\":\"1\"},\"guilds\":["
        "{\"id\":\"12\",\"name\":\"beta\",\"owner_id\":\"1\",\"channels\":[{\"id\":\"32\",\"type\":2,\"name\":\"B\"}]},"
        "{\"id\":\"11\",\"name\":\"Alpha\",\"owner_id\":\"1\",\"channels\":[{\"id\":\"33\",\"type\":2,\"name\":\"A\"}]},"
        "{\"id\":\"10\",\"name\":\"alpha\",\"roles\":[{\"id\":\"10\",\"permissions\":\"1049600\"}],\"channels\":["
        "{\"id\":\"38\",\"type\":2,\"name\":\"Zoo\"},{\"id\":\"37\",\"type\":2,\"name\":\"Bar\"},"
        "{\"id\":\"36\",\"type\":2,\"name\":\"bar\"},{\"id\":\"35\",\"type\":13},"
        "{\"id\":\"34\",\"type\":2,\"permission_overwrites\":[{\"id\":\"10\",\"deny\":\"1048576\"}]},"
        "{\"id\":\"39\",\"type\":2,\"permission_overwrites\":[{\"id\":\"10\",\"deny\":\"1024\"}]}],"
        "\"voice_states\":[{\"user_id\":\"2\",\"channel_id\":\"34\"}]}]}");
    assert(d);chat_dispatch("READY", d);cJSON_Delete(d);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 5 && total == 5 && !live);
    const char *sorted[] = {"36", "37", "38", "33", "32"};
    for (int i = 0; i < 5; i++) assert(!strcmp(page[i].chan, sorted[i]) && !page[i].count);
    assert(!chat_join_room("10", "35", joined_room) && !chat_join_room("10", "34", joined_room));
    assert(!chat_join_room("10", "39", joined_room));
    d = cJSON_Parse("{\"user_id\":\"3\",\"channel_id\":\"35\"}");
    chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 6 && live == 1);
    assert(!strcmp(page[0].chan, "35") && chat_join_room("10", "35", joined_room));
    d = cJSON_Parse("{\"user_id\":\"3\",\"channel_id\":null}");
    chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
    assert(!chat_join_room("10", "35", joined_room));
    d = cJSON_Parse("{\"guild_id\":\"10\",\"id\":\"38\",\"type\":2,"
                    "\"permission_overwrites\":[{\"id\":\"10\",\"deny\":\"1048576\"}]}");
    chat_dispatch("CHANNEL_UPDATE", d);cJSON_Delete(d);
    assert(!chat_join_room("10", "38", joined_room));
    assert(chat_room_page("", "38", &offset, page, OVERLAY_ROOMS, &total, &live) == 4 && !live);

    // Two thousand channels, half occupied. Exercise both directions of an off-page
    // move and the allocation cleanup paths under the host leak checker.
    chat_reset();
    d = cJSON_Parse("{\"user\":{\"id\":\"1\"},\"guilds\":[{\"id\":\"10\",\"name\":\"Large\",\"owner_id\":\"1\"}]}");
    cJSON *g = cJSON_GetArrayItem(cJSON_GetObjectItem(d, "guilds"), 0);
    cJSON *channels = cJSON_AddArrayToObject(g, "channels"), *states = cJSON_AddArrayToObject(g, "voice_states");
    for (int i = 2047; i >= 0; i--) {
        char id[16];
        snprintf(id, sizeof id, "%d", 10000+i);
        cJSON *c = cJSON_CreateObject();
        cJSON_AddStringToObject(c, "id", id);cJSON_AddStringToObject(c, "name", id);
        cJSON_AddNumberToObject(c, "type", 2);cJSON_AddItemToArray(channels, c);
        if (i >= 1024) continue;
        cJSON *v = cJSON_CreateObject();
        cJSON_AddStringToObject(v, "user_id", id);cJSON_AddStringToObject(v, "channel_id", id);
        cJSON_AddItemToArray(states, v);
    }
    chat_dispatch("READY", d);cJSON_Delete(d);
    offset = -1;
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) < 0 && !total && !live);
    offset = 1020;
    assert(chat_room_page("", "", &offset, page, 0, &total, &live) < 0);
    assert(chat_room_page("", "", &offset, page, OVERLAY_ROOMS, &total, &live) == 8 && total == 2048 && live == 1024);
    assert(page[3].count == 1 && !page[4].count && !strcmp(page[4].chan, "11024"));
    assert(chat_room_page("", "12047", &offset, page, OVERLAY_ROOMS, &total, &live) == 8 && offset == 2040);
    assert(!strcmp(page[7].chan, "12047") && !page[7].count);
    d = cJSON_Parse("{\"user_id\":\"1\",\"channel_id\":\"12047\"}");
    chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
    assert(chat_room_page("12047", "12047", &offset, page, OVERLAY_ROOMS, &total, &live) == 8 && !offset);
    assert(live == 1025 && page[0].ours && page[0].you && !page[0].unnamed && !strcmp(page[0].names, "You"));
    d = cJSON_Parse("{\"user_id\":\"1\",\"channel_id\":null}");
    chat_dispatch("VOICE_STATE_UPDATE", d);cJSON_Delete(d);
    assert(chat_room_page("", "12047", &offset, page, OVERLAY_ROOMS, &total, &live) == 8 && offset == 2040);
    assert(live == 1024 && !strcmp(page[7].chan, "12047") && !page[7].count);
    chat_reset();
}

static void test_overlay_feed(void)
{
    char id[21];
    int volume, muted;
    assert(overlay_parse_person("person 12345678901234567890 200 1", "1", id, &volume, &muted));
    assert(!strcmp(id, "12345678901234567890") && volume == 200 && muted == 1);
    assert(overlay_parse_person("person 42 0 0", "1", id, &volume, &muted) && !volume && !muted);
    const char *bad[] = {"person 1 100 1", "person  100 0", "person 2a 100 0", "person 123456789012345678901 100 1",
                         "person 2 -1 0", "person 2 201 0", "person 2 +1 0", "person 2 100", "person 2 100 2",
                         "person 2 100 00", "person 2 100 1x", "person 2 100 1 ", "person 2 100 1\n"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        assert(!overlay_parse_person(bad[i], "1", id, &volume, &muted));

    char age[12];
    overlay_age(age, sizeof age, 0);
    assert(strcmp(age, "now") == 0);
    overlay_age(age, sizeof age, -30);
    assert(strcmp(age, "now") == 0);
    overlay_age(age, sizeof age, 59);
    assert(strcmp(age, "now") == 0);
    overlay_age(age, sizeof age, 60);
    assert(strcmp(age, "1m") == 0);
    overlay_age(age, sizeof age, 14 * 60 + 30);
    assert(strcmp(age, "14m") == 0);
    overlay_age(age, sizeof age, 3599);
    assert(strcmp(age, "59m") == 0);
    overlay_age(age, sizeof age, 3600);
    assert(strcmp(age, "1h") == 0);
    overlay_age(age, sizeof age, 3 * 3600 + 5);
    assert(strcmp(age, "3h") == 0);
    overlay_age(age, sizeof age, 86400 * 2 + 5);
    assert(strcmp(age, "2d") == 0);
    char clock[12];
    struct tm tm = {.tm_hour = 18, .tm_min = 14};
    overlay_clock(clock, sizeof clock, &tm);
    assert(strcmp(clock, "6:14 PM") == 0);
    tm = (struct tm){.tm_hour = 0, .tm_min = 5};
    overlay_clock(clock, sizeof clock, &tm);
    assert(strcmp(clock, "12:05 AM") == 0);
    tm = (struct tm){.tm_hour = 12, .tm_min = 0};
    overlay_clock(clock, sizeof clock, &tm);
    assert(strcmp(clock, "12:00 PM") == 0);
    tm = (struct tm){.tm_hour = 9, .tm_min = 7};
    overlay_clock(clock, sizeof clock, &tm);
    assert(strcmp(clock, "9:07 AM") == 0);

    // Mentions: newest first by time, no id twice, ten at most, a DM is one entry.
    static overlay_chat c;
    memset(&c, 0, sizeof c);
    overlay_mention m = {0};
    snprintf(m.id, sizeof m.id, "5");
    snprintf(m.chan, sizeof m.chan, "50");
    m.at = 1000;
    assert(overlay_mention_add(&c, &m) == 1);
    snprintf(m.id, sizeof m.id, "6");
    m.at = 3000;
    assert(overlay_mention_add(&c, &m) == 1);
    snprintf(m.id, sizeof m.id, "7");
    m.at = 2000;
    assert(overlay_mention_add(&c, &m) == 1);
    assert(c.nmen == 3 && !strcmp(c.men[0].id, "6") && !strcmp(c.men[1].id, "7") && !strcmp(c.men[2].id, "5"));
    assert(overlay_mention_add(&c, &m) == 0 && c.nmen == 3); // the same id
    for (int i = 0; i < 12; i++) {
        snprintf(m.id, sizeof m.id, "1%02d", i);
        m.at = 5000 + i;
        overlay_mention_add(&c, &m);
    }
    assert(c.nmen == OVERLAY_MENTIONS && !strcmp(c.men[0].id, "111") && !strcmp(c.men[9].id, "102"));
    snprintf(m.id, sizeof m.id, "9");
    m.at = 10; // older than the ten kept
    assert(overlay_mention_add(&c, &m) == 0 && c.nmen == OVERLAY_MENTIONS);
    memset(&c, 0, sizeof c);
    m.dm = 1;
    snprintf(m.chan, sizeof m.chan, "20");
    snprintf(m.id, sizeof m.id, "21");
    m.at = 100;
    overlay_mention_add(&c, &m);
    snprintf(m.id, sizeof m.id, "22");
    m.at = 200;
    assert(overlay_mention_add(&c, &m) == 1 && c.nmen == 1 && !strcmp(c.men[0].id, "22"));
    // R8-15: an older DM message (or same-second lower id) must not replace a newer live DM entry.
    snprintf(m.id, sizeof m.id, "19");
    m.at = 100;
    assert(overlay_mention_add(&c, &m) == 0 && c.nmen == 1 && !strcmp(c.men[0].id, "22"));
    snprintf(m.id, sizeof m.id, "20");
    m.at = 200;
    assert(overlay_mention_add(&c, &m) == 0 && c.nmen == 1 && !strcmp(c.men[0].id, "22"));
    m.dm = 0;
    snprintf(m.id, sizeof m.id, "23");
    m.at = 150; // a channel mention is its own entry
    overlay_mention_add(&c, &m);
    assert(c.nmen == 2 && !strcmp(c.men[0].id, "22") && !strcmp(c.men[1].id, "23"));

    // Messages: no id twice, twenty at most (the oldest go), edit and delete by id.
    memset(&c, 0, sizeof c);
    overlay_msg om = {0};
    for (int i = 1; i <= 25; i++) {
        snprintf(om.id, sizeof om.id, "%d", i);
        snprintf(om.text, sizeof om.text, "text %d", i);
        assert(overlay_msg_add(&c, &om) == 1);
    }
    assert(c.nmsg == OVERLAY_MSGS && !strcmp(c.msgs[0].id, "6") && !strcmp(c.msgs[19].id, "25"));
    assert(overlay_msg_add(&c, &om) == 0 && c.nmsg == OVERLAY_MSGS);
    assert(overlay_msg_edit(&c, "10", "edited") && !strcmp(c.msgs[4].text, "edited") && !overlay_msg_edit(&c, "1", "x"));
    assert(overlay_msg_remove(&c, "10") && c.nmsg == 19 && !strcmp(c.msgs[4].id, "11") && !overlay_msg_remove(&c, "10"));

    // The feed: separators in user text become spaces, fields are cut, the record layout holds.
    static char feed[OVERLAY_FEED_MAX];
    memset(&c, 0, sizeof c);
    c.kind = 'c';
    snprintf(c.chan, sizeof c.chan, "555");
    snprintf(c.title, sizeof c.title, "#raid\tnight");
    snprintf(c.sub, sizeof c.sub, "Night Shift");
    c.unseen = 2;
    c.rev = 7;
    snprintf(c.focus, sizeof c.focus, "902");
    snprintf(om.id, sizeof om.id, "901");
    snprintf(om.avatar, sizeof om.avatar, "11_ab");
    snprintf(om.name, sizeof om.name, "Mi\nra|~,");
    snprintf(om.time, sizeof om.time, "6:14 PM");
    om.mine = 1;
    char big[400];
    memset(big, 'x', sizeof big);
    big[0] = 'a';
    big[sizeof big - 1] = 0;
    memcpy(om.text, "a\tb\r\nc, d | e ", 14);
    memcpy(om.text + 14, big, sizeof om.text - 15);
    om.text[sizeof om.text - 1] = 0;
    memset(&c.msgs[0], 0, sizeof c.msgs[0]);
    c.msgs[0] = om;
    c.nmsg = 1;
    overlay_mention m2 = {0};
    snprintf(m2.id, sizeof m2.id, "903");
    snprintf(m2.chan, sizeof m2.chan, "555");
    snprintf(m2.place, sizeof m2.place, "Night Shift \xc2\xb7 #raid-night");
    snprintf(m2.name, sizeof m2.name, "Kenji");
    snprintf(m2.text, sizeof m2.text, "you coming?");
    m2.at = 1000;
    c.men[0] = m2;
    c.nmen = 1;
    int n = overlay_chat_feed(feed, sizeof feed, &c, 1000 + 14 * 60);
    assert(n == (int)strlen(feed) && feed[n - 1] == '\n');
    const char *start = "H\tc\t555\t#raid night\tNight Shift\t\t2\t902\t7\nM\t901\t11_ab\tMi ra|~,\t6:14 PM\t1\ta b  c, d | e axxx";
    assert(!strncmp(feed, start, strlen(start)));
    assert(lines_of(feed, 'H') == 1 && lines_of(feed, 'M') == 1 && lines_of(feed, 'N') == 1);
    const char *line = feed;
    for (int i = 0; i < 3; i++, line = strchr(line, '\n') + 1) { // every record: its tabs, nothing else
        int tabs = 0;
        for (const char *q = line; *q != '\n'; q++)
            tabs += *q == '\t';
        assert(tabs == (*line == 'H' ? 8 : *line == 'M' ? 6 : 7));
    }
    const char *mline = strstr(feed, "\nM\t") + 1;
    const char *text = mline + strlen("M\t901\t11_ab\tMi ra|~,\t6:14 PM\t1\t");
    assert((int)strcspn(text, "\n") == 120);
    assert(strstr(feed, "\nN\t903\t555\tNight Shift \xc2\xb7 #raid-night\t\tKenji\t14m\tyou coming?\n"));
    // R20-16: list remains a snippet; selected full text gets one bounded B record.
    memset(c.men[0].text, 'x', sizeof c.men[0].text - 1);
    c.men[0].text[sizeof c.men[0].text - 1] = 0;
    snprintf(c.reader_id, sizeof c.reader_id, "903");
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    const char *reader = strstr(feed, "\nB\t903\t");
    assert(reader && strcspn(reader + 7, "\n") == sizeof c.men[0].text - 1);
    assert(n < OVERLAY_FEED_MAX && feed[n - 1] == '\n');
    // B cannot force history eviction or turn an otherwise valid feed into an empty one.
    n = overlay_chat_feed(feed, 1500, &c, 1000);
    assert(n > 0 && lines_of(feed, 'M') == 1 && lines_of(feed, 'N') == 1 && !lines_of(feed, 'B'));
    char no_reader[OVERLAY_FEED_MAX];
    c.reader_id[0] = 0;
    const int without = overlay_chat_feed(no_reader, sizeof no_reader, &c, 1000);
    snprintf(c.reader_id, sizeof c.reader_id, "903");
    n = overlay_chat_feed(feed, without + 1, &c, 1000);
    assert(n == without && !strcmp(feed, no_reader));
    // B IDs remain field-sanitized like the short list records.
    snprintf(c.men[0].id, sizeof c.men[0].id, "9\t3");
    snprintf(c.reader_id, sizeof c.reader_id, "9\t3");
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(strstr(feed, "\nB\t9 3\t"));
    snprintf(c.men[0].id, sizeof c.men[0].id, "903");
    c.reader_id[0] = 0;
    snprintf(c.men[0].text, sizeof c.men[0].text, "you coming?");
    // R20-17: at most four destination records, sanitized fields, empty metadata.
    c.targets_loaded = 1;c.target_rev = 1;c.ntargets = OVERLAY_TARGETS;c.target_total = 9;
    for (int i = 0; i < OVERLAY_TARGETS; i++) {
        snprintf(c.targets[i].chan, sizeof c.targets[i].chan, "%d", 500+i);
        snprintf(c.targets[i].title, sizeof c.targets[i].title, "#chat\t%d", i);
    }
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(lines_of(feed, 'T') == 4 && strstr(feed, "\nP\t0\t9\t1\n") && strstr(feed, "#chat 0"));
    c.ntargets = c.target_total = 0;
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(strstr(feed, "\nP\t0\t0\t1\n"));c.targets_loaded = 0;
    // A time is written as the feed is: today's by the clock, older ones by age.
    {
        const time_t sent = 1700000000;
        struct tm tm;
        char want[24];
        c.msgs[0].at = sent;
        localtime_r(&sent, &tm);
        overlay_clock(want, sizeof want, &tm);
        overlay_chat_feed(feed, sizeof feed, &c, sent + 86399);
        assert(strstr(feed, want));
        c.clock24 = 1;
        strftime(want, sizeof want, "\t%H:%M\t", &tm);
        overlay_chat_feed(feed, sizeof feed, &c, sent + 86399);
        assert(strstr(feed, want));
        overlay_chat_feed(feed, sizeof feed, &c, sent + 3 * 86400);
        assert(strstr(feed, "\t3d\t") && !strstr(feed, want));
        c.clock24 = 0;
    }
    // Text is cut between characters, never inside one.
    snprintf(om.text, sizeof om.text, "abc"); // then two-byte characters: the 120th byte is inside one
    for (int i = 0; i < 70; i++)
        strcat(om.text, "\xc3\xa9");
    c.msgs[0] = om;
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    mline = strstr(feed, "\nM\t") + 1;
    text = mline + strlen("M\t901\t11_ab\tMi ra|~,\t6:14 PM\t1\t");
    assert((int)strcspn(text, "\n") == 119 && !strncmp(text, "abc\xc3\xa9", 5));
    // Too much: whole records only, the newest messages stay, the feed stays under the cap.
    memset(&c.msgs, 0, sizeof c.msgs);
    for (int i = 0; i < OVERLAY_MSGS; i++) {
        snprintf(c.msgs[i].id, sizeof c.msgs[i].id, "%d", 100 + i);
        snprintf(c.msgs[i].name, sizeof c.msgs[i].name, "Person %d", i);
        memset(c.msgs[i].text, 'y', 150);
    }
    c.nmsg = OVERLAY_MSGS;
    n = overlay_chat_feed(feed, 1500, &c, 1000);
    assert(n > 0 && n < 1500 && n == (int)strlen(feed) && feed[n - 1] == '\n' && lines_of(feed, 'M') < OVERLAY_MSGS);
    assert(lines_of(feed, 'M') >= 4 && strstr(feed, "\nM\t119\t")); // the newest is there
    assert(!strstr(feed, "\nM\t100\t") && lines_of(feed, 'N') == 1);
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(lines_of(feed, 'M') == OVERLAY_MSGS && n < OVERLAY_FEED_MAX);
    n = overlay_chat_feed(feed, 120, &c, 1000); // no room for the messages: the header (and mentions) only if they fit
    assert(n == (int)strlen(feed) && n < 120 && lines_of(feed, 'M') == 0);
    n = overlay_chat_feed(feed, 10, &c, 1000); // not even the header
    assert(n == 0 && feed[0] == 0);
    // Full reader must not reduce a full 20-message / 10-mention window.
    for (int i = 0; i < OVERLAY_MSGS; i++) {
        snprintf(c.msgs[i].id, sizeof c.msgs[i].id, "%023d", 100+i);
        snprintf(c.msgs[i].time, sizeof c.msgs[i].time, "12:34:56 AM");
        memset(c.msgs[i].avatar, 'a', sizeof c.msgs[i].avatar - 1);
        memset(c.msgs[i].name, 'n', 32);
    }
    c.nmen = OVERLAY_MENTIONS;
    for (int i = 0; i < OVERLAY_MENTIONS; i++) {
        memset(&c.men[i], 0, sizeof c.men[i]);
        snprintf(c.men[i].id, sizeof c.men[i].id, "%023d", 900+i);
        snprintf(c.men[i].chan, sizeof c.men[i].chan, "%023d", 500+i);
        memset(c.men[i].place, 'p', 76);memset(c.men[i].avatar, 'a', 63);
        memset(c.men[i].name, 'n', 32);memset(c.men[i].text, 'x', sizeof c.men[i].text - 1);
    }
    memcpy(c.reader_id, c.men[0].id, sizeof c.reader_id);
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n > 0 && lines_of(feed, 'M') == OVERLAY_MSGS && lines_of(feed, 'N') == OVERLAY_MENTIONS);
    assert(!lines_of(feed, 'B'));
    c.account_epoch = 7;snprintf(c.target, sizeof c.target, "700");
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(strstr(feed, "\nA\t7\n") && strstr(feed, "\t\t700\n"));
    // The full roster fits before history, even with every list and a requested reader.
    snprintf(c.call.channel, sizeof c.call.channel, "12");
    c.call.since_ms = 1234567890123ULL;
    c.call.count = OVERLAY_PEOPLE;
    for (int i = 0; i < OVERLAY_PEOPLE; i++) {
        overlay_member *member = c.call.people + i;
        snprintf(member->person.id, sizeof member->person.id, "%023d", i + 1);
        memset(member->person.avatar, 'a', 63);
        memset(member->person.name, 'n', 63);
        member->person.flag = i ? 'm' : '-';
        member->volume = 200;
        member->muted = i != 0;
        member->self = i == 0;
    }
    c.targets_loaded = 1;
    c.ntargets = c.target_total = OVERLAY_TARGETS;
    for (int i = 0; i < OVERLAY_TARGETS; i++) {
        memset(c.targets[i].chan, '1', 23);
        memset(c.targets[i].title, 't', 71);
        memset(c.targets[i].sub, 's', 71);
    }
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n > 0 && n < OVERLAY_FEED_MAX && feed[n - 1] == '\n' && lines_of(feed, 'U') == OVERLAY_PEOPLE);
    assert(lines_of(feed, 'M') == OVERLAY_MSGS && lines_of(feed, 'N') == OVERLAY_MENTIONS && !lines_of(feed, 'B'));
    assert(!lines_of(feed, 'L'));
    c.rooms_loaded = 1;
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n && strstr(feed, "\nL\t0\t0\t-\t0\t0\n") && !lines_of(feed, 'R'));
    strcpy(c.room_focus, "7"); // Same page, other focus: chat_tick must see different bytes.
    assert(overlay_chat_feed(feed, sizeof feed, &c, 1000) == n && strstr(feed, "\nL\t0\t0\t-\t0\t7\n"));
    c.nrooms = OVERLAY_ROOMS;c.room_total = 10;c.room_live = 8;
    c.join_seq = UINT64_MAX;memset(c.room_focus, '2', 20);
    memset(c.join_channel, '2', 20);memset(c.room_error, 'e', 63);
    for (int i = 0; i < OVERLAY_ROOMS; i++) {
        chat_room *r = c.rooms + i;
        if (i) memset(r->guild, '1', 20);
        memset(r->chan, '2', 20);
        memset(r->server, 's', 63);memset(r->name, 'r', 63);memset(r->names, 'n', 95);
        r->names[1] = '\t';r->names[2] = '\n';r->count = 999;
    }
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n && n < OVERLAY_FEED_MAX && lines_of(feed, 'U') == OVERLAY_PEOPLE && lines_of(feed, 'B') == 1);
    assert(lines_of(feed, 'N') == OVERLAY_MENTIONS && lines_of(feed, 'T') == OVERLAY_TARGETS);
    assert(lines_of(feed, 'R') == OVERLAY_ROOMS && strstr(feed, "\nL\t0\t10\t-\t8\t22222222222222222222\nR\t\t"));
    assert(strstr(feed, "\tn  n"));
    assert(strstr(feed, "\nJ\t18446744073709551615\t22222222222222222222\te"));
    memset(c.call.server, 'K', 63);
    assert(overlay_chat_feed(no_reader, sizeof no_reader, &c, 1000) > 0);
    assert(strstr(no_reader, "\nC\t16\t12\t1234567890123\tK") && strstr(no_reader, c.call.server));
    assert(lines_of(no_reader, 'R') == OVERLAY_ROOMS && lines_of(no_reader, 'B') == 1);
    c.call.server[0] = 'L'; // A rename alone must change the feed.
    assert(overlay_chat_feed(feed, sizeof feed, &c, 1000) > 0 && strcmp(feed, no_reader));
    memset(c.call.name, 'N', 63);
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n && n < OVERLAY_FEED_MAX && strstr(feed, "K\tNNN") && lines_of(feed, 'B') == 1);
    assert(lines_of(feed, 'R') == OVERLAY_ROOMS && lines_of(feed, 'N') == OVERLAY_MENTIONS);
    // The largest feed: every text full, every id and counter as long as a real one can be.
    static overlay_chat largest;
    largest = c;largest.kind = 'd';largest.rev = largest.account_epoch = largest.unseen = INT32_MAX;
    memset(largest.chan, '1', 23);memset(largest.focus, '1', 23);memset(largest.target, '1', 23);memset(largest.title, 't', 71);
    memset(largest.sub, 's', 71);memset(largest.icon, 'i', 63);memset(largest.send_error, 'e', 95);memset(largest.call.channel, '1', 23);
    largest.room_offset = largest.room_total = largest.room_live = largest.target_offset = largest.target_total = largest.target_rev = 999999;
    for (int i = 0; i < OVERLAY_ROOMS; i++) {
        memset(largest.rooms[i].guild, '1', 20);
        largest.rooms[i].count = 999999;
    }
    n = overlay_chat_feed(feed, sizeof feed, &largest, 2000000000);
    printf("largest overlay feed: %d of %d bytes\n", n, OVERLAY_FEED_MAX);
    assert(n && n < OVERLAY_FEED_MAX && lines_of(feed, 'B') == 1 && lines_of(feed, 'U') == OVERLAY_PEOPLE);
    assert(lines_of(feed, 'R') == OVERLAY_ROOMS && lines_of(feed, 'N') == OVERLAY_MENTIONS && lines_of(feed, 'T') == OVERLAY_TARGETS);
    c.call.server[0] = 0;
    assert(overlay_chat_feed(feed, sizeof feed, &c, 1000) > 0 && strstr(feed, "\t1234567890123\t\tNNN"));
    c.call.name[0] = 0;
    c.rooms_loaded = 0;
    // Short messages leave room for all 20 plus the full reader and max-size roster.
    for (int i = 0; i < OVERLAY_MSGS; i++) {
        snprintf(c.msgs[i].id, sizeof c.msgs[i].id, "%d", 100 + i);
        c.msgs[i].avatar[0] = 0;
        snprintf(c.msgs[i].name, sizeof c.msgs[i].name, "Mira");
        snprintf(c.msgs[i].text, sizeof c.msgs[i].text, "Ready?");
    }
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n > 0 && n < OVERLAY_FEED_MAX && lines_of(feed, 'U') == OVERLAY_PEOPLE && lines_of(feed, 'B') == 1);
    assert(lines_of(feed, 'T') == OVERLAY_TARGETS && lines_of(feed, 'N') == OVERLAY_MENTIONS);
    assert(lines_of(feed, 'M') == OVERLAY_MSGS && feed[n - 1] == '\n');
    assert(lines_of(feed, 'J') == 1 && !lines_of(feed, 'L')); // reader still gets the result
    assert(strstr(feed, "\nC\t16\t12\t1234567890123\nU\t") && strstr(feed, "\t-\t200\t0\t1\n"));
    assert(strstr(feed, "\tm\t200\t1\t0\n"));
    c.call.people[0].person.flag = 't'; // speech belongs only in text.bin
    assert(overlay_chat_feed(no_reader, sizeof no_reader, &c, 1000) == n && !strcmp(feed, no_reader));
    c.nmsg = c.nmen = c.targets_loaded = 0;
    c.kind = '-';
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000);
    assert(n > 0 && lines_of(feed, 'U') == OVERLAY_PEOPLE && !lines_of(feed, 'M'));
    assert(overlay_chat_feed(feed, n, &c, 1000) == 0 && !feed[0]); // never split a roster
    memset(&c, 0, sizeof c);
    n = overlay_chat_feed(feed, sizeof feed, &c, 1000); // nothing: just the header
    assert(!strcmp(feed, "H\t-\t\t\t\t\t0\t\t0\n"));

    // chat.bin goes in atomically: a temp file and a rename, and nothing is left over.
    const char *path = "build/host/chat-test.bin";
    char tmp[64], back[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    assert(overlay_write_file(path, "one\n") == 0 && overlay_write_file(path, "two\n") == 0);
    FILE *f = fopen(path, "rb");
    assert(f && fgets(back, sizeof back, f) && !strcmp(back, "two\n"));
    fclose(f);
    assert(!fopen(tmp, "rb"));
    remove(path);
    assert(overlay_write_file("build/host/no-such-dir/chat.bin", "x") == -1);

    // Messages from Discord's JSON: names for mentions, our own mention taken out, kinds and times.
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},"
        "\"users\":[{\"id\":\"2\",\"username\":\"bob\",\"global_name\":\"Bob\",\"avatar\":\"abc\"},"
        "{\"id\":\"3\",\"username\":\"cy\"}],"
        "\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"Night Shift\",\"owner_id\":\"9\"},"
        "\"roles\":[{\"id\":\"10\",\"permissions\":\"3072\"},{\"id\":\"77\",\"name\":\"Raiders\",\"permissions\":\"0\"}],"
        "\"channels\":[{\"id\":\"11\",\"name\":\"raid-night\",\"type\":0},{\"id\":\"12\",\"name\":\"Raid Voice\",\"type\":2}]}],"
        "\"merged_members\":[[{\"user_id\":\"1\",\"roles\":[\"77\"]}]],"
        "\"private_channels\":[{\"id\":\"20\",\"type\":1,\"recipient_ids\":[\"2\"]},"
        "{\"id\":\"21\",\"type\":3,\"name\":\"Crew\",\"recipient_ids\":[\"2\",\"3\"]},"
        "{\"id\":\"22\",\"type\":3,\"recipient_ids\":[\"2\",\"3\"]}]}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    chat_place p;
    assert(chat_place_of("11", &p) && !strcmp(p.server, "Night Shift") && !strcmp(p.name, "raid-night") && !p.dm && !p.voice);
    assert(chat_place_of("12", &p) && p.voice && !strcmp(p.name, "Raid Voice"));
    assert(chat_place_of("20", &p) && p.dm && !strcmp(p.name, "Bob") && !strcmp(p.user, "2") && !strcmp(p.avatar, "abc"));
    assert(chat_place_of("21", &p) && p.dm && !strcmp(p.name, "Crew") && !p.user[0]);
    assert(!chat_place_of("99", &p));
    for (int i = 1; i <= 12; i++) {
        char state[96];
        snprintf(state, sizeof state, "{\"channel_id\":\"12\",\"user_id\":\"%d\",\"self_mute\":true}", i);
        cJSON *v = cJSON_Parse(state);
        chat_dispatch("VOICE_STATE_UPDATE", v);
        cJSON_Delete(v);
    }
    chat_person people[OVERLAY_PEOPLE], self;
    char call[64], server[64];
    assert(chat_call_people("12", call, sizeof call, server, people, OVERLAY_PEOPLE - 1, &self) == 11);
    assert(!strcmp(call, "Raid Voice") && !strcmp(self.id, "1") && !strcmp(self.name, "me"));
    assert(!strcmp(people[0].id, "2") && people[0].muted && !strcmp(people[10].id, "12"));
    assert(chat_call_people("12", call, sizeof call, server, people, 8, &self) == 8);
    assert(!strcmp(server, "Night Shift"));
    assert(!chat_call_people("21", call, sizeof call, server, people, 8, &self) && !server[0]);
    assert(!strcmp(call, "Crew") && !chat_call_people("20", call, sizeof call, server, people, 8, &self) && !strcmp(call, "Bob"));
    assert(!chat_call_people("22", call, sizeof call, server, people, 8, &self) && !strcmp(call, "Bob, cy")); // no title: everybody in it
    // A direct call: whom to watch is the one other person, as the call's own list or a later voice state names them.
    cJSON *dm = cJSON_Parse("{\"channel_id\":\"20\",\"message_id\":\"5\",\"ringing\":[\"1\"],"
                            "\"voice_states\":[{\"channel_id\":\"20\",\"user_id\":\"2\"}]}");
    chat_dispatch("CALL_CREATE", dm);
    cJSON_Delete(dm);
    for (int i = 0; i < 2; i++) {
        assert(chat_call_people("20", call, sizeof call, server, people, 2, &self) == 1);
        assert(!strcmp(people[0].id, "2") && !strcmp(call, "Bob") && !server[0]);
        dm = cJSON_Parse(i ? "{\"channel_id\":null,\"user_id\":\"2\"}" : "{\"channel_id\":\"20\",\"user_id\":\"1\"}");
        chat_dispatch("VOICE_STATE_UPDATE", dm);
        cJSON_Delete(dm);
    }
    assert(!chat_call_people("20", call, sizeof call, server, people, 2, &self));
    dm = cJSON_Parse("{\"channel_id\":\"20\"}");
    chat_dispatch("CALL_DELETE", dm);
    cJSON_Delete(dm);
    chat_msg cm;
    cJSON *j = cJSON_Parse("{\"id\":\"900\",\"channel_id\":\"11\",\"type\":0,\"content\":\"<@1> hi <@2>!\","
                           "\"timestamp\":\"2026-11-06T18:14:03.123000+00:00\",\"mentions\":[{\"id\":\"1\"}],"
                           "\"author\":{\"id\":\"2\",\"username\":\"bob\",\"global_name\":\"Bob\",\"avatar\":\"abc\"}}");
    assert(chat_msg_read(j, &cm) && cm.mine && !strcmp(cm.text, "hi @Bob!") && !strcmp(cm.name, "Bob") &&
           !strcmp(cm.avatar, "abc") && !strcmp(cm.author, "2"));
    cJSON_ReplaceItemInObject(j, "content", cJSON_CreateString("<@1>"));
    assert(chat_msg_read(j, &cm) && cm.mine && !strcmp(cm.text, "Mention"));
    cJSON_AddItemToObject(j, "embeds", cJSON_CreateArray());
    assert(chat_msg_read(j, &cm) && !strcmp(cm.text, "Mention"));
    cJSON_AddItemToArray(cJSON_GetObjectItem(j, "embeds"), cJSON_CreateObject());
    assert(chat_msg_read(j, &cm) && !strcmp(cm.text, "Embed"));
    struct tm want = {.tm_year = 126, .tm_mon = 10, .tm_mday = 6, .tm_hour = 18, .tm_min = 14, .tm_sec = 3};
    assert(cm.at == timegm(&want));
    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"901\",\"channel_id\":\"11\",\"type\":0,\"content\":\"plain\",\"mentions\":[],"
                    "\"author\":{\"id\":\"3\",\"username\":\"cy\"},\"member\":{\"nick\":\"Cyrus\"}}");
    assert(chat_msg_read(j, &cm) && !cm.mine && !strcmp(cm.name, "Cyrus") && !strcmp(cm.text, "plain") && cm.avatar[0] == 0);
    // R20-16: preserve full standard messages; truncate over-limit UTF-8 at a character boundary.
    char full_message[8200];memset(full_message, 'x', 2000);full_message[2000] = 0;
    cJSON_ReplaceItemInObject(j, "content", cJSON_CreateString(full_message));
    assert(chat_msg_read(j, &cm) && strlen(cm.text) == 2000);
    for (int i = 0; i < 8199; i += 3) memcpy(full_message+i, "\xe2\x82\xac", 3);
    full_message[8199] = 0;
    cJSON_ReplaceItemInObject(j, "content", cJSON_CreateString(full_message));
    assert(chat_msg_read(j, &cm) && strlen(cm.text) == 8190);

    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"902\",\"channel_id\":\"11\",\"type\":0,\"content\":\"\",\"sticker_items\":[{\"id\":\"1\"}],"
                    "\"author\":{\"id\":\"3\",\"username\":\"cy\"}}");
    assert(chat_msg_read(j, &cm) && !strcmp(cm.text, "Sticker"));
    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"903\",\"channel_id\":\"11\",\"type\":7,\"content\":\"\",\"author\":{\"id\":\"3\",\"username\":\"cy\"}}");
    assert(!chat_msg_read(j, &cm)); // a join notice is not a message
    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"904\",\"channel_id\":\"11\",\"content\":\"no author\"}");
    assert(!chat_msg_read(j, &cm));
    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"906\",\"channel_id\":\"12\",\"type\":0,\"content\":\"<@&77> hi\",\"mention_roles\":[\"77\"],"
                    "\"author\":{\"id\":\"3\",\"username\":\"cy\"}}"); // a voice room's own text chat, REST (no server id)
    assert(chat_msg_read(j, &cm) && cm.mine && !strcmp(cm.text, "@Raiders hi"));
    cJSON_Delete(j);
    j = cJSON_Parse("{\"id\":\"905\",\"channel_id\":\"11\",\"type\":0,\"content\":\"hey @everyone\",\"mention_everyone\":true,"
                    "\"author\":{\"id\":\"3\",\"username\":\"cy\"}}");
    assert(chat_msg_read(j, &cm) && cm.mine);
    cJSON_Delete(j);
}

static int sink_calls, sink_mention;
static char sink_type[32];
static void record_sink(const char *type, cJSON *d, int mention)
{
    (void)d;
    snprintf(sink_type, sizeof sink_type, "%s", type);
    sink_mention = mention;
    sink_calls++;
}

// Which gateway messages reach the overlay, and which of them count as mentions.
static void test_overlay_sink(void)
{
    chat_set_message_sink(record_sink);
    struct {
        const char *id, *chan, *guild, *mentions, *author;
        int type, want;
    } cases[] = {
        {"1", "11", ",\"guild_id\":\"10\"", "[{\"id\":\"1\"}]", "2", 0, 1},   // @you in a server
        {"2", "11", ",\"guild_id\":\"10\"", "[]", "2", 0, 0},                // chatter
        {"3", "20", "", "[]", "2", 0, 1},                                    // a DM
        {"4", "20", "", "[]", "1", 0, 0},                                    // our own message
        {"5", "20", "", "[]", "2", 7, 0},                                    // a join notice
        {"6", "11", ",\"guild_id\":\"10\"", "[{\"id\":\"1\"}]", "2", 19, 1}, // a reply that mentions us
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char json[512];
        snprintf(json, sizeof json,
                 "{\"id\":\"%s\",\"channel_id\":\"%s\",\"type\":%d,\"content\":\"x\",\"mentions\":%s%s,"
                 "\"author\":{\"id\":\"%s\",\"username\":\"u\"}}",
                 cases[i].id, cases[i].chan, cases[i].type, cases[i].mentions, cases[i].guild, cases[i].author);
        cJSON *d = cJSON_Parse(json);
        sink_calls = 0;
        chat_dispatch("MESSAGE_CREATE", d);
        assert(sink_calls == 1 && !strcmp(sink_type, "MESSAGE_CREATE") && sink_mention == cases[i].want);
        cJSON_Delete(d);
    }
    cJSON *d = cJSON_Parse("{\"id\":\"1\",\"channel_id\":\"11\",\"content\":\"edit\"}");
    sink_calls = 0;
    chat_dispatch("MESSAGE_UPDATE", d);
    assert(sink_calls == 1 && !strcmp(sink_type, "MESSAGE_UPDATE") && !sink_mention);
    chat_dispatch("MESSAGE_DELETE", d);
    assert(sink_calls == 2 && !strcmp(sink_type, "MESSAGE_DELETE"));
    chat_dispatch("TYPING_START", d); // not a message
    assert(sink_calls == 2);
    cJSON_Delete(d);
    // A moderator deletes several at once: one deletion each, for the overlay and the app.
    char *e = chat_events_json(0, 0);
    cJSON *j = cJSON_Parse(e);
    const long cursor = (long)cJSON_GetNumberValue(cJSON_GetObjectItem(j, "next"));
    cJSON_Delete(j);
    free(e);
    d = cJSON_Parse("{\"ids\":[\"7\",\"8\"],\"channel_id\":\"11\",\"guild_id\":\"10\"}");
    chat_dispatch("MESSAGE_DELETE_BULK", d);
    cJSON_Delete(d);
    assert(sink_calls == 4 && !strcmp(sink_type, "MESSAGE_DELETE"));
    e = chat_events_json(cursor, 0);
    j = cJSON_Parse(e);
    cJSON *list = cJSON_GetObjectItem(j, "events"), *second = cJSON_GetArrayItem(list, 1);
    assert(cJSON_GetArraySize(list) == 2 && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(second, "t")), "MESSAGE_DELETE") &&
           !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(second, "id")), "8") &&
           !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(second, "channel_id")), "11"));
    cJSON_Delete(j);
    free(e);
    j = cJSON_Parse("{\"session_id\":\"again\",\"user\":{\"id\":\"1\"},\"guilds\":[],\"private_channels\":[]}");
    chat_dispatch("READY", j); // a new session: the overlay's chat has a gap too
    cJSON_Delete(j);
    assert(sink_calls == 5 && !strcmp(sink_type, "READY"));
    chat_set_message_sink(NULL);
}

static void assert_reinstall(int expected)
{
    char *text = status_json(0, NULL);
    cJSON *state = text ? cJSON_Parse(text) : NULL;
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(state, "reinstall_needed");
    assert(cJSON_IsBool(field) && cJSON_IsTrue(field) == expected);
    cJSON_Delete(state);
    free(text);
}

static void test_reinstall(void)
{
    char directory[] = "/tmp/dcord-reinstall-XXXXXX";
    assert(mkdtemp(directory));
    char registered[256], package[256];
    snprintf(registered, sizeof registered, "%s/registered.json", directory);
    snprintf(package, sizeof package, "%s/package.json", directory);
    const char *current = "{\"localizedParameters\":{\"en-US\":{\"titleName\":\"Dcord\"}}}";
    FILE *file = fopen(package, "wb");
    assert(file && fputs(current, file) >= 0 && fclose(file) == 0);
    file = fopen(registered, "wb");
    assert(file && fputs("{\"localizedParameters\":{\"en-US\":{\"titleName\":\"ps5-discord\"}}}", file) >= 0 && fclose(file) == 0);
    status_reinstall_init(registered, package, 0);
    assert_reinstall(1);
    // Startup/reinitialization refreshes changed registration metadata.
    file = fopen(registered, "wb");
    assert(file && fputs(current, file) >= 0 && fclose(file) == 0);
    status_reinstall_init(registered, package, 0);
    assert_reinstall(0);
    status_reinstall_init(registered, package, 1);
    assert_reinstall(1); // old updater already replaced both registered title copies
    assert(unlink(registered) == 0);
    status_reinstall_init(registered, package, 0);
    assert_reinstall(0); // missing appmeta never nags
    file = fopen(registered, "wb");
    assert(file && fputs("invalid JSON", file) >= 0 && fclose(file) == 0);
    status_reinstall_init(registered, package, 0);
    assert_reinstall(0);
    status_reinstall_init(directory, package, 0); // unreadable as a regular JSON file
    assert_reinstall(0);
    file = fopen(registered, "wb");
    assert(file && fputs(current, file) >= 0 && fclose(file) == 0);
    assert(unlink(package) == 0);
    status_reinstall_init(registered, package, 0);
    assert_reinstall(0); // unknown package title also cannot establish a mismatch
    status_reinstall_init(NULL, NULL, 0);
    assert(unlink(registered) == 0 && rmdir(directory) == 0);
}

static pthread_mutex_t account_poll_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t account_poll_ready = PTHREAD_COND_INITIALIZER;
static int account_poll_waiting;

static void account_poll_before_wait(void)
{
    pthread_mutex_lock(&account_poll_lock);
    account_poll_waiting = 1;
    pthread_cond_signal(&account_poll_ready);
    pthread_mutex_unlock(&account_poll_lock);
}

static void *account_poll(void *arg)
{
    return chat_events_json(*(long *)arg, 5000);
}

// The session loop is not run by host tests; guard both blocking cleanup call sites.
static void test_account_cleanup_order(void)
{
    FILE *f = fopen("src/main.c", "rb");
    assert(f && fseek(f, 0, SEEK_END) == 0);
    long size = ftell(f);
    assert(size > 0 && fseek(f, 0, SEEK_SET) == 0);
    char *source = malloc((size_t)size + 1);
    assert(source && fread(source, 1, (size_t)size, f) == (size_t)size);
    source[size] = 0;
    fclose(f);
    const char *branches[] = {"if (code == GATEWAY_SWITCH)", "if (code == 4004)"};
    for (size_t i = 0; i < sizeof branches / sizeof *branches; i++) {
        const char *branch = strstr(source, branches[i]);
        assert(branch);
        const char *end = strstr(branch, "end_calls();");
        assert(end);
        const char *resets[] = {"overlay_account_reset();", "chat_reset();", "status_account_reset();"};
        const char *previous = branch;
        for (size_t j = 0; j < sizeof resets / sizeof *resets; j++) {
            const char *reset = strstr(branch, resets[j]);
            assert(reset && reset > previous && reset < end);
            previous = reset;
        }
        const char *voice = strstr(branch, "voice_account_reset();");
        assert(voice && voice > end);
    }
    free(source);
}

static void test_account_reset(void)
{
    cJSON *m = cJSON_Parse("{\"id\":\"990\",\"channel_id\":\"11\",\"content\":\"account A secret\","
                           "\"author\":{\"id\":\"2\",\"username\":\"A\"}}");
    chat_dispatch("MESSAGE_CREATE", m);
    cJSON_Delete(m);
    cJSON *j = parse_free(chat_events_json(0, 0));
    long cursor = (long)cJSON_GetNumberValue(cJSON_GetObjectItem(j, "next"));
    char *snapshot = cJSON_PrintUnformatted(j);
    assert(snapshot && strstr(snapshot, "account A secret"));
    free(snapshot);
    cJSON_Delete(j);
    pthread_t poll;
    pthread_mutex_lock(&account_poll_lock);
    account_poll_waiting = 0;
    chat_test_set_wait_hook(account_poll_before_wait);
    assert(pthread_create(&poll, NULL, account_poll, &cursor) == 0);
    // The hook runs with the chat mutex held. Reset can acquire that mutex only
    // after timedwait has atomically released it, so the broadcast is exercised.
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 2;
    while (!account_poll_waiting)
        assert(pthread_cond_timedwait(&account_poll_ready, &account_poll_lock, &deadline) == 0);
    pthread_mutex_unlock(&account_poll_lock);
    struct timespec before, after;
    clock_gettime(CLOCK_MONOTONIC, &before);
    chat_reset();
    void *poll_result;
    assert(pthread_join(poll, &poll_result) == 0);
    chat_test_set_wait_hook(NULL);
    char *result = poll_result;
    clock_gettime(CLOCK_MONOTONIC, &after);
    const double elapsed = (double)(after.tv_sec - before.tv_sec) +
                           (double)(after.tv_nsec - before.tv_nsec) / 1000000000.0;
    assert(elapsed < 2.0); // without reset's broadcast, the poll waits five seconds
    assert(result && strstr(result, "\"gap\":true") && !strstr(result, "account A secret"));
    free(result);
    result = chat_events_json(0, 0);
    assert(result && strstr(result, "\"gap\":true") && !strstr(result, "account A secret"));
    free(result);
    j = parse_free(chat_events_json(cursor, 0));
    assert(cJSON_IsTrue(cJSON_GetObjectItem(j, "gap")));
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(j, "events")) == 0);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, "next")) > cursor);
    cJSON_Delete(j);

    voice_join("9", "55");
    voice_set_flags(-1, 1);
    voice_refuse("account A refusal");
    voice_leave();
    voice_account_reset();
    j = parse_free(voice_state_json());
    assert(cJSON_IsFalse(cJSON_GetObjectItem(j, "deaf")));
    assert(!*cJSON_GetStringValue(cJSON_GetObjectItem(j, "refused")));
    cJSON_Delete(j);
    status_user("account A", 4, 5);
    status_note("private note");
    status_attempt(3);
    status_event();
    status_qr("https://example.com/accountA");
    status_account_reset();
    status_state("login");
    j = parse_free(status_json(1, NULL));
    const char *strings[] = {"user", "note", "qr_url", "qr"};
    const char *numbers[] = {"guilds", "dms", "attempt", "events", "qr_size"};
    for (size_t i = 0; i < sizeof strings / sizeof *strings; i++)
        assert(!*cJSON_GetStringValue(cJSON_GetObjectItem(j, strings[i])));
    for (size_t i = 0; i < sizeof numbers / sizeof *numbers; i++)
        assert(cJSON_GetNumberValue(cJSON_GetObjectItem(j, numbers[i])) == 0);
    cJSON_Delete(j);
}

static void event(const char *type, const char *json)
{
    cJSON *d = cJSON_Parse(json);
    assert(d);
    chat_dispatch(type, d);
    cJSON_Delete(d);
}

// The tree's my_voice (NULL: in none).
static int my_call_is(const char *channel)
{
    char *json = chat_tree_json();
    cJSON *tree = cJSON_Parse(json);
    const char *mine = cJSON_GetStringValue(cJSON_GetObjectItem(tree, "my_voice"));
    const int is = channel ? mine && !strcmp(mine, channel) : !mine;
    cJSON_Delete(tree);
    free(json);
    return is;
}

// Go Live and camera marks: self_stream and self_video reach the tree and the call.
static void test_voice_marks(void)
{
    chat_reset();
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"G\",\"owner_id\":\"1\"},"
        "\"channels\":[{\"id\":\"12\",\"name\":\"Voice\",\"type\":2}]}]}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    static const struct { const char *state; int stream, camera; } cases[] = {
        {"\"self_stream\":true,\"self_video\":true", 1, 1},
        {"\"self_stream\":true", 1, 0},
        {"\"self_video\":true", 0, 1},
        {"\"self_stream\":\"yes\",\"self_video\":1", 0, 0}, // malformed
        {"\"self_stream\":null", 0, 0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char json[200];
        snprintf(json, sizeof json, "{\"user_id\":\"2\",\"channel_id\":\"12\",\"guild_id\":\"10\",%s}", cases[i].state);
        cJSON *state = cJSON_Parse(json);
        assert(state);
        chat_dispatch("VOICE_STATE_UPDATE", state);
        cJSON_Delete(state);
        chat_person who[2], self;
        assert(chat_room_people("12", who, 2) == 1 && who[0].streaming == cases[i].stream && who[0].video == cases[i].camera);
        char name[64], server[64];
        assert(chat_call_people("12", name, sizeof name, server, who, 2, &self) == 1 && who[0].streaming == cases[i].stream &&
               who[0].video == cases[i].camera);
    }
    char *tree = chat_tree_json();
    assert(strstr(tree, "\"self_stream\":null") && strstr(tree, "\"self_video\":null"));
    free(tree);
    // Seats, and their marks, go with the server or the call they were in.
    chat_person who[2];
    static const char *const left[][2] = {{"GUILD_DELETE", "{\"id\":\"10\"}"},
        {"GUILD_CREATE", "{\"id\":\"10\",\"channels\":[]}"}, {"CALL_DELETE", "{\"channel_id\":\"20\"}"}};
    for (size_t i = 0; i < sizeof left / sizeof *left; i++) {
        const int call = i == 2;
        event("VOICE_STATE_UPDATE", call ? "{\"user_id\":\"2\",\"channel_id\":\"20\",\"self_stream\":true}"
                     : "{\"user_id\":\"2\",\"channel_id\":\"12\",\"guild_id\":\"10\",\"self_stream\":true}");
        assert(chat_room_people(call ? "20" : "12", who, 2) == 1);
        event(left[i][0], left[i][1]);
        assert(!chat_room_people(call ? "20" : "12", who, 2));
    }
    // Our own call goes with its seats, and only with them.
    static const char *const mine = "{\"user_id\":\"1\",\"channel_id\":\"12\",\"guild_id\":\"10\"}";
    event("VOICE_STATE_UPDATE", mine);
    event("CALL_DELETE", "{\"channel_id\":\"20\"}");
    event("GUILD_DELETE", "{\"id\":\"99\"}");
    assert(my_call_is("12"));
    event("GUILD_CREATE", "{\"id\":\"10\",\"channels\":[],\"voice_states\":[{\"user_id\":\"1\",\"channel_id\":\"12\"}]}");
    assert(my_call_is("12"));
    event("GUILD_DELETE", "{\"id\":\"10\"}");
    assert(my_call_is(NULL));
    event("VOICE_STATE_UPDATE", "{\"user_id\":\"1\",\"channel_id\":\"20\"}");
    event("CALL_DELETE", "{\"channel_id\":\"20\"}");
    assert(my_call_is(NULL));
    chat_reset();
}

// A lost video packet: asked for after 10 ms, twice more 30 ms apart, then at the pace of the way there and back.
static void test_video_rx_requests(void)
{
    video_rx *r = calloc(1, sizeof *r);
    assert(r);
    video_rx_init(r, VRX_H264);
    uint8_t p[40] = {0x80, 101, 0, 1};
    p[12] = 0x67;
    assert(video_rx_put(r, p, sizeof p, 0, 1000));
    p[3] = 3;
    assert(video_rx_put(r, p, sizeof p, 0, 1000)); // 2 is missing
    int at[8], n = 0;
    uint16_t seqs[4];
    for (int64_t now = 1000; now < 1300; now++) {
        const size_t k = video_rx_nacks(r, seqs, 4, now);
        assert(k <= 1 && (!k || seqs[0] == 2));
        if (k) at[n++] = (int)(now - 1000);
    }
    assert(n == 5 && at[0] == 10 && at[1] == 40 && at[2] == 70 && at[3] == 160 && at[4] == 250);
    uint8_t again[42] = {0x80, 121, 0, 9};
    again[13] = 2; // which packet it is, then the packet as it was
    again[14] = 0x41;
    assert(video_rx_put(r, again, sizeof again, 1, 1310));
    assert(r->n.repaired == 1 && r->repair.seq == 2 && r->repair.tries == 5 && r->repair.first_ms == 10 &&
           r->repair.last_ms == 250 && r->repair.came_ms == 310);
    assert(!video_rx_nacks(r, seqs, 4, 1400));
    free(r);
}

static size_t turn_packet(uint8_t *p, uint16_t seq, int key, unsigned profile, const uint8_t *ext, size_t n);

// The first packet seen has number 0 and the whole picture before it ends with 65535: both come out, in order.
static void test_video_rx_wrap(void)
{
    video_rx *r = calloc(1, sizeof *r);
    assert(r);
    video_rx_init(r, VRX_H264);
    uint8_t p[64], out[64];
    uint32_t ts;
    int key;
    assert(video_rx_put(r, p, turn_packet(p, 0, 0, 0, NULL, 0), 0, 1000));
    assert(video_rx_put(r, p, turn_packet(p, 65535, 1, 0, NULL, 0), 0, 1000));
    assert(video_rx_get(r, out, sizeof out, &ts, &key, 1000) == 7 && key && ts == 255);
    assert(video_rx_get(r, out, sizeof out, &ts, &key, 1000) == 7 && !key && ts == 0);
    free(r);
}

// A frame in one packet, with a header extension `ext` (n bytes, a multiple of 4; NULL: none) of that profile.
static size_t turn_packet(uint8_t *p, uint16_t seq, int key, unsigned profile, const uint8_t *ext, size_t n)
{
    size_t at = 12;
    memset(p, 0, 12);
    p[0] = ext ? 0x90 : 0x80, p[1] = 0x80 | 101, p[2] = seq >> 8, p[3] = (uint8_t)seq, p[7] = (uint8_t)seq;
    if (ext) {
        p[at++] = profile >> 8, p[at++] = (uint8_t)profile, p[at++] = 0, p[at++] = (uint8_t)(n / 4);
        memcpy(p + at, ext, n), at += n;
    }
    p[at++] = key ? 0x67 : 0x41, p[at++] = 0x88, p[at++] = 0x84;
    return at;
}

// The next frame as such a packet: the turn it is given out with.
static int turn_of(video_rx *r, uint16_t seq, int key, unsigned profile, const uint8_t *ext, size_t n)
{
    uint8_t p[64], out[64];
    uint32_t ts;
    int is_key;
    assert(video_rx_put(r, p, turn_packet(p, seq, key, profile, ext, n), 0, 1000));
    assert(video_rx_get(r, out, sizeof out, &ts, &is_key, 1000) == 7 && is_key == key);
    return r->turn;
}

// The header note that says how a phone's picture is to be turned (number 4).
static void test_video_rx_turn(void)
{
    video_rx *r = calloc(1, sizeof *r);
    assert(r);
    video_rx_init(r, VRX_H264);
    const uint8_t one[8] = {0x21, 7, 8, 0, 0x40, 0x0d}, two[8] = {2, 0, 0, 4, 1, 3}, up[4] = {0x40, 0};
    const uint8_t stop[4] = {0xf0, 0x40, 2}, lies[4] = {0x10, 1, 0x4f, 2}, padded[4] = {0, 0, 0x40, 2};
    assert(turn_of(r, 1, 1, 0, NULL, 0) == 0);
    assert(turn_of(r, 2, 0, 0xbede, one, 8) == 1); // the mirror and camera bits are not looked at
    assert(r->notes[0] == (2 << 8 | 2) && r->notes[1] == (4 << 8 | 1) && !r->notes[2]);
    assert(turn_of(r, 3, 0, 0, NULL, 0) == 1); // silent: as before
    assert(turn_of(r, 4, 0, 0x1000, two, 8) == 3);
    assert(r->notes[0] == 2 << 8 && r->notes[1] == (4 << 8 | 1) && !r->notes[2]);
    assert(turn_of(r, 5, 0, 0xbede, up, 4) == 0); // the frame where it goes back says so
    assert(turn_of(r, 6, 0, 0xbede, padded, 4) == 2);
    assert(turn_of(r, 7, 0, 0xbede, stop, 4) == 2 && !r->notes[0]);
    assert(turn_of(r, 8, 0, 0xbede, lies, 4) == 2); // a note longer than the block
    assert(turn_of(r, 9, 0, 0x1234, up, 4) == 2);   // another kind of extension
    assert(turn_of(r, 10, 1, 0, NULL, 0) == 0);     // a silent keyframe is upright

    uint8_t p[64], again[64], out[64];
    turn_packet(p, 11, 0, 0xbede, one, 8);
    p[15] = 20; // the block is longer than the packet
    assert(!video_rx_put(r, p, 27, 0, 1000));

    // A frame's last packet is lost and repeated by RTX: the repeat's header says the turn too.
    uint32_t ts;
    int key;
    p[0] = 0x80, p[1] = 101, p[12] = 0x7c, p[13] = 0x81; // the first piece of two
    assert(video_rx_put(r, p, 16, 0, 1000));
    assert(video_rx_put(r, p, turn_packet(p, 13, 0, 0, NULL, 0), 0, 1000)); // 12 is missing
    assert(!video_rx_get(r, out, sizeof out, &ts, &key, 1000));
    turn_packet(p, 12, 0, 0xbede, one, 8);
    p[7] = 11; // the first piece's time
    p[24] = 0x7c, p[25] = 0x41;
    memcpy(again, p, 24), again[24] = 0, again[25] = 12, memcpy(again + 26, p + 24, 3);
    assert(video_rx_put(r, again, 29, 1, 1010));
    assert(video_rx_get(r, out, sizeof out, &ts, &key, 1010) && !key && r->turn == 1 && r->n.repaired == 1);
    free(r);
}

static void test_pick_live(void)
{
    chat_person p[3] = {{.id = "1"}, {.id = "2", .streaming = 1}, {.id = "3"}};
    const char *why = NULL;
    assert(chat_pick_live(p, 3, NULL, &why) == p + 1 && chat_pick_live(p, 3, "2", &why) == p + 1 && !why);
    assert(!chat_pick_live(p, 3, "1", &why) && strcmp(why, "This person isn't live.") == 0);
    assert(!chat_pick_live(p, 3, "9", &why) && !chat_pick_live(p, 1, NULL, &why) && strcmp(why, "Nobody in the call is live.") == 0);
    p[2].streaming = 1;
    assert(!chat_pick_live(p, 3, NULL, &why) && chat_pick_live(p, 3, "3", &why) == p + 2);
}

int main(void)
{
    test_pick_live();
    test_video_rx_requests();
    test_video_rx_wrap();
    test_video_rx_turn();
    test_status_session();
    test_reinstall();
    test_resample();
    test_overlay_line();
    test_outbox();
    test_png_circle();
    test_gateway_rules();
    test_http_parse();
    test_h264_packetize();
    test_h265_packetize();
    test_chat();
    test_notify();
    test_ratelimit();
    test_ws_frame();
    test_zstream();
    test_gcm();
    test_rtcp();
    test_rtx();
    test_ip_discovery();
    test_voice_discover();
    test_voice_json();
    test_bin_frame();
    test_voice_state();
    test_calls();
    test_audio();
    test_rooms();
    test_overlay_feed();
    test_overlay_sink();
    test_account_cleanup_order();
    test_account_reset();
    test_chat_premium();
    test_voice_marks();
    puts("selftest ok");
    return 0;
}
