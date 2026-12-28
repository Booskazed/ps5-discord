#include "gateway.h"
#include "json_num.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>

#include <cJSON.h>

#include "account_status.h"
#include "broadcast.h"
#include "browser_storage.h"
#include "chat.h"
#include "http.h"
#include "log.h"
#include "notify.h"
#include "playing.h"
#include "prefs.h"
#include "props.h"
#include "status.h"
#include "voice.h"
#include "stream.h"
#include "watch.h"
#include "ws.h"
#include "zstream.h"

#define GATEWAY_URL "wss://gateway.discord.gg"
#define GATEWAY_QUERY "/?encoding=json&v=9&compress=zlib-stream"
// Same value the web client sent in build 641004 (docs/gateway.md).
#define CAPABILITIES 1734653

enum { OP_DISPATCH = 0, OP_HEARTBEAT = 1, OP_IDENTIFY = 2, OP_PRESENCE = 3, OP_VOICE_STATE = 4, OP_RESUME = 6, OP_RECONNECT = 7,
       OP_INVALID_SESSION = 9, OP_HELLO = 10, OP_HEARTBEAT_ACK = 11, OP_GUILD_SUBSCRIPTIONS_BULK = 37 };

typedef struct {
    const char *token;
    ws_conn ws;
    zstream z;
    int64_t seq; // -1 until the first dispatch
    char session_id[128];
    char resume_url[256];
    int heartbeat_ms;
    int bad_date; // the last try: Discord's certificate is not good at this PS5's date
    int ready; // READY or RESUMED on this connection: Discord took us
    int64_t next_heartbeat; // monotonic ms, 0 = not started
    int acked;
    int reconnect; // set by handlers: leave the read loop
    char game[128]; // the game Discord shows for this session ("" none)
    char cover[512]; // ... and its picture (playing_cover)
    char detail[64]; // ... and the line under it
    int ps4;         // ... and whether it is a PS4 game
    const char *status; // the status Discord has from us
    int64_t presence_next; // monotonic ms: no picked status before it
    int64_t game_check; // monotonic ms of the next look at the console's game
    char seen[128]; // the game in front, kept across reconnects for this account
    int64_t since; // when it was first seen: Discord shows the time played
    int asked_who, ask_again, refused, told; // sign_in_ended()
    int64_t next_question;
} gateway;

// All socket I/O stays on the gateway thread (an mbedTLS context is not safe for a
// concurrent read and write). Other threads leave requests here.
static pthread_mutex_t pending_lock = PTHREAD_MUTEX_INITIALIZER;
static char pending_subscribe[32];

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int send_json(gateway *g, cJSON *msg)
{
    char *s = cJSON_PrintUnformatted(msg);
    cJSON_Delete(msg);
    if (!s)
        return -1;
    int r = ws_send(&g->ws, WS_TEXT, s, strlen(s));
    free(s);
    return r;
}

static cJSON *op_msg(int op, cJSON *d)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddNumberToObject(m, "op", op);
    cJSON_AddItemToObject(m, "d", d ? d : cJSON_CreateNull());
    return m;
}

static int send_heartbeat(gateway *g)
{
    g->acked = 0;
    return send_json(g, op_msg(OP_HEARTBEAT, g->seq >= 0 ? cJSON_CreateNumber((double)g->seq) : NULL));
}

static int send_identify(gateway *g)
{
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "token", g->token);
    cJSON_AddNumberToObject(d, "capabilities", CAPABILITIES);
    char agent[AGENT_MAX];
    props_agent(g->token, agent);
    cJSON_AddItemToObject(d, "properties", props_create(agent));
    cJSON *pr = cJSON_AddObjectToObject(d, "presence");
    cJSON_AddStringToObject(pr, "status", "unknown");
    cJSON_AddNumberToObject(pr, "since", 0);
    cJSON_AddArrayToObject(pr, "activities");
    cJSON_AddFalseToObject(pr, "afk");
    cJSON_AddFalseToObject(d, "compress");
    cJSON *cs = cJSON_AddObjectToObject(d, "client_state");
    cJSON_AddObjectToObject(cs, "guild_versions");
    LOG("gateway: identify");
    return send_json(g, op_msg(OP_IDENTIFY, d));
}

