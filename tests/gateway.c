// SPDX-License-Identifier: AGPL-3.0-or-later
// The gateway's session choices (src/gateway.c, included for its statics) over a fake
// WebSocket: HELLO identifies without a session and resumes with one, an invalid session
// drops it only when Discord says it is not resumable, and a heartbeat that goes
// unanswered ends the connection. Title names for "Playing" from param.json and param.sfo.
#include <unistd.h>
#include <time.h>
#include "../src/http.h"
#include "../src/playing.h"
#include "../src/prefs.h"

static int fake_tls_resolve(const char *host, const char *port, int64_t deadline, int (*cancel)(void *), void *ctx);
static int fake_clock_gettime(clockid_t clock, struct timespec *t);
static time_t fake_time(time_t *t);
static void fake_playing_now(char title[16], char *name, size_t cap, char *detail, size_t dcap);
static void fake_playing_cover(const char *title, const char *token, char *out, size_t cap);
static int forgets;
static int fake_prefs_get(const char *key);

#define tls_resolve fake_tls_resolve
#define clock_gettime fake_clock_gettime
#define time fake_time
#define playing_now fake_playing_now
#define playing_cover fake_playing_cover
#define playing_forget() (forgets++)
#define prefs_get fake_prefs_get
static http_response fake_me(const char *method, const char *path, const char *json, const char *token);
static int fake_wanted(void);
static const char *fake_live(void);
static int fake_refused(void);
static void fake_notify(const char *context, const char *text, const char *icon);
#define http_request fake_me
#define voice_wanted fake_wanted
#define bc_state fake_live
#define http_sign_in_refused fake_refused
#define notify_system fake_notify
// docs: 1-5 s before a fresh identify; not in a test
#define sleep(s) ((void)(s))
#include "../src/gateway.c"
#undef tls_resolve
#undef sleep
#undef clock_gettime
#undef time
#undef playing_now
#undef playing_cover
#undef playing_forget
#undef prefs_get
#undef http_request
#undef voice_wanted
#undef bc_state
#undef http_sign_in_refused
#undef notify_system

#include <assert.h>
#include <sys/stat.h>

static int diagnostic_result;
static int fake_tls_resolve(const char *host, const char *port, int64_t deadline, int (*cancel)(void *), void *ctx)
{
    assert(!strcmp(host, "gateway.discord.gg") && !strcmp(port, "443"));
    assert(deadline > tls_now_ms() && deadline <= tls_now_ms() + 1000);
    assert(cancel && cancel(ctx) == gateway_switching());
    return diagnostic_result;
}
static void diagnostic_notes(void)
{
    for (int ok = 0; ok < 2; ok++) {
        diagnostic_result = ok ? 1 : -1;
        note_unreachable(0);
        char *text = status_json(0, NULL);
        cJSON *state = cJSON_Parse(text);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(state, "note")),
                       ok ? "Can't reach Discord." : "No internet connection."));
        cJSON_Delete(state);
        free(text);
    }
}
static int fake_clock, share_game = 1;
static int64_t clock_ms;
static time_t wall_time;
static const char *game_title = "PPSA00001", *game_name = "", *game_cover = "", *game_detail = "";

static int fake_clock_gettime(clockid_t clock, struct timespec *t)
{
    if (!fake_clock)
        return clock_gettime(clock, t);
    assert(clock == CLOCK_MONOTONIC);
    t->tv_sec = clock_ms / 1000;
    t->tv_nsec = clock_ms % 1000 * 1000000;
    return 0;
}

static time_t fake_time(time_t *t)
{
    time_t value = fake_clock ? wall_time : time(NULL);
    if (t)
        *t = value;
    return value;
}

static void fake_playing_now(char title[16], char *name, size_t cap, char *detail, size_t dcap)
{
    snprintf(detail, dcap, "%s", game_detail);
    snprintf(title, 16, "%s", game_title);
    snprintf(name, cap, "%s", game_name);
}

static void fake_playing_cover(const char *title, const char *token, char *out, size_t cap)
{
    assert(strcmp(title, game_title) == 0 && token && token[0]);
    snprintf(out, cap, "%s", game_cover);
}

static int fake_prefs_get(const char *key)
{
    return strcmp(key, "share_game") == 0 ? share_game : prefs_get(key);
}

// main.c's, which this test does not link.
int core_sign_out(unsigned session)
{
    (void)session;
    return -1;
}
void core_quit(int forget_token)
{
    (void)forget_token;
}
void core_end_calls(void)
{
}
void app_alert(const char *context, const char *text, const char *icon, int urgent)
{
    (void)context, (void)text, (void)icon, (void)urgent;
}

// A metadata folder as the console keeps it: dir/<title>/<file>.
static void put(const char *dir, const char *title, const char *file, const void *data, size_t n)
{
    char path[256];
    snprintf(path, sizeof path, "%s/%s", dir, title);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/%s/%s", dir, title, file);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(data, 1, n, f) == n);
    fclose(f);
}

static void unput(const char *dir, const char *title, const char *file)
{
    char path[256];
    snprintf(path, sizeof path, "%s/%s/%s", dir, title, file);
    unlink(path);
    snprintf(path, sizeof path, "%s/%s", dir, title);
    rmdir(path);
}

