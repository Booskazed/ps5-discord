// SPDX-License-Identifier: AGPL-3.0-or-later
// What a call says to Discord, message by message, with and without friends' cameras. The websocket is a script.
#include "../src/ws.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int fake_send(ws_conn *ws, int op, const void *p, size_t n);
static int fake_recv(ws_conn *ws, int ms, int fd);
#define ws_send(ws, op, p, n) fake_send(ws, op, p, n)
#define ws_recv_wake fake_recv
#include "../src/voice.c"

static char said[32][900];
static int n_said;
static const char *const *script; // NULL: a pause of a few turns, then the next line; "" ends the connection
static int pause_turns;
static void (*step)(int at);
static int at;

// Discord's side of op 15: whoever is not named gets "any", the voices too.
#define VOICE_SSRC "9"
static int passes(cJSON *d, const char *ssrc)
{
    const cJSON *one = cJSON_GetObjectItem(d, ssrc), *any = cJSON_GetObjectItem(d, "any");
    return (one ? one->valueint : any ? any->valueint : 100) > 0;
}

static int fail_want; // the line drops while op 15 is said
static int fake_send(ws_conn *ws, int op, const void *p, size_t n)
{
    (void)ws;
    if (fail_want && op == WS_TEXT && strstr(p, "\"op\":15"))
        return fail_want = 0, -1;
    if (op != WS_TEXT)
        return 0;
    assert(n_said < 32 && n < sizeof said[0]);
    memcpy(said[n_said], p, n);
    said[n_said++][n] = 0;
    cJSON *m = cJSON_Parse(said[n_said - 1]);
    if (cJSON_GetObjectItem(m, "op")->valueint == 15)
        assert(passes(cJSON_GetObjectItem(m, "d"), VOICE_SSRC)); // whatever is asked about pictures, the friend is heard
    cJSON_Delete(m);
    return 0;
}

static int fake_recv(ws_conn *ws, int ms, int fd)
{
    static char line[900];
    (void)ms, (void)fd;
    if (pause_turns) {
        pause_turns--;
        return 0;
    }
    if (step)
        step(at);
    const char *s = script[at++];
    if (!s) {
        pause_turns = 2;
        return 0;
    }
    if (!*s)
        return -1;
    snprintf(line, sizeof line, "%s", s);
    ws->msg = (void *)line;
    ws->msg_len = strlen(line);
    return WS_TEXT;
}

static vthread *call(void)
{
    vthread *t = calloc(1, sizeof *t);
    snprintf(t->server_id, sizeof t->server_id, "41");
    snprintf(t->channel_id, sizeof t->channel_id, "77");
    snprintf(t->user_id, sizeof t->user_id, "2");
    snprintf(t->session_id, sizeof t->session_id, "sess");
    snprintf(t->token, sizeof t->token, "tok");
    snprintf(t->mode, sizeof t->mode, "%s", VOICE_MODE_GCM);
    t->udp = -1;
    t->seq_ack = -1;
    cur = t;
    return t;
}

static int run(vthread *t, const char *const *lines, void (*each)(int))
{
    script = lines, step = each, at = 0, pause_turns = 0, n_said = 0;
    t->healthy = 0; // as connect_once does
    const int r = run_session(t);
    audio_release(t);
    return r;
}

static int told(const char *text)
{
    int n = 0;
    for (int i = 0; i < n_said; i++)
        n += strcmp(said[i], text) == 0;
    return n;
}

#define KEY "[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32]"
#define HELLO "{\"op\":8,\"d\":{\"heartbeat_interval\":60000}}"
#define SESSION "{\"op\":4,\"d\":{\"mode\":\"aead_aes256_gcm_rtpsize\",\"dave_protocol_version\":0,\"secret_key\":" KEY "}}"
#define CAMERA(user, on) "{\"op\":12,\"d\":{\"user_id\":\"" user "\",\"audio_ssrc\":" VOICE_SSRC ",\"video_ssrc\":0,\"streams\":[" \
    "{\"rid\":\"50\",\"quality\":50,\"ssrc\":560,\"rtx_ssrc\":561,\"active\":" on "}," \
    "{\"rid\":\"100\",\"quality\":100,\"ssrc\":555,\"rtx_ssrc\":556,\"active\":" on "}]}}"
#define NOBODY "{\"op\":15,\"d\":{\"any\":100}}"
#define NOTHING "{\"op\":15,\"d\":{\"any\":100,\"555\":0,\"560\":0}}"
#define THAT_ONE "{\"op\":15,\"d\":{\"any\":100,\"555\":100,\"560\":0}}"