static int send_resume(gateway *g)
{
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "token", g->token);
    cJSON_AddStringToObject(d, "session_id", g->session_id);
    cJSON_AddNumberToObject(d, "seq", (double)g->seq);
    LOG("gateway: resume seq %lld", (long long)g->seq);
    return send_json(g, op_msg(OP_RESUME, d));
}

static void drop_session(gateway *g)
{
    g->session_id[0] = 0;
    g->resume_url[0] = 0;
    g->seq = -1;
}

static void follow_status(const cJSON *settings);

static void on_dispatch(gateway *g, const char *t, cJSON *d)
{
    chat_dispatch(t, d);
    if (strcmp(t, "READY") == 0) {
        const char *sid = cJSON_GetStringValue(cJSON_GetObjectItem(d, "session_id"));
        const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(d, "resume_gateway_url"));
        const char *name = cJSON_GetStringValue(
            cJSON_GetObjectItem(cJSON_GetObjectItem(d, "user"), "username"));
        const char *me = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(d, "user"), "id"));
        voice_set_self(me ? me : "");
        voice_on_ready(d);
        snprintf(g->session_id, sizeof g->session_id, "%s", sid ? sid : "");
        snprintf(g->resume_url, sizeof g->resume_url, "%s", url ? url : "");
        g->game[0] = g->cover[0] = g->detail[0] = g->ps4 = 0; // IDENTIFY sent no activities
        g->game_check = 0;
        g->status = NULL;
        follow_status(cJSON_GetObjectItem(d, "user_settings_proto")); // it may have changed while we were away
        status_user(name, cJSON_GetArraySize(cJSON_GetObjectItem(d, "guilds")),
                    cJSON_GetArraySize(cJSON_GetObjectItem(d, "private_channels")));
        status_state("ready");
        status_note(NULL);
        g->ready = 1;
        status_attempt(0);
        char age[48];
        LOG("gateway: accepted %s", http_sign_in_age(age));
        LOG("gateway: READY as %s, %d guilds, %d DMs, resume via %.*s", name ? name : "?",
            cJSON_GetArraySize(cJSON_GetObjectItem(d, "guilds")),
            cJSON_GetArraySize(cJSON_GetObjectItem(d, "private_channels")),
            (int)strcspn(g->resume_url, "?#"), g->resume_url);
    } else if (strcmp(t, "RESUMED") == 0) {
        status_state("ready");
        status_note(NULL);
        g->ready = 1;
        status_attempt(0);
        LOG("gateway: RESUMED");
    } else if (strcmp(t, "USER_SETTINGS_PROTO_UPDATE") == 0) {
        const cJSON *s = cJSON_GetObjectItem(d, "settings");
        if (json_int(s, "type", 0) == 1) // the general ones; private, so never logged
            follow_status(cJSON_GetObjectItem(s, "proto"));
        status_event();
        LOG("gateway: %s s=%lld", t, (long long)g->seq);
    } else if (strcmp(t, "VOICE_STATE_UPDATE") == 0) {
        LOG("gateway: VOICE_STATE_UPDATE %s mute=%d", cJSON_GetObjectItem(d, "guild_id") &&
            !cJSON_IsNull(cJSON_GetObjectItem(d, "guild_id")) ? "guild" : "call",
            cJSON_IsTrue(cJSON_GetObjectItem(d, "self_mute")));
        voice_on_state(d);
    } else if (strcmp(t, "VOICE_SERVER_UPDATE") == 0) {
        voice_on_server(d);
    } else if (strcmp(t, "CALL_CREATE") == 0) {
        voice_on_call(d);
        status_event();
        LOG("gateway: %s s=%lld", t, (long long)g->seq);
    } else if (strncmp(t, "STREAM_", 7) == 0) {
        LOG("gateway: %s", t);
        stream_on_dispatch(t, d);
        watch_on_dispatch(t, d);
    } else {
        // Event names only; message contents stay out of the console log.
        status_event();
        LOG("gateway: %s s=%lld", t, (long long)g->seq);
    }
}