static void catalog_check(const char *json, const char *name, int found)
{
    for (size_t chunk = 1; chunk <= 7; chunk += 6) {
        playing_catalog c = {.name = name};
        char url[160];
        size_t len = strlen(json);
        int more = 1;
        assert(playing_catalog_url(&c, url, sizeof url) != 0);
        for (size_t at = 0; at < len && more; at += chunk) {
            size_t n = len - at < chunk ? len - at : chunk;
            more = playing_catalog_feed(&c, json + at, n);
        }
        assert((!more) == found);
        assert((playing_catalog_url(&c, url, sizeof url) == 0) == found);
        if (found) {
            assert(strcmp(url, "https://cdn.discordapp.com/app-icons/1445160676522856458/"
                               "251322eb2a778edc62ecce8d791e3701.png?size=512") == 0);
            assert(playing_catalog_url(&c, url, strlen(url)) != 0);
            assert(playing_catalog_url(&c, url, strlen(url) + 1) == 0);
            assert(playing_catalog_feed(&c, "ignored", 7) == 0);
        }
    }
}

static void catalog_icons(void)
{
    // Reordered fields, nested values, braces, escaped quotes and escaped backslashes.
    const char *json = "[\n{\"name\":\"earlier } [ \\\"quote\\\" \\\\ end\",\"extra\":[{\"x\":\"{\"}]},"
                       "{\"name\":\"Grand Theft Auto VI\",\"icon_hash\":null,\"id\":\"1\"},"
                       "{\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\","
                       "\"aliases\":[null,42,\"GTA VI\",\"Astro's Playroom\",\"  Game\\u2122\\u00ae  \"],"
                       "\"id\":\"1445160676522856458\",\"name\":\"Grand Theft Auto VI\"},"
                       "{\"name\":\"Grand Theft Auto VI\",\"id\":\"2\","
                       "\"icon_hash\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]\n";
    catalog_check(json, "Grand Theft Auto VI", 1);
    catalog_check(json, "grand theft auto vi", 1);
    catalog_check(json, "ASTRO's PLAYROOM", 1);
    catalog_check(json, "GTA VI", 1);
    catalog_check(json, "Game", 1);
    catalog_check(json, " \xe2\x84\xa2Game\xc2\xae  ", 1);
    catalog_check(json, "Missing", 0);
    catalog_check(json, "GrandTheft Auto VI", 0); // inner spaces still matter
    catalog_check("[{\"id\":\"1445160676522856458\",\"name\":\"Astro's Playroom\","
                  "\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\"}]", "ASTRO's PLAYROOM", 1);
    catalog_check("[{\"id\":\"1445160676522856458\",\"name\":\"  Game\xe2\x84\xa2\xc2\xae  \","
                  "\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\"}]", "Game", 1);
    const char *invalid = "[{\"name\":\"Game\",\"id\":\"1\",\"icon_hash\":\"\"},"
                          "{\"name\":\"Game\",\"id\":\"1\",\"icon_hash\":\"251322eb2a778edc62ecce8d791e370A\"},"
                          "{\"name\":\"Game\",\"id\":\"../1\",\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\"},"
                          "{\"name\":\"Game\",\"id\":\"\",\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\"},"
                          "{\"name\":\"Game\",\"id\":1,\"icon_hash\":\"251322eb2a778edc62ecce8d791e3701\"}]";
    catalog_check(invalid, "Game", 0);
    // Oversized matching object must be skipped; depth/string tracking must continue.
    const char *head = "[{\"name\":\"Grand Theft Auto VI\",\"id\":\"2\","
                       "\"icon_hash\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"padding\":\"";
    size_t h = strlen(head), padding = 65536;
    char *large = malloc(h + padding + 3 + strlen(json) + 1);
    assert(large);
    memcpy(large, head, h);
    memset(large + h, 'x', padding);
    memcpy(large + h + padding, "\"},", 3);
    strcpy(large + h + padding + 3, json + 1);
    catalog_check(large, "Grand Theft Auto VI", 1);
    free(large);
}

static void game_detection(void)
{
    char title[16];
    unsigned char raw[64] = {0x34, 0x12};
    const char *games[] = {"PPSA12345", "CUSA00001", "PPXA23456", "CUSB99999", "DCSI00001"};
    for (size_t i = 0; i < sizeof games / sizeof *games; i++) {
        size_t off = 20 + i;
        memset(raw + 4, 0, sizeof raw - 4);
        memcpy(raw + off, games[i], 10);
        assert(playing_app_info_title(raw, off + 10, 0x1234, title) == 0 && !strcmp(title, games[i]));
        assert(playing_app_info_title(raw, off + 9, 0x1234, title) == -1 && !title[0]);
        assert(playing_app_info_title(raw, sizeof raw, 0x1235, title) == -1 && !title[0]);
    }
    const char *invalid[] = {"NPXS12345", "PPSA1234", "CUSA123456", "PPXA12X45", "XXXX12345"};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        memset(raw + 4, 0, sizeof raw - 4);
        memcpy(raw + 20, invalid[i], strlen(invalid[i]));
        assert(playing_app_info_title(raw, sizeof raw, 0x1234, title) == -1 && !title[0]);
    }
    memcpy(raw + 20, "PPSA99072", 10);
    assert(playing_app_info_title(raw, sizeof raw, 0x1234, title) == 1 && !title[0]);
    assert(playing_app_info_title(raw, 3, 0x1234, title) == -1 && !title[0]);

    int status[4] = {0x1234, 0x1235, 0, 0};
    assert(playing_focus_status(0x1234, status) == 1);
    assert(playing_focus_status(0x1235, status) == 0);
    assert(playing_focus_status(-1, status) == -1);
    status[0] = -1;
    assert(playing_focus_status(0x1234, status) == -1);
    assert(playing_game_focused() == -1); // no SystemService on the host
}