static int ends;
static int seen(int slot, const uint8_t *p, size_t n, uint32_t ts, int key_picture, int turn) { (void)slot, (void)n, (void)ts, (void)key_picture, (void)turn; ends += !p; return 1; }
static int opens; // without libdave no camera can be opened

static void with_friend(int i)
{
    if (i == 5) {
        assert(!camera_on("2") && camera_on("123")); // our own is none of our business
        assert(told(NOTHING) == 1 && !told(THAT_ONE)); // nobody opened it: no picture is asked for
        opens = camera_watch(0, "123", seen);
    }
    if (i == 7) {
        assert(told(THAT_ONE) == opens);
        camera_stop(0);
    }
    if (i == 8)
        assert(told(NOTHING) == 1 + opens && ends == opens), opens = camera_watch(0, "123", seen);
    if (i == 11) { // it went off
        assert(!camera_on("123") && !camera_watched(0, NULL) && told(NOTHING) == 1 + opens && told(NOBODY) == 1);
        camera_stop(0); // its last word is in
        ends = 0;
    }
    if (i == 12) { // on again: it stays closed
        assert(camera_on("123") && !camera_watched(0, NULL) && told(THAT_ONE) == 2 * opens && told(NOTHING) == 2 + opens);
        opens = camera_watch(0, "123", seen);
    }
    if (i == 13)
        assert(!camera_on("123") && !camera_watched(0, NULL)); // the person left
}

#define SECOND "{\"op\":12,\"d\":{\"user_id\":\"456\",\"video_ssrc\":600,\"rtx_ssrc\":601}}"
#define BOTH_OFF "{\"op\":15,\"d\":{\"any\":100,\"555\":0,\"560\":0,\"600\":0}}"
#define BOTH_ON "{\"op\":15,\"d\":{\"any\":100,\"555\":70,\"560\":0,\"600\":70}}"
#define SECOND_ON "{\"op\":15,\"d\":{\"any\":100,\"555\":0,\"560\":0,\"600\":70}}"

static void with_two(int i)
{
    if (i == 5)
        assert(told(BOTH_OFF) == 1), opens = camera_watch(0, "123", seen) && camera_watch(1, "456", seen);
    if (i == 6) { // the same two in other places: nothing new to say
        assert(told(BOTH_ON) == opens);
        camera_stop(0), camera_stop(1);
        assert((camera_watch(0, "456", seen) && camera_watch(1, "123", seen)) == opens);
    }
    if (i == 7)
        assert(told(BOTH_ON) == opens), camera_stop(1);
    if (i == 8)
        assert(told(SECOND_ON) == opens), camera_stop(0);
    if (i == 9)
        assert(told(BOTH_OFF) == 1 + opens);
}