static int on_message(gateway *g, const char *json)
{
    cJSON *m = cJSON_Parse(json);
    if (!m)
        return LOG("gateway: bad json"), -1;
    int op = (int)json_int(m, "op", 0);
    cJSON *s = cJSON_GetObjectItem(m, "s"), *d = cJSON_GetObjectItem(m, "d");
    if (cJSON_IsNumber(s))
        g->seq = (int64_t)s->valuedouble;

    int r = 0;
    switch (op) {
    case OP_HELLO:
        g->heartbeat_ms = (int)json_int(d, "heartbeat_interval", 41250);
        if (g->heartbeat_ms < 1000) // 0 would be a heartbeat on every turn of the loop
            g->heartbeat_ms = 1000;
        g->next_heartbeat = now_ms() + (int64_t)(g->heartbeat_ms * (rand() / (RAND_MAX + 1.0)));
        g->acked = 1;
        LOG("gateway: HELLO, heartbeat %d ms", g->heartbeat_ms);
        r = g->session_id[0] ? send_resume(g) : send_identify(g);
        break;
    case OP_HEARTBEAT_ACK:
        g->acked = 1;
        break;
    case OP_HEARTBEAT:
        r = send_heartbeat(g);
        break;
    case OP_RECONNECT:
        LOG("gateway: server asked to reconnect");
        g->reconnect = 1;
        break;
    case OP_INVALID_SESSION:
        LOG("gateway: invalid session (resumable: %s)", cJSON_IsTrue(d) ? "yes" : "no");
        if (!cJSON_IsTrue(d)) {
            drop_session(g);
            sleep(1 + rand() % 5); // docs: wait 1-5 s before a fresh identify
        }
        g->reconnect = 1;
        break;
    case OP_DISPATCH: {
        const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(m, "t"));
        if (t)
            on_dispatch(g, t, d);
        break;
    }
    default:
        LOG("gateway: unhandled op %d", op);
    }
    cJSON_Delete(m);
    return r;
}

static int send_pending(gateway *g);

static _Atomic int switching; // gateway_switch: another console user's account is wanted

void gateway_switch(int on)
{
    switching = on;
}

static _Atomic int retry_now;

void gateway_retry(void)
{
    retry_now = 1;
}

int gateway_switching(void)
{
    return switching;
}

static int stop_opening(void *unused)
{
    (void)unused;
    return switching;
}

// Discord can end a sign-in and leave its connection open: then calls work, and every request is refused. So Discord is
// asked who is signed in once after each start, and again when requests are refused (http_sign_in_refused).
enum { WHO_NOBODY_ASKED, WHO_ASKING, WHO_GOOD, WHO_ENDED, WHO_UNKNOWN };
#define WHO_REFUSALS 4 // in a row, with nothing else in between
#define WHO_WAIT_S 4
#define WHO_TRIES 12
static _Atomic unsigned who_run; // an answer for another account, or an earlier question, does not count
static _Atomic int who;

static int ask_who(const char *token, unsigned run)
{
    for (int tries = 0, refusals = 0; tries < WHO_TRIES; tries++) {
        if (who_run != run)
            return WHO_UNKNOWN; // the next account's refusals are counted by now
        http_response r = http_request("GET", "/users/@me", NULL, token);
        free(r.body);
        if (r.status == 200)
            return WHO_GOOD;
        refusals = r.status == 401 ? refusals + 1 : 0; // no network, too many requests, Discord's own trouble: no answer
        if (refusals == WHO_REFUSALS)
            return WHO_ENDED;
        for (int i = 0; i < (refusals ? WHO_WAIT_S : 30); i++) {
            if (who_run != run)
                return WHO_UNKNOWN;
            sleep(1);
        }
    }
    return WHO_UNKNOWN;
}

struct who_question {
    unsigned run;
    char token[256];
};