static void title_names(void)
{
    char dir[] = "/tmp/gateway-test-XXXXXX", name[128];
    assert(mkdtemp(dir));
    const char *ja = "{\"localizedParameters\":{\"defaultLanguage\":\"ja-JP\",\"ja-JP\":{\"titleName\":\"PRAGMATA\"}}}";
    const char *both = "{\"localizedParameters\":{\"defaultLanguage\":\"ja-JP\",\"ja-JP\":{\"titleName\":\"x\"},"
                       "\"en-US\":{\"titleName\":\"Astro Bot\"}}}";
    put(dir, "PPSA00001", "param.json", ja, strlen(ja));
    put(dir, "PPSA00002", "param.json", both, strlen(both));
    put(dir, "PPSA00003", "param.json", "{}", 2);
    // param.sfo: header, one entry (TITLE, utf-8, 5 bytes of 8), key table, data table.
    unsigned char sfo[64] = {0, 'P', 'S', 'F', 1, 1, 0, 0, 36, 0, 0, 0, 44, 0, 0, 0, 1, 0, 0, 0,
                             0, 0, 4, 2, 5, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0};
    memcpy(sfo + 36, "TITLE", 6);
    memcpy(sfo + 44, "Bloo", 5);
    put(dir, "CUSA00001", "param.sfo", sfo, 52);
    sfo[16] = 2; // two entries, the second past the end
    put(dir, "CUSA00002", "param.sfo", sfo, 52);
    assert(playing_title_name(dir, "PPSA00001", name, sizeof name) == 0 && strcmp(name, "PRAGMATA") == 0);
    assert(playing_title_name(dir, "PPSA00002", name, sizeof name) == 0 && strcmp(name, "Astro Bot") == 0);
    assert(playing_title_name(dir, "PPSA00003", name, sizeof name) != 0);
    assert(playing_title_name(dir, "CUSA00001", name, sizeof name) == 0 && strcmp(name, "Bloo") == 0);
    assert(playing_title_name(dir, "CUSA00002", name, sizeof name) == 0); // TITLE comes first
    sfo[36] = 'X'; // no TITLE, and the second entry's key is out of range
    put(dir, "CUSA00002", "param.sfo", sfo, 52);
    assert(playing_title_name(dir, "CUSA00002", name, sizeof name) != 0);
    assert(playing_title_name(dir, "PPSA09999", name, sizeof name) != 0);
    // 42 three-byte characters: 126 bytes fit in 128 with the NUL, the 43rd is cut whole.
    char json[400] = "{\"localizedParameters\":{\"defaultLanguage\":\"ja-JP\",\"ja-JP\":{\"titleName\":\"";
    for (int i = 0; i < 43; i++)
        strcat(json, "\xe3\x81\x82");
    strcat(json, "\"}}}");
    put(dir, "PPSA00004", "param.json", json, strlen(json));
    assert(playing_title_name(dir, "PPSA00004", name, sizeof name) == 0 && strlen(name) == 126);
    char small[5];
    assert(playing_title_name(dir, "PPSA00004", small, sizeof small) == 0 && strlen(small) == 3); // 4 bytes: one character
    // Sony's concept id (store page) from param.json: a string or a number, digits only.
    char concept[16];
    const char *cid = "{\"conceptId\":\"10000730\",\"titleId\":\"PPSA00005\"}";
    put(dir, "PPSA00005", "param.json", cid, strlen(cid));
    assert(playing_concept_id(dir, "PPSA00005", concept) == 0 && strcmp(concept, "10000730") == 0);
    const char *num = "{\"conceptId\":229}";
    put(dir, "PPSA00006", "param.json", num, strlen(num));
    assert(playing_concept_id(dir, "PPSA00006", concept) == 0 && strcmp(concept, "229") == 0);
    const char *bad = "{\"conceptId\":\"../x\"}";
    put(dir, "PPSA00007", "param.json", bad, strlen(bad));
    assert(playing_concept_id(dir, "PPSA00007", concept) != 0 && !concept[0]);
    assert(playing_concept_id(dir, "PPSA00003", concept) != 0); // no conceptId
    assert(playing_concept_id(dir, "CUSA00001", concept) != 0); // PS4: param.sfo only
    unput(dir, "PPSA00005", "param.json");
    unput(dir, "PPSA00006", "param.json");
    unput(dir, "PPSA00007", "param.json");
    unput(dir, "PPSA00004", "param.json");
    unput(dir, "PPSA00001", "param.json");
    unput(dir, "PPSA00002", "param.json");
    unput(dir, "PPSA00003", "param.json");
    unput(dir, "CUSA00001", "param.sfo");
    unput(dir, "CUSA00002", "param.sfo");
    rmdir(dir);
}

// The fake socket: what the gateway sent last, and what it reads (HELLO once, then silence).
static int sent_op = -1, heartbeats;
static char sent_session[128];
static double sent_seq = -2;
static const char *script, *script_after;

static char opened_as[AGENT_MAX], identified_as[AGENT_MAX];
int ws_open_cancel(ws_conn *ws, const char *url, const char *agent, tls_cancel_fn cancel, void *ctx)
{
    (void)url;
    snprintf(opened_as, sizeof opened_as, "%s", agent);
    memset(ws, 0, sizeof *ws);
    (void)cancel;
    (void)ctx;
    return 0;
}