int main(void)
{
    // Op 15 itself: none, one (letter for letter what it was), two, and one that is wanted but not in the list.
    static const uint32_t list[] = {555, 560, 600};
    static const camera_want two_wants[] = {{555, 70}, {600, 50}}, not_listed[] = {{9, 70}};
    const struct { const camera_want *wants; int n; const char *says; } op15[] = {
        {NULL, 0, BOTH_OFF},
        {two_wants, 1, "{\"op\":15,\"d\":{\"any\":100,\"555\":70,\"560\":0,\"600\":0}}"},
        {two_wants, 2, "{\"op\":15,\"d\":{\"any\":100,\"555\":70,\"560\":0,\"600\":50}}"},
        {not_listed, 1, BOTH_OFF}};
    for (size_t i = 0; i < sizeof op15 / sizeof *op15; i++) {
        char *m = voice_json_want(list, 3, op15[i].wants, op15[i].n);
        assert(!strcmp(m, op15[i].says));
        free(m);
    }
    const int dave = (int)daveMaxSupportedProtocolVersion();
    char plain[200], video[400];
    snprintf(plain, sizeof plain, "{\"op\":0,\"d\":{\"server_id\":\"41\",\"user_id\":\"2\",\"session_id\":\"sess\",\"token\":\"tok\","
             "\"max_dave_protocol_version\":%d}}", dave);
    snprintf(video, sizeof video, "{\"op\":0,\"d\":{\"server_id\":\"41\",\"channel_id\":\"77\",\"user_id\":\"2\",\"session_id\":\"sess\","
             "\"token\":\"tok\",\"max_dave_protocol_version\":%d,\"video\":true,\"streams\":[{\"type\":\"video\",\"rid\":\"100\",\"quality\":100}]}}", dave);

    // Without cameras (the default): letter for letter what a call always said, also when somebody has a camera on.
    assert(cameras == CORE_CAMERAS);
    voice_test_cameras(0);
    static const char *const quiet[] = {HELLO, SESSION, NULL, CAMERA("123", "true"), NULL, ""};
    vthread *t = call();
    assert(run(t, quiet, NULL) == -1);
    assert(!strcmp(said[0], plain) && !strstr(said[n_said - 1], "\"any\"") && !camera_on("123") && !t->video);
    for (int i = 0; i < n_said; i++)
        assert(!strstr(said[i], "\"op\":15") && !strstr(said[i], "video"));
    const int without = n_said;
    free(t);
    char *s = voice_json_select_udp("203.0.113.7", 50000, VOICE_MODE_GCM);
    assert(!strcmp(s, "{\"op\":1,\"d\":{\"protocol\":\"udp\",\"data\":{\"address\":\"203.0.113.7\",\"port\":50000,\"mode\":\"aead_aes256_gcm_rtpsize\"}}}"));
    free(s);

    // With cameras, and nobody has one on: only the identify differs. A list of sizes that rest is no camera.
    voice_test_cameras(1);
    static const char *const nobody[] = {HELLO, SESSION, NULL, CAMERA("123", "false"), NULL, ""};
    t = call();
    assert(run(t, nobody, NULL) == -1);
    assert(!strcmp(said[0], video) && !strstr(said[n_said - 1], "\"any\"") && n_said == without);
    s = voice_json_select_video("203.0.113.7", 50000, VOICE_MODE_GCM);
    assert(!strcmp(s, "{\"op\":1,\"d\":{\"protocol\":\"udp\",\"data\":{\"address\":\"203.0.113.7\",\"port\":50000,\"mode\":\"aead_aes256_gcm_rtpsize\"},"
                      "\"codecs\":[{\"name\":\"opus\",\"type\":\"audio\",\"priority\":1000,\"payload_type\":120},"
                      "{\"name\":\"H264\",\"type\":\"video\",\"priority\":1000,\"payload_type\":101,\"rtx_payload_type\":102,\"encode\":true,\"decode\":true}]}}"));
    free(s);

    free(t);
    // A picture that claims the number of somebody who has not spoken yet: it is never named (fake_send looks).
    static const char *const early[] = {HELLO, SESSION, NULL, CAMERA("123", "true"), "{\"op\":12,\"d\":{\"user_id\":\"456\",\"video_ssrc\":9,\"streams\":[{\"ssrc\":9},{\"ssrc\":21}]}}", NULL, ""};
    t = call();
    assert(run(t, early, NULL) == -1 && told("{\"op\":15,\"d\":{\"any\":100,\"21\":0,\"555\":0,\"560\":0}}") == 1);
    free(t);
    // The line drops and is taken up again: resumed as always, the same session, no second word about pictures.
    static const char *const one[] = {HELLO, SESSION, NULL, CAMERA("123", "true"), CAMERA("123", "true"), NULL, ""};
    t = call();
    assert(run(t, one, NULL) == -1 && told(NOTHING) == 1); // the same list twice: said once
    assert(t->ready);
    static const char *const again[] = {HELLO, "{\"op\":9,\"d\":null}", NULL, NULL, ""};
    assert(run(t, again, NULL) == -1);
    assert(strstr(said[0], "\"op\":7") && !told(NOTHING));
    free(t);
    t = call(); // lost while it was being said: said once the line is back
    fail_want = 1;
    assert(run(t, one, NULL) == -1 && !told(NOTHING));
    assert(run(t, again, NULL) == -1 && told(NOTHING) == 1);
    free(t);

    static const char *const friend[] = {HELLO, SESSION, CAMERA("2", "true"), CAMERA("123", "true"), NULL, NULL, NULL, NULL, NULL,
        CAMERA("123", "false"), NULL, CAMERA("123", "true"), "{\"op\":13,\"d\":{\"user_id\":\"123\"}}", NULL, ""};
    t = call();
    assert(run(t, friend, with_friend) == -1);
    camera_stop(0);

    free(t);
    // Two friends, both opened, then closed one after the other.
    static const char *const pair[] = {HELLO, SESSION, CAMERA("123", "true"), SECOND, NULL, NULL, NULL, NULL, NULL, NULL, ""};
    camera_forget_all();
    t = call();
    assert(run(t, pair, with_two) == -1);
    camera_forget_all();
    camera_tidy();
    free(t);

    // Odd lists: the order changes, a number comes five times, a camera claims the number of a voice, more than there is room for.
    static const char *const strange[] = {HELLO, SESSION, "{\"op\":5,\"d\":{\"user_id\":\"123\",\"ssrc\":9,\"speaking\":1}}", CAMERA("123", "true"), NULL,
        "{\"op\":12,\"d\":{\"user_id\":\"123\",\"video_ssrc\":555,\"streams\":[{\"ssrc\":555},{\"ssrc\":560}]}}", NULL,
        "{\"op\":12,\"d\":{\"user_id\":\"456\",\"video_ssrc\":9,\"streams\":[{\"ssrc\":9},{\"ssrc\":9},{\"ssrc\":9},{\"ssrc\":9},{\"ssrc\":9},{\"ssrc\":20}]}}", NULL, ""};
    t = call();
    assert(run(t, strange, NULL) == -1);
    assert(told(NOTHING) == 1 && told("{\"op\":15,\"d\":{\"any\":100,\"20\":0,\"555\":0,\"560\":0}}") == 1 && !strstr(said[n_said - 1], "\"9\""));
    assert(run(t, again, NULL) == -1 && !told(NOTHING)); // resumed: the engine knows no voice yet, and none is silenced (fake_send looks)
    for (int i = 0; i < n_said; i++)
        assert(!strstr(said[i], "\"op\":15"));
    static const char *const claims[] = {HELLO, "{\"op\":9,\"d\":null}", "{\"op\":12,\"d\":{\"user_id\":\"456\",\"video_ssrc\":9,\"streams\":[{\"ssrc\":9},{\"ssrc\":21}]}}", NULL, ""};
    assert(run(t, claims, NULL) == -1 && told("{\"op\":15,\"d\":{\"any\":100,\"21\":0,\"555\":0,\"560\":0}}") == 1); // claimed again before that voice spoke
    for (int turn = 0; turn < 2; turn++)
        for (int i = 0; i < 2 * PICTURES; i++) {
            char id[12], text[60];
            snprintf(id, sizeof id, "%d", 1000 + i);
            snprintf(text, sizeof text, "{\"video_ssrc\":%d}", 2000 + i);
            cJSON *one_of_many = cJSON_Parse(text);
            on_camera(t, id, one_of_many);
            cJSON_Delete(one_of_many);
        }
    assert(t->n_pictures == PICTURES);
    camera_forget_all();
    free(t);
    t = call();

    // A connection that was replaced has no say any more, and leaving forgets every camera.
    cJSON *d = cJSON_Parse("{\"video_ssrc\":700,\"rtx_ssrc\":701}");
    on_camera(t, "456", d);
    assert(camera_on("456"));
    opens = camera_watch(0, "456", seen);
    pthread_mutex_lock(&lock);
    stop_locked();
    pthread_mutex_unlock(&lock);
    assert(!camera_on("456") && !camera_watched(0, NULL));
    on_camera(t, "456", d);
    assert(!camera_on("456"));
    camera_stop(0);
    cJSON_Delete(d);
    free(t);

    // Numbers as they may come: none, no list, nonsense.
    static const struct { const char *json; uint32_t ssrc; } odd[] = {
        {"{}", 0}, {"{\"video_ssrc\":0}", 0}, {"{\"video_ssrc\":5}", 5}, {"{\"video_ssrc\":-5}", 0}, {"{\"video_ssrc\":4294967296}", 0},
        {"{\"video_ssrc\":\"5\"}", 5}, {"{\"video_ssrc\":\"x\"}", 0}, {"{\"video_ssrc\":5,\"streams\":[]}", 5}, {"{\"video_ssrc\":5,\"streams\":[{\"ssrc\":5,\"active\":false}]}", 0},
        {"{\"streams\":[1,null,{}]}", 0}, {"{\"streams\":{\"ssrc\":3}}", 0}, {"{\"video_ssrc\":4294967295}", 4294967295u}};
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        uint32_t a, b;
        d = cJSON_Parse(odd[i].json);
        assert(d && (voice_video_numbers(d, &a, &b) ? a : 0) == odd[i].ssrc);
        cJSON_Delete(d);
    }
    printf("PASS: a call with and without friends' cameras (%s)\n", opens ? "opened too" : "built without libdave: not opened");
    return 0;
}