static void *who_main(void *arg)
{
    struct who_question *q = arg;
    const int found = ask_who(q->token, q->run);
    pthread_mutex_lock(&pending_lock);
    if (who_run == q->run)
        who = found;
    pthread_mutex_unlock(&pending_lock);
    storage_wipe(q, sizeof *q);
    free(q);
    return NULL;
}

static void ask_who_again(const char *token)
{
    struct who_question *q = malloc(sizeof *q);
    pthread_mutex_lock(&pending_lock);
    const unsigned run = ++who_run;
    who = q ? WHO_ASKING : WHO_UNKNOWN;
    pthread_mutex_unlock(&pending_lock);
    if (!q)
        return;
    q->run = run;
    snprintf(q->token, sizeof q->token, "%s", token);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    if (pthread_create(&t, &attr, who_main, q) != 0) {
        storage_wipe(q, sizeof *q);
        free(q);
        who = WHO_UNKNOWN;
    }
    pthread_attr_destroy(&attr);
}

static int on_air(void)
{
    const char *live = bc_state();
    return voice_wanted() || strcmp(live, "starting") == 0 || strcmp(live, "live") == 0;
}

// 1: this sign-in is over, although its connection is not. In a call or Go Live that waits: those still work.
static int sign_in_ended(gateway *g)
{
    if (!g->ready)
        return 0;
    if (http_sign_in_refused()) {
        LOG("gateway: connected, but Discord refuses this sign-in's requests");
        g->refused = g->ask_again = 1;
    }
    if (g->refused && who == WHO_UNKNOWN) // no answer to that yet
        g->ask_again = 1;
    // One question at a time, and one that found the end is the last. Refused again and again: every 20 minutes.
    if ((!g->asked_who || (g->ask_again && now_ms() >= g->next_question)) && who != WHO_ASKING && who != WHO_ENDED) {
        if (g->ask_again)
            g->next_question = now_ms() + 20 * 60 * 1000;
        g->asked_who = 1;
        g->ask_again = 0;
        ask_who_again(g->token);
    }
    const int found = who, busy = on_air();
    // Known to Discord and refused all the same: the person decides, nothing is signed out here.
    if (!g->told && ((found == WHO_ENDED && busy) || (g->refused && (found == WHO_GOOD || found == WHO_UNKNOWN))) &&
        !bc_hides_messages()) {
        g->told = 1;
        notify_system("Dcord", "Discord refuses this sign-in, so messages won't load. Sign out in Settings, then sign in again.", NULL); // also with the app in front, which only shows empty chats
    }
    if (found != WHO_ENDED || busy)
        return 0;
    LOG("gateway: Discord ended this sign-in and left it connected");
    return 1;
}

// One connection. Returns the server close code, 0 for a client-side reconnect, -1 on error.
static int run_connection(gateway *g)
{
    char url[320];
    snprintf(url, sizeof url, "%s%s", g->resume_url[0] ? g->resume_url : GATEWAY_URL, GATEWAY_QUERY);
    status_state("connecting");
    char agent[AGENT_MAX];
    props_agent(g->token, agent);
    if (ws_open_cancel(&g->ws, url, agent, stop_opening, NULL) != 0) {
        tls_close(&g->ws.tls);
        g->bad_date = g->ws.tls.cert_date_invalid;
        return -1;
    }
    g->ws.tls.cancel = NULL; // open: a switch of users ends it with a close message
    if (zstream_init(&g->z) != 0) {
        ws_close(&g->ws, 1000);
        return -1;
    }
    g->next_heartbeat = 0;
    g->reconnect = 0;
    int64_t started = now_ms();

    int result = 0;
    for (;;) {
        if (switching) {
            result = GATEWAY_SWITCH;
            break;
        }
        int timeout = 1000; // short, so requests from other threads go out quickly
        if (g->next_heartbeat) {
            int64_t left = g->next_heartbeat - now_ms();
            timeout = left <= 0 ? 0 : left < timeout ? (int)left : timeout;
        }
        // Heartbeat on schedule even while events keep the socket busy.
        if (g->next_heartbeat && now_ms() >= g->next_heartbeat) {
            if (!g->acked) { // zombied connection
                LOG("gateway: heartbeat not acked, reconnecting");
                break;
            }
            if (send_heartbeat(g) != 0) {
                result = -1;
                break;
            }
            g->next_heartbeat += g->heartbeat_ms;
            continue;
        }
        voice_tick();
        if (sign_in_ended(g)) {
            result = 4004;
            break;
        }
        if (send_pending(g) != 0) {
            result = -1;
            break;
        }
        int r = ws_recv(&g->ws, timeout);
        if (r == 0) {
            if (!g->next_heartbeat && now_ms() - started >= 30000) {
                LOG("gateway: no HELLO");
                result = -1;
                break;
            }
            continue;
        }
        if (r == WS_CLOSE) {
            result = g->ws.close_code;
            break;
        }
        if (r < 0) {
            result = -1;
            break;
        }
        const char *json = (const char *)g->ws.msg;
        if (r == WS_BINARY) {
            int z = zstream_feed(&g->z, g->ws.msg, g->ws.msg_len);
            if (z < 0) {
                LOG("gateway: inflate failed");
                result = -1;
                break;
            }
            if (z == 0)
                continue;
            json = g->z.out;
        }
        if (on_message(g, json) != 0 || g->reconnect)
            break;
    }
    zstream_free(&g->z);
    // 4000 keeps the session resumable; 1000 ends it (another user's account is next).
    ws_close(&g->ws, result == GATEWAY_SWITCH ? 1000 : 4000);
    return result;
}