static int sent_self_mute;
static int presence_sends, fail_presence, fail_voice;
static cJSON *sent_presence;

int ws_send(ws_conn *ws, int opcode, const void *data, size_t len)
{
    (void)ws, (void)opcode, (void)len;
    cJSON *m = cJSON_Parse(data);
    assert(m);
    sent_op = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(m, "op"));
    heartbeats += sent_op == OP_HEARTBEAT;
    cJSON *d = cJSON_GetObjectItem(m, "d");
    if (sent_op == OP_PRESENCE) {
        presence_sends++;
        cJSON_Delete(sent_presence);
        sent_presence = cJSON_Duplicate(d, 1);
        assert(sent_presence);
    }
    const char *sid = cJSON_GetStringValue(cJSON_GetObjectItem(d, "session_id"));
    snprintf(sent_session, sizeof sent_session, "%s", sid ? sid : "");
    if (sent_op == OP_VOICE_STATE)
        sent_self_mute = cJSON_IsTrue(cJSON_GetObjectItem(d, "self_mute"));
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(d, "properties"), "browser_user_agent"));
    if (name)
        snprintf(identified_as, sizeof identified_as, "%s", name);
    cJSON *seq = cJSON_GetObjectItem(d, "seq");
    sent_seq = cJSON_IsNumber(seq) ? seq->valuedouble : -2;
    cJSON_Delete(m);
    return (sent_op == OP_PRESENCE && fail_presence) || (sent_op == OP_VOICE_STATE && fail_voice) ? -1 : 0;
}

int ws_recv(ws_conn *ws, int timeout_ms)
{
    if (script) {
        size_t n = strlen(script);
        free(ws->msg);
        ws->msg = (unsigned char *)strdup(script);
        ws->msg_len = n;
        script = script_after;
        script_after = NULL;
        return WS_TEXT;
    }
    usleep((useconds_t)timeout_ms * 1000);
    return 0;
}

int ws_recv_wake(ws_conn *ws, int timeout_ms, int wake_fd)
{
    (void)wake_fd; // Voice is linked here; this script only drives the gateway.
    return ws_recv(ws, timeout_ms);
}

void ws_close(ws_conn *ws, uint16_t code)
{
    (void)code;
    free(ws->msg);
    ws->msg = NULL;
}

static int64_t elapsed_since(int64_t t)
{
    return now_ms() - t;
}

static void presence_ready(gateway *g, int linked)
{
    const char *accounts = linked ? "[{\"type\":\"playstation\",\"show_activity\":true}]" : "[]";
    char json[512];
    snprintf(json, sizeof json, "{\"op\":0,\"s\":1,\"t\":\"READY\",\"d\":{\"session_id\":\"presence\","
             "\"user\":{\"id\":\"1\"},\"connected_accounts\":%s}}", accounts);
    assert(on_message(g, json) == 0 && g->ready);
}

static void presence_advance(int ms)
{
    clock_ms += ms;
    wall_time = 1700000000 + clock_ms / 1000;
}

static int64_t presence_is(const char *name, const char *cover)
{
    assert(sent_presence);
    cJSON *acts = cJSON_GetObjectItem(sent_presence, "activities");
    assert(cJSON_IsArray(acts) && cJSON_GetArraySize(acts) == (name[0] ? 1 : 0));
    if (!name[0])
        return 0;
    cJSON *a = cJSON_GetArrayItem(acts, 0);
    assert(json_int(a, "type", -1) == 0);
    const char *sent_name = cJSON_GetStringValue(cJSON_GetObjectItem(a, "name"));
    assert(sent_name && strcmp(sent_name, name) == 0);
    const char *platform = cJSON_GetStringValue(cJSON_GetObjectItem(a, "platform"));
    assert(platform && strcmp(platform, game_title[0] == 'C' ? "ps4" : "ps5") == 0);
    cJSON *assets = cJSON_GetObjectItem(a, "assets");
    if (cover[0]) {
        const char *image = cJSON_GetStringValue(cJSON_GetObjectItem(assets, "large_image"));
        assert(image && strcmp(image, cover) == 0);
    } else {
        assert(!assets);
    }
    return json_int(cJSON_GetObjectItem(a, "timestamps"), "start", -1);
}