int gateway_subscribe(const char *guild_id)
{
    pthread_mutex_lock(&pending_lock);
    snprintf(pending_subscribe, sizeof pending_subscribe, "%s", guild_id);
    pthread_mutex_unlock(&pending_lock);
    return 0;
}

// Op 4: join, move, leave or change mute/deaf in a voice channel.
static int send_voice_state(gateway *g, const voice_op4 *v)
{
    cJSON *d = cJSON_CreateObject();
    cJSON_AddItemToObject(d, "guild_id", v->guild[0] ? cJSON_CreateString(v->guild) : cJSON_CreateNull());
    cJSON_AddItemToObject(d, "channel_id", v->channel[0] ? cJSON_CreateString(v->channel) : cJSON_CreateNull());
    cJSON_AddBoolToObject(d, "self_mute", v->mute || v->system_mute);
    cJSON_AddBoolToObject(d, "self_deaf", v->deaf);
    cJSON_AddFalseToObject(d, "self_video");
    cJSON_AddNumberToObject(d, "flags", 2);
    LOG("gateway: voice state %s", v->channel[0] ? "join" : "leave");
    return send_json(g, op_msg(OP_VOICE_STATE, d));
}

// Discord's "Playing <game>": a look every 15 s, op 3 only on a change (Discord allows
// 5 presence updates per 20 s). A RESUME keeps the session's presence; READY starts none.
// The status picked on the console; "unknown" keeps the one set elsewhere.
static const char *_Atomic picked_status = "unknown";

static account_status newest; // what the account was last seen with, also while nothing is picked
static pthread_mutex_t picked_lock = PTHREAD_MUTEX_INITIALIZER;

// Our own saves and Discord's events arrive in any order: an older one is no news. -1: not taken.
static int take_status(const account_status *s, unsigned session, int ours)
{
    int r = -1;
    pthread_mutex_lock(&picked_lock);
    if (s->status && session == chat_session()) {
        if (!s->version || s->version >= newest.version) {
            // ponytail: one without a version counts as new; ask Discord again if they turn out to come late
            newest.status = s->status;
            if (s->version)
                newest.version = s->version;
        }
        r = s->status == newest.status ? 0 : -1;
        if (r == 0 && (ours || strcmp(picked_status, "unknown") != 0))
            picked_status = s->status;
    }
    pthread_mutex_unlock(&picked_lock);
    return r;
}

int gateway_set_status(const account_status *s, unsigned session)
{
    return take_status(s, session, 1);
}

// Another device chose a status for the account. A session that says one of its own would go on
// saying it, so ours follows once it does; "unknown" is Discord's to fill in.
static void follow_status(const cJSON *settings)
{
    const account_status s = account_status_read(cJSON_GetStringValue(settings));
    take_status(&s, chat_session(), 0);
}