static void game_presence(void)
{
    fake_clock = 1;
    for (int linked = 0; linked <= 1; linked++) {
        diagnostic_notes();
    gateway g = {.token = "t", .seq = -1};
        clock_ms = 100000;
        presence_advance(0);
        share_game = 1;
        game_name = "Astro Bot";
        game_cover = "";
        presence_sends = 0;

        // Neither a new connection nor HELLO is enough to send presence.
        assert(send_pending(&g) == 0 && presence_sends == 0);
        assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}") == 0);
        assert(send_pending(&g) == 0 && presence_sends == 0);
        presence_ready(&g, linked);
        assert(send_pending(&g) == 0 && presence_sends == 1);
        int64_t start = presence_is("Astro Bot", "");
        assert(start == (int64_t)wall_time * 1000);

        // A late cover waits for the 15 s poll, then keeps the game's start time.
        game_cover = "mp:external/astro";
        presence_advance(14999);
        assert(send_pending(&g) == 0 && presence_sends == 1);
        presence_advance(1);
        assert(send_pending(&g) == 0 && presence_sends == 2);
        assert(presence_is("Astro Bot", game_cover) == start);
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 2); // unchanged

        // The PS4 edition of the same game: only the platform changes, and that is sent.
        game_title = "CUSA00001";
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 3);
        assert(presence_is("Astro Bot", game_cover) == start);
        game_title = "PPSA00001";
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 4);
        assert(presence_is("Astro Bot", game_cover) == start);
        // Only the line under the name changes, and then it goes: each is sent once.
        static const char *const lines[] = {"In the menu", "On a mission", ""};
        for (int i = 0; i < 3; i++) {
            game_detail = lines[i];
            presence_advance(15000);
            assert(send_pending(&g) == 0 && presence_sends == 5 + i);
            assert(presence_is("Astro Bot", game_cover) == start);
            const char *line = cJSON_GetStringValue(cJSON_GetObjectItem(
                cJSON_GetArrayItem(cJSON_GetObjectItem(sent_presence, "activities"), 0), "details"));
            assert(strcmp(line ? line : "", lines[i]) == 0);
            presence_advance(15000);
            assert(send_pending(&g) == 0 && presence_sends == 5 + i);
        }
        presence_sends = 2;

        // Changing games starts a new timer, and stopping clears activities.
        game_name = "PRAGMATA";
        game_cover = "";
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 3);
        assert(presence_is(game_name, "") == (int64_t)wall_time * 1000);
        game_name = "";
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 4);
        presence_is("", "");
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 4);

        game_name = "Astro Bot";
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 5);
        presence_is(game_name, "");
        share_game = forgets = 0;
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 6 && forgets == 1);
        presence_is("", "");
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 6);

        // A failed send must not record the game or cover as sent.
        share_game = 1;
        game_cover = "mp:external/astro";
        fail_presence = 1;
        presence_advance(15000);
        assert(send_pending(&g) == -1 && presence_sends == 7);
        start = presence_is(game_name, game_cover);
        assert(!g.game[0] && !g.cover[0]);
        fail_presence = 0;
        g.ready = 0; // gateway_run between connections
        assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}") == 0);
        assert(sent_op == OP_RESUME);
        assert(send_pending(&g) == 0 && presence_sends == 7);
        assert(on_message(&g, "{\"op\":0,\"s\":2,\"t\":\"RESUMED\",\"d\":{}}") == 0);
        assert(send_pending(&g) == 0 && presence_sends == 7);
        presence_advance(14999);
        assert(send_pending(&g) == 0 && presence_sends == 7);
        presence_advance(1);
        assert(send_pending(&g) == 0 && presence_sends == 8);
        assert(presence_is(game_name, game_cover) == start);
        assert(strcmp(g.game, game_name) == 0 && strcmp(g.cover, game_cover) == 0);

        // A successful RESUME keeps presence; a fresh READY must send it again.
        g.ready = 0;
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 8);
        assert(on_message(&g, "{\"op\":0,\"s\":3,\"t\":\"RESUMED\",\"d\":{}}") == 0);
        assert(send_pending(&g) == 0 && presence_sends == 8);
        drop_session(&g);
        g.ready = 0;
        assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}") == 0);
        assert(sent_op == OP_IDENTIFY);
        presence_advance(15000);
        assert(send_pending(&g) == 0 && presence_sends == 8);
        presence_ready(&g, linked);
        assert(send_pending(&g) == 0 && presence_sends == 9);
        assert(presence_is(game_name, game_cover) == start);

        // A status picked on the console goes out at once, with the game, and again after a READY.
        const account_status none = {.version = 9}, dnd = {.status = account_status_known("dnd"), .version = 6};
        assert(gateway_set_status(&none, chat_session()) == -1);
        assert(gateway_set_status(&dnd, chat_session() + 1) == -1); // for the account before this one
        assert(gateway_set_status(&dnd, chat_session()) == 0);
        assert(send_pending(&g) == 0 && presence_sends == 9); // Discord's limit: 4 s after the last
        presence_advance(4000);
        assert(send_pending(&g) == 0 && presence_sends == 10);
        assert(presence_is(game_name, game_cover) == start);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(sent_presence, "status")), "dnd"));
        assert(send_pending(&g) == 0 && presence_sends == 10);
        const char *playing = game_name;
        game_name = ""; // with no game, only the status can ask for the send
        gateway quiet = {.token = "quiet", .seq = -1};
        for (int sends = 11; sends <= 12; sends++) {
            presence_ready(&quiet, linked);
            assert(send_pending(&quiet) == 0 && presence_sends == sends);
            presence_is("", "");
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(sent_presence, "status")), "dnd"));
        }
        // Another device picks one: ours follows, but only settings of the general kind that name one.
        static const struct { const char *event; int follows; } settings[] = {
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{\"settings\":{\"type\":2,\"proto\":\"WggKBgoEaWRsZQ==\"}}}", 0},
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{\"settings\":{\"type\":1,\"proto\":\"CgIYBw==\"},\"partial\":true}}", 0},
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{\"settings\":{\"type\":1,\"proto\":\"?\"}}}", 0},
            // Older than what we have (version 5): it only arrives late.
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{\"settings\":{\"type\":1,\"proto\":\"CgIYBVoKCggKBm9ubGluZQ==\"}}}", 0},
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{}}", 0},
            {"{\"op\":0,\"s\":4,\"t\":\"USER_SETTINGS_PROTO_UPDATE\",\"d\":{\"settings\":{\"type\":1,\"proto\":\"WggKBgoEaWRsZQ==\"},\"partial\":true}}", 1},
        };
        for (size_t i = 0; i < sizeof settings / sizeof *settings; i++) {
            presence_advance(4000);
            assert(on_message(&quiet, settings[i].event) == 0);
            assert(send_pending(&quiet) == 0 && presence_sends == 12 + settings[i].follows);
        }
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(sent_presence, "status")), "idle"));
        // Changed while we were away: a new session starts with what the account has now.
        presence_advance(4000);
        assert(on_message(&quiet, "{\"op\":0,\"s\":1,\"t\":\"READY\",\"d\":{\"session_id\":\"presence\",\"user\":{\"id\":\"1\"},"
                                  "\"user_settings_proto\":\"CgIYB1oNCgsKCWludmlzaWJsZQ==\"}}") == 0);
        assert(send_pending(&quiet) == 0 && presence_sends == 14);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(sent_presence, "status")), "invisible"));
        // Nothing picked on the console: Discord fills it in, ours stays out of it.
        picked_status = "unknown";
        newest = (account_status){0};
        assert(on_message(&quiet, settings[5].event) == 0 && !strcmp(picked_status, "unknown"));
        // But what another device chose since counts more than our own late answer.
        assert(on_message(&quiet, settings[3].event) == 0 && !strcmp(picked_status, "unknown")); // online, version 5
        const account_status late = {.status = account_status_known("invisible"), .version = 4};
        const account_status same = {.status = account_status_known("online"), .version = 4};
        assert(gateway_set_status(&late, chat_session()) == -1 && !strcmp(picked_status, "unknown"));
        assert(gateway_set_status(&same, chat_session()) == 0 && !strcmp(picked_status, "online"));
        picked_status = "unknown";
        newest = (account_status){0};
        game_name = playing;
        presence_sends = 9;

        // Another account playing the same game gets its own elapsed time.
        gateway other = {.token = "other", .seq = -1};
        presence_advance(15000);
        presence_ready(&other, linked);
        assert(send_pending(&other) == 0 && presence_sends == 10);
        assert(presence_is(game_name, game_cover) == (int64_t)wall_time * 1000);
        assert(other.since != start);
        presence_ready(&g, linked);
        assert(send_pending(&g) == 0 && presence_sends == 11);
        assert(presence_is(game_name, game_cover) == start);
    }
    cJSON_Delete(sent_presence);
    sent_presence = NULL;
    game_name = game_cover = "";
    fake_clock = 0;
}

// What Discord answers to "who is signed in", one after the other; the last one stays.
static int answers[16], asked_me, wanted, all_refused, notices, leaves_at;
static const char *live = "off", *asked_with = "t";
static http_response fake_me(const char *method, const char *path, const char *json, const char *token)
{
    assert(!strcmp(method, "GET") && !strcmp(path, "/users/@me") && !json && !strcmp(token, asked_with));
    int i = asked_me < 16 ? asked_me : 15;
    asked_me++;
    while (i > 0 && !answers[i])
        i--;
    if (asked_me == leaves_at)
        who_reset();
    return (http_response){.status = answers[i]};
}
static int fake_wanted(void) { return wanted; }
static const char *fake_live(void) { return live; }
static int fake_refused(void)
{
    const int now = all_refused;
    all_refused = 0;
    return now;
}
static void fake_notify(const char *context, const char *text, const char *icon)
{
    (void)context, (void)icon;
    assert(strstr(text, "refuses this sign-in"));
    notices++;
}
static int looks(gateway *g) // until Discord's answer is there
{
    int ended = sign_in_ended(g);
    while (!ended && who == WHO_ASKING)
        usleep(1000);
    return ended || sign_in_ended(g);
}

static void ended_sign_ins(void)
{
    static const struct { int answers[16], asked, found, leaves_at; } cases[] = {
        {{200}, 1, WHO_GOOD, 0},
        {{401}, 4, WHO_ENDED, 0},
        {{401, 401, 401, 200}, 4, WHO_GOOD, 0},
        {{401, 401, 401, -1, 401}, 8, WHO_ENDED, 0}, // no network in between: from the start
        {{403, 429, 500, -1, 200}, 5, WHO_GOOD, 0},
        {{429}, WHO_TRIES, WHO_UNKNOWN, 0},
        {{-1}, WHO_TRIES, WHO_UNKNOWN, 0},
        {{401}, 2, WHO_UNKNOWN, 2}, // another person comes on meanwhile
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        memcpy(answers, cases[i].answers, sizeof answers);
        asked_me = 0, leaves_at = cases[i].leaves_at;
        assert(ask_who("t", who_run) == cases[i].found && asked_me == cases[i].asked);
    }
    asked_me = 0;
    assert(ask_who("t", who_run - 1) == WHO_UNKNOWN && !asked_me); // the next account is on by now
    leaves_at = 0;
    static const int gone[16] = {401}, good[16] = {200}, silent[16] = {-1};
    // Asked once after a start, never before Discord took the connection.
    gateway g = {.token = "t", .seq = -1};
    memcpy(answers, good, sizeof answers), asked_me = 0;
    assert(!sign_in_ended(&g) && !asked_me);
    g.ready = 1;
    for (int i = 0; i < 5; i++)
        assert(!looks(&g));
    assert(asked_me == 1 && !notices);
    // Requests are refused although Discord knows the sign-in, or cannot be asked: said once, nothing is signed out.
    all_refused = 1;
    assert(!looks(&g) && !looks(&g) && asked_me == 2 && notices == 1);
    // Again soon after: later, and by then it is over.
    all_refused = 1;
    assert(!looks(&g) && !looks(&g) && asked_me == 2);
    memcpy(answers, gone, sizeof answers), asked_me = 0;
    g.next_question = now_ms();
    assert(looks(&g) == 1 && asked_me == 4 && notices == 1);
    who_reset();
    gateway h = {.token = "t", .seq = -1, .ready = 1};
    memcpy(answers, silent, sizeof answers), asked_me = 0, all_refused = 1;
    assert(!looks(&h) && !looks(&h) && notices == 2 && asked_me == WHO_TRIES);
    memcpy(answers, gone, sizeof answers), asked_me = 0; // the network is back: asked again, without a new sign of it
    h.next_question = now_ms();
    assert(looks(&h) == 1 && asked_me == 4);
    // Over: in a call or Go Live it is only said, and acted on afterwards.
    for (int i = 0; i < 2; i++) {
        gateway c = {.token = "t", .seq = -1, .ready = 1};
        who_reset();
        memcpy(answers, gone, sizeof answers), asked_me = 0;
        wanted = i == 0, live = i ? "live" : "off", notices = 0;
        assert(!looks(&c) && !looks(&c) && notices == 1);
        memcpy(answers, silent, sizeof answers), all_refused = 1; // what is known stays known
        assert(!looks(&c) && asked_me == 4);
        wanted = 0, live = "off";
        assert(sign_in_ended(&c) && notices == 1);
    }
    // The whole way, under the name of the sign-in; the same as if Discord had closed the connection.
    char ps5[AGENT_MAX];
    props_new_agent(ps5);
    props_name("mine", ps5);
    memcpy(answers, gone, sizeof answers);
    asked_with = "mine", notices = asked_me = 0;
    script = "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}";
    script_after = "{\"op\":0,\"s\":1,\"t\":\"READY\",\"d\":{\"session_id\":\"s\",\"user\":{\"id\":\"1\"}}}";
    assert(gateway_run("mine") == 4004 && !notices && who == WHO_NOBODY_ASKED);
    assert(!strcmp(opened_as, ps5) && !strcmp(identified_as, ps5));
}