// The cover arrives a look or two after the name, and is sent then.
static int send_game(gateway *g)
{
    int64_t now = now_ms();
    const char *status = picked_status;
    if (!g->status)
        g->status = "unknown"; // as IDENTIFY sent it
    // A picked status does not wait for the next look, but Discord takes 5 updates in 20 s at most.
    if (now < g->game_check && (status == g->status || now < g->presence_next))
        return 0;
    g->game_check = now + 15000;
    char title[16], name[128] = "", cover[512] = "", detail[64] = "";
    if (prefs_get("share_game"))
        playing_now(title, name, sizeof name, detail, sizeof detail);
    else
        playing_forget();
    if (name[0])
        playing_cover(title, g->token, cover, sizeof cover);
    if (strcmp(name, g->seen) != 0) {
        snprintf(g->seen, sizeof g->seen, "%s", name);
        g->since = (int64_t)time(NULL) * 1000;
    }
    const int ps4 = name[0] && strncmp(title, "CUS", 3) == 0; // CUSA, CUSB
    if (strcmp(name, g->game) == 0 && strcmp(cover, g->cover) == 0 && strcmp(detail, g->detail) == 0 &&
        ps4 == g->ps4 && strcmp(status, g->status) == 0) {
        g->status = status;
        return 0;
    }
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "status", status);
    cJSON_AddNumberToObject(d, "since", 0);
    cJSON *acts = cJSON_AddArrayToObject(d, "activities");
    if (name[0]) {
        cJSON *a = cJSON_CreateObject();
        cJSON_AddNumberToObject(a, "type", 0);
        cJSON_AddStringToObject(a, "name", name);
        // "Playing on PlayStation" above the game. Not in Discord's own docs; docs.discord.food lists both.
        cJSON_AddStringToObject(a, "platform", ps4 ? "ps4" : "ps5");
        cJSON_AddNumberToObject(cJSON_AddObjectToObject(a, "timestamps"), "start", (double)g->since);
        if (PLAYING_APP_ID[0]) // its icon when there is no cover
            cJSON_AddStringToObject(a, "application_id", PLAYING_APP_ID);
        if (cover[0]) {
            cJSON *assets = cJSON_AddObjectToObject(a, "assets");
            cJSON_AddStringToObject(assets, "large_image", cover);
            cJSON_AddStringToObject(assets, "large_text", name);
        }
        if (detail[0])
            cJSON_AddStringToObject(a, "details", detail);
        cJSON_AddItemToArray(acts, a);
    }
    cJSON_AddFalseToObject(d, "afk");
    LOG("gateway: playing %s, status %s", name[0] ? name : "nothing", status);
    g->presence_next = now + 4000;
    int r = send_json(g, op_msg(OP_PRESENCE, d));
    if (r == 0) { // record what we sent only once it left; a failed send retries next poll
        snprintf(g->game, sizeof g->game, "%s", name);
        snprintf(g->cover, sizeof g->cover, "%s", cover);
        snprintf(g->detail, sizeof g->detail, "%s", detail);
        g->ps4 = ps4;
        g->status = status;
    }
    return r;
}