int main(void)
{
    ended_sign_ins();
    gateway g = {.token = "t", .seq = -1};

    // UMM is serialized as self_mute independently of the saved user mute.
    for (int user_mute = 0; user_mute <= 1; user_mute++) {
        voice_op4 v = {.mute = user_mute, .system_mute = 1};
        assert(send_voice_state(&g, &v) == 0 && sent_self_mute);
        v.system_mute = 0;
        assert(send_voice_state(&g, &v) == 0 && sent_self_mute == user_mute);
    }

    // No session: HELLO identifies.
    assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}") == 0);
    assert(sent_op == OP_IDENTIFY && g.heartbeat_ms == 45000 && g.acked);

    // A session from READY: the next HELLO resumes it at the last sequence.
    assert(on_message(&g, "{\"op\":0,\"s\":7,\"t\":\"READY\",\"d\":{\"session_id\":\"abc\","
                          "\"resume_gateway_url\":\"wss://r.example\",\"user\":{\"id\":\"1\"}}}") == 0);
    assert(strcmp(g.session_id, "abc") == 0 && g.seq == 7);
    assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":0}}") == 0);
    assert(sent_op == OP_RESUME && strcmp(sent_session, "abc") == 0 && sent_seq == 7);
    assert(g.heartbeat_ms == 1000); // 0 would heartbeat on every turn

    // Invalid session, resumable: keep it and reconnect. Not resumable: identify next time.
    g.reconnect = 0;
    assert(on_message(&g, "{\"op\":9,\"d\":true}") == 0 && g.reconnect && strcmp(g.session_id, "abc") == 0);
    g.reconnect = 0;
    assert(on_message(&g, "{\"op\":9,\"d\":false}") == 0 && g.reconnect && !g.session_id[0] && !g.resume_url[0]);
    assert(on_message(&g, "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}") == 0 && sent_op == OP_IDENTIFY);

    // Discord asks for a heartbeat: one goes out at once and waits for its ACK.
    assert(on_message(&g, "{\"op\":1,\"d\":null}") == 0 && sent_op == OP_HEARTBEAT && !g.acked);
    assert(on_message(&g, "{\"op\":11}") == 0 && g.acked);

    // A connection whose heartbeat is never acknowledged ends (client side: 0) after the
    // second beat is due, within about two intervals of the 1 s floor.
    gateway z = {.token = "t", .seq = -1};
    script = "{\"op\":10,\"d\":{\"heartbeat_interval\":1000}}";
    heartbeats = 0;
    int64_t t = now_ms();
    assert(run_connection(&z) == 0);
    assert(heartbeats == 1 && elapsed_since(t) >= 1000 && elapsed_since(t) < 4000);

    // R14-12: ghost DM call from our previous gateway session is left on CALL_CREATE and READY.calls,
    // while another device's session is left alone.
    {
        char dir[] = "/tmp/gateway-ghost-XXXXXX";
        assert(mkdtemp(dir));
        voice_set_session_dir(dir);
        char sfile[256];
        snprintf(sfile, sizeof sfile, "%s/voice_session", dir);
        FILE *sf = fopen(sfile, "w");
        assert(sf && fputs("old-sess-1", sf) >= 0 && fclose(sf) == 0);
        assert(on_message(&g, "{\"op\":0,\"s\":10,\"t\":\"READY\",\"d\":{\"session_id\":\"new-sess-2\","
                              "\"resume_gateway_url\":\"wss://r.example\",\"user\":{\"id\":\"42\"},"
                              "\"guilds\":[]}}") == 0);
        voice_op4 op;
        assert(!voice_take_request(&op)); // no ghost in guilds
        // Another device's session must NOT trigger a leave.
        assert(on_message(&g, "{\"op\":0,\"s\":11,\"t\":\"CALL_CREATE\",\"d\":{\"channel_id\":\"900\","
                              "\"voice_states\":[{\"user_id\":\"42\",\"session_id\":\"phone-sess\"}]}}") == 0);
        assert(!voice_take_request(&op));
        // Our previous crashed run's session in CALL_CREATE MUST queue a DM leave.
        assert(on_message(&g, "{\"op\":0,\"s\":12,\"t\":\"CALL_CREATE\",\"d\":{\"channel_id\":\"900\","
                              "\"voice_states\":[{\"user_id\":\"42\",\"session_id\":\"old-sess-1\"}]}}") == 0);
        assert(voice_take_request(&op) && op.guild[0] == 0 && op.channel[0] == 0);
        // Once handled, a duplicate CALL_CREATE does not queue another leave.
        assert(on_message(&g, "{\"op\":0,\"s\":13,\"t\":\"CALL_CREATE\",\"d\":{\"channel_id\":\"900\","
                              "\"voice_states\":[{\"user_id\":\"42\",\"session_id\":\"old-sess-1\"}]}}") == 0);
        assert(!voice_take_request(&op));
        // Ghost DM call directly inside READY.calls also queues a DM leave.
        sf = fopen(sfile, "w");
        assert(sf && fputs("old-sess-3", sf) >= 0 && fclose(sf) == 0);
        assert(on_message(&g, "{\"op\":0,\"s\":14,\"t\":\"READY\",\"d\":{\"session_id\":\"new-sess-4\","
                              "\"resume_gateway_url\":\"wss://r.example\",\"user\":{\"id\":\"42\"},"
                              "\"guilds\":[],\"calls\":[{\"channel_id\":\"901\","
                              "\"voice_states\":[{\"user_id\":\"42\",\"session_id\":\"old-sess-3\"}]}]}}") == 0);
        assert(voice_take_request(&op) && op.guild[0] == 0 && op.channel[0] == 0);
        voice_set_session_dir(NULL);
        unlink(sfile);
        rmdir(dir);

        // A join the line dropped is sent again on the next connection: a resumed session asks for nothing.
        voice_join("9", "56");
        fail_voice = 1;
        assert(send_pending(&g) == -1 && sent_op == OP_VOICE_STATE);
        fail_voice = 0;
        assert(voice_take_request(&op) && !strcmp(op.guild, "9") && !strcmp(op.channel, "56"));
        assert(!voice_take_request(&op));
        voice_leave();
        voice_take_request(&op);
    }

    game_presence();
    game_detection();
    title_names();
    catalog_icons();
    char out[512];
    assert(playing_icon_url("{\"success\":true,\"metadata\":{\"icon\":\"https://cdn.example/x.png\"}}", out, sizeof out) == 0 &&
           strcmp(out, "https://cdn.example/x.png") == 0);
    assert(playing_icon_url("{\"success\":false,\"metadata\":{\"icon\":\"https://cdn.example/x.png\"}}", out, sizeof out) != 0);
    assert(playing_icon_url("{\"success\":true,\"metadata\":{\"icon\":\"http://cdn.example/x.png\"}}", out, sizeof out) != 0);
    assert(playing_icon_url("not json", out, sizeof out) != 0);
    // Store page: the first MASTER image on Sony's image host; anything else is refused.
    const char *page = "x\"role\":\"BACKGROUND\",\"type\":\"IMAGE\",\"url\":\"https://image.api.playstation.com/b.png\""
                       "\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\"https://image.api.playstation.com/vulcan/a-1.png\""
                       "\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\"https://image.api.playstation.com/second.png\"";
    assert(playing_store_icon(page, out, sizeof out) == 0 && strcmp(out, "https://image.api.playstation.com/vulcan/a-1.png") == 0);
    assert(playing_store_icon(page, out, 20) != 0); // too long for out
    assert(playing_store_icon("\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\"https://evil.example/x.png\"", out, sizeof out) != 0);
    assert(playing_store_icon("\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\"https://image.api.playstation.com/a b\"", out, sizeof out) != 0);
    assert(playing_store_icon("\"role\":\"MASTER\",\"type\":\"IMAGE\",\"url\":\"https://image.api.playstation.com/\"", out, sizeof out) != 0);
    assert(playing_store_icon(NULL, out, sizeof out) != 0);
    assert(playing_icon_url("{\"success\":true,\"metadata\":{\"icon\":\"https://cdn.example/x.png\"}}", out, 10) != 0);
    assert(playing_asset("[{\"url\":\"https://cdn.example/x.png\",\"external_asset_path\":\"external/ab/https/cdn.example/x.png\"}]", out,
                         sizeof out) == 0 && strcmp(out, "mp:external/ab/https/cdn.example/x.png") == 0);
    assert(playing_asset("[]", out, sizeof out) != 0 && playing_asset("{}", out, sizeof out) != 0);
    puts("gateway: identify or resume on HELLO, invalid sessions, heartbeat timeout, game presence, title names, covers passed");
    return 0;
}