// Called on the gateway thread between reads.
static int send_pending(gateway *g)
{
    // Only once Discord took this connection (READY or RESUMED): anything sent before the
    // resume is answered with 4003 and lost with the connection. It waits in its queue.
    if (!g->ready)
        return 0;
    voice_check_live_join(chat_call_active);
    voice_op4 v;
    if (voice_take_request(&v)) {
        if (v.leave_first) { // otherwise a join of the channel Discord has us in brings no reply
            voice_op4 leave = {.mute = v.mute, .deaf = v.deaf, .system_mute = v.system_mute};
            if (send_voice_state(g, &leave) != 0) {
                voice_request_lost();
                return -1;
            }
        }
        if (send_voice_state(g, &v) != 0) {
            voice_request_lost(); // a resumed session never hears of it otherwise
            return -1;
        }
    }
    if (send_game(g) != 0)
        return -1;
    cJSON *op;
    while ((op = stream_take_gateway())) {
        cJSON *kept = cJSON_Duplicate(op, 1);
        if (send_json(g, op) != 0) { // Go Live ops 18, 22, 19
            stream_return_gateway(kept);
            return -1;
        }
        cJSON_Delete(kept);
    }
    while ((op = watch_take_gateway())) {
        cJSON *kept = cJSON_Duplicate(op, 1);
        if (send_json(g, op) != 0) { // watching, ops 20 and 19
            watch_return_gateway(kept);
            return -1;
        }
        watch_sent_gateway();
        cJSON_Delete(kept);
    }
    char guild[32];
    pthread_mutex_lock(&pending_lock);
    snprintf(guild, sizeof guild, "%s", pending_subscribe);
    pending_subscribe[0] = 0;
    pthread_mutex_unlock(&pending_lock);
    if (!guild[0])
        return 0;
    cJSON *sub = cJSON_CreateObject(), *subs = cJSON_AddObjectToObject(sub, "subscriptions");
    cJSON *opts = cJSON_AddObjectToObject(subs, guild);
    cJSON_AddTrueToObject(opts, "typing");
    cJSON_AddTrueToObject(opts, "activities");
    cJSON_AddTrueToObject(opts, "threads");
    return send_json(g, op_msg(OP_GUILD_SUBSCRIPTIONS_BULK, sub));
}

// Why the gateway cannot be reached, for the app's connecting screen. A failed name
// lookup almost always means the console's DNS is down (e.g. nanoDNS not started).
static int diagnostic_cancel(void *ctx)
{
    (void)ctx;
    return gateway_switching();
}

static void note_unreachable(int bad_date)
{
    if (bad_date) {
        status_note("Check the console's date and time.");
        return;
    }
    int dns_ok = tls_resolve("gateway.discord.gg", "443", tls_now_ms() + 1000, diagnostic_cancel, NULL) > 0;
    // Short: the app shows it on one line. No address at all is almost always no network.
    status_note(dns_ok ? "Can't reach Discord." : "No internet connection.");
}

static int run_account(const char *token)
{
    gateway g = {.token = token, .seq = -1};
    pthread_mutex_lock(&picked_lock);
    picked_status = "unknown"; // another account keeps its own
    newest = (account_status){0};
    pthread_mutex_unlock(&picked_lock);
    int backoff = 1, attempt = 0;
    for (;;) {
        int code = run_connection(&g);
        if (code == GATEWAY_SWITCH)
            return code;
        const int action = gateway_close_action(code);
        if (action == GATEWAY_STOP) {
            char age[48];
            LOG("gateway: fatal close %d %s, stopping", code, http_sign_in_age(age));
            return code;
        }
        if (action == GATEWAY_FRESH)
            drop_session(&g);
        // Only a session Discord accepted resets the wait: a close after HELLO (rate limit,
        // invalid session) must not turn into an identify every second.
        if (g.ready)
            backoff = 1, attempt = 0;
        else if (!g.heartbeat_ms && backoff >= 2) // no HELLO a second time in a row: say why in the app
            note_unreachable(g.bad_date);
        g.heartbeat_ms = 0;
        g.ready = 0;
        g.bad_date = 0;
        char age[48];
        LOG("gateway: connection ended (%d) %s, retry in %d s", code, http_sign_in_age(age), backoff);
        status_attempt(++attempt);
        retry_now = 0;
        for (int i = 0; i < backoff * 5 && !switching && !retry_now; i++) // another user, or Retry now: go now
            usleep(200000);
        if (switching)
            return GATEWAY_SWITCH;
        backoff = gateway_next_wait(backoff);
    }
}

static void who_reset(void) // Discord is not asked about this sign-in any more
{
    pthread_mutex_lock(&pending_lock);
    who_run++;
    who = WHO_NOBODY_ASKED;
    pthread_mutex_unlock(&pending_lock);
}

int gateway_run(const char *token)
{
    who_reset();
    const int code = run_account(token);
    who_reset();
    return code;
}
