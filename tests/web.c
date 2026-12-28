// SPDX-License-Identifier: AGPL-3.0-or-later
// The control API's request helpers (src/web.c, included for its statics): ids, query
// strings, %-decoding, the image proxy's allowlist, the REST reply wrapper and the core key.
#define health_start web_health_start
#define bc_encoder_pairing_changed web_encoder_pairing_changed
#define bc_encoder_check_again web_encoder_check_again
#define bc_encoder_h265_enable web_encoder_h265_enable
#define bc_encoder_h265_state web_encoder_h265_state
#define health_json web_health_json
#define http_request web_http_request
#define gateway_set_status web_gateway_set_status
#define chat_token web_chat_token
#include <unistd.h>
int web_usleep(useconds_t us);
#define usleep web_usleep
static int status_save_ms = 25000;
#define STATUS_SAVE_MS status_save_ms
#define vau_routes web_routes
#define vau_start_error web_vau_start_error
#define usb_headset_devices web_usb_devices
#define ga_tv_app_ready web_ga_tv_app_ready
#define hs_power web_hs_power
#define remote_auth_restart web_remote_auth_restart
#define link_auth_answer web_link_auth_answer
#define voice_wanted web_voice_wanted
#define bc_state web_bc_state
#define stream_state web_stream_state
#define rp_activate_dummy web_activate_dummy
#define rp_enable_remote_play web_enable_remote_play
#define rp_users web_rp_users
#define rp_used web_rp_used
#define rp_foreground web_rp_foreground
#define rp_pair web_rp_pair
#define rp_unpair web_rp_unpair
#define rp_use web_rp_use
#define rp_pair_state web_rp_pair_state
#define rp_pair_error web_rp_pair_error
#define bc_needs_pairing web_bc_needs_pairing
#define bc_dummy_active web_bc_dummy_active
#define bc_notice web_bc_notice
#define overlay_note_channel web_note_channel
#include "../src/web.c"
#include <mbedtls/base64.h>
#undef health_start
#undef bc_encoder_pairing_changed
#undef bc_encoder_check_again
#undef bc_encoder_h265_enable
#undef bc_encoder_h265_state
#undef health_json
#undef http_request
#undef gateway_set_status
#undef chat_token
#undef usleep
#undef vau_routes
#undef vau_start_error
#undef usb_headset_devices
#undef ga_tv_app_ready
#undef hs_power
#undef remote_auth_restart
#undef voice_wanted
#undef bc_state
#undef stream_state
#undef rp_activate_dummy
#undef rp_enable_remote_play
#undef rp_users
#undef rp_used
#undef rp_foreground
#undef rp_pair
#undef rp_unpair
#undef rp_use
#undef rp_pair_state
#undef rp_pair_error
#undef bc_needs_pairing
#undef bc_dummy_active
#undef bc_notice
#undef overlay_note_channel

#include <assert.h>
#include <signal.h>
#include <sys/stat.h>

// Real rp_pair.c symbols (renamed above only for web.c's calls) for storage tests.
int rp_use(int32_t user);
int32_t rp_used(void);
int rp_unpair(int32_t user);

#ifdef WEB_TEST_LOCAL_CONSOLE_USER
// Deterministic test-local console_user fake used only before src/console_user.c is linked.
static struct {
    int32_t uid;
    char name[64];
} fake_console_users[RP_MAX_USERS];
static int fake_console_user_count;
static int32_t fake_console_fg = -1, fake_console_last_real = -1;
static uint32_t fake_console_gen = 1;

static void console_user_test_reset(void)
{
    fake_console_user_count = 0;
    fake_console_fg = fake_console_last_real = -1;
    fake_console_gen = 1;
}

static void console_user_test_name(int32_t uid, const char *name, int lookup_ok)
{
    (void)lookup_ok;
    for (int i = 0; i < fake_console_user_count; i++) {
        if (fake_console_users[i].uid == uid) {
            snprintf(fake_console_users[i].name, sizeof fake_console_users[i].name, "%s", name ? name : "");
            return;
        }
    }
    if (fake_console_user_count < RP_MAX_USERS) {
        fake_console_users[fake_console_user_count].uid = uid;
        snprintf(fake_console_users[fake_console_user_count].name,
                 sizeof fake_console_users[fake_console_user_count].name, "%s", name ? name : "");
        fake_console_user_count++;
    }
}

static void console_user_test_foreground(int32_t uid)
{
    int32_t prev = console_effective_user();
    fake_console_fg = uid;
    if (uid >= 0 && !console_is_dummy(uid))
        fake_console_last_real = uid;
    if (console_effective_user() != prev)
        fake_console_gen++;
}

int32_t console_foreground_raw(void) { return fake_console_fg; }
void console_user_poll(void) {}

int32_t console_dummy_user(void)
{
    for (int i = 0; i < fake_console_user_count; i++)
        if (strcmp(fake_console_users[i].name, CONSOLE_DUMMY_NAME) == 0)
            return fake_console_users[i].uid;
    return -1;
}

int console_is_dummy(int32_t uid)
{
    int32_t d = console_dummy_user();
    return uid >= 0 && d >= 0 && uid == d;
}

int32_t console_effective_user(void)
{
    if (fake_console_fg < 0)
        return -1;
    return console_is_dummy(fake_console_fg) ? fake_console_last_real : fake_console_fg;
}

uint32_t console_identity_generation(void) { return fake_console_gen; }
#else
#include "console_user_test.h"
#include "tls.h"
#endif

static rp_user web_rp_list[RP_MAX_USERS];
static int web_rp_count;
static int32_t web_rp_use_val = -1, web_rp_fg_val = -1;
static int web_bc_needs_pairing_val, web_bc_dummy_active_val;
static const char *web_bc_notice_val = "";
static const char *web_rp_pair_state_val = "idle", *web_rp_pair_error_val = "";
static int web_pair_calls, web_unpair_calls, web_use_calls, web_pairing_changes;
void web_encoder_pairing_changed(void)
{
    assert(!pthread_mutex_trylock(&setup_lock));
    pthread_mutex_unlock(&setup_lock);
    web_pairing_changes++;
}
static int32_t web_last_pair_user = -1, web_last_unpair_user = -1, web_last_use_user = -1;
static char web_last_pair_pin[32];
static int in_call, activations, enables;
static rp_activate_result setup_result;
static const char *picture = "off", *streaming = "off";
int web_voice_wanted(void) { return in_call; }
const char *web_bc_state(void) { return picture; }
const char *web_stream_state(void) { return streaming; }
rp_activate_result web_activate_dummy(void)
{
    ++activations;
    assert(pthread_mutex_trylock(&setup_lock) != 0); // calls and pairing wait for this
    return setup_result;
}
rp_activate_result web_enable_remote_play(void)
{
    ++enables;
    assert(pthread_mutex_trylock(&setup_lock) != 0);
    assert(rp_status.writing);
    return setup_result;
}

int web_rp_users(rp_user *out, int max)
{
    int n = web_rp_count < max ? web_rp_count : max;
    for (int i = 0; i < n; i++)
        out[i] = web_rp_list[i];
    return n;
}
int32_t web_rp_used(void) { return web_rp_use_val; }
int32_t web_rp_foreground(void) { return web_rp_fg_val; }
int web_rp_pair(int32_t user, const char *pin)
{
    web_pair_calls++;
    web_last_pair_user = user;
    snprintf(web_last_pair_pin, sizeof web_last_pair_pin, "%s", pin ? pin : "");
    return 0;
}
int web_rp_unpair(int32_t user)
{
    web_unpair_calls++;
    web_last_unpair_user = user;
    return 0;
}
int web_rp_use(int32_t user)
{
    web_use_calls++;
    web_last_use_user = user;
    return 0;
}
const char *web_rp_pair_state(void) { return web_rp_pair_state_val; }
const char *web_rp_pair_error(void) { return web_rp_pair_error_val; }
int web_bc_needs_pairing(void) { return web_bc_needs_pairing_val; }
int web_bc_dummy_active(void) { return web_bc_dummy_active_val; }
const char *web_bc_notice(void) { return web_bc_notice_val; }

static int power_calls, power_on;
int web_hs_power(int on)
{
    power_calls++;
    power_on = on;
    return 0;
}

static void bluetooth_power(void)
{
    const char *invalid[] = {"", "{}", "null", "{\"on\":null}", "{\"on\":0}", "{\"on\":\"true\"}", "{\"on\":[]}"};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_bt(sv[0], "/api/bt/power", invalid[i]);
        close(sv[0]); close(sv[1]);
        assert(power_calls == 0);
    }
    for (int on = 0; on < 2; on++) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_bt(sv[0], "/api/bt/power", on ? "{\"on\":true}" : "{\"on\":false}");
        close(sv[0]); close(sv[1]);
        assert(power_calls == on + 1 && power_on == on);
    }
}
static int health_starts, health_snapshots;
void web_health_start(void) { ++health_starts; }
static int h265_enable_calls, h265_enable_value;
static int32_t h265_enable_user;
static const char *h265_state = "";
int web_encoder_h265_enable(int32_t user, int value)
{
    ++h265_enable_calls;
    h265_enable_user = user;
    return value && h265_enable_value;
}
const char *web_encoder_h265_state(void) { return h265_state; }
static int encoder_checks;
void web_encoder_check_again(void) { ++encoder_checks; }
const char *web_vau_start_error(void) { return "Call audio could not start. Restart Dcord."; }
char *web_health_json(const char *voice_error)
{
    assert(voice_error == web_vau_start_error());
    ++health_snapshots;
    return strdup("{\"running\":true,\"finished_ms\":0,\"checks\":[]}");
}

static int qr_restarts;
void web_remote_auth_restart(void) { ++qr_restarts; }

static atomic_int audio_ready_calls;
void web_ga_tv_app_ready(void)
{
    atomic_fetch_add(&audio_ready_calls, 1);
}

http_response http_request(const char *, const char *, const char *, const char *);
static int declining, decline_requests;
static const char *menu_body; // what Discord answers to the menu
static int menu_status, menu_switch;
static char menu_path[160];
static pthread_mutex_t drain_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t drain_cv = PTHREAD_COND_INITIALIZER;
static int drain_arm, drain_entered, drain_release;
static http_response (*status_discord)(const char *method, const char *path, const char *json, const char *token);
http_response web_http_request(const char *method, const char *path, const char *json, const char *token)
{
    if (status_discord) return status_discord(method, path, json, token);
    pthread_mutex_lock(&drain_mu);
    if (drain_arm) {
        drain_entered = 1;
        pthread_cond_broadcast(&drain_cv);
        while (!drain_release)
            pthread_cond_wait(&drain_cv, &drain_mu);
        pthread_mutex_unlock(&drain_mu);
        return (http_response){.status = 204};
    }
    pthread_mutex_unlock(&drain_mu);
    if (menu_body) {
        assert(!strcmp(method, "GET") || strstr(path, "/ack"));
        snprintf(menu_path, sizeof menu_path, "%s", path);
        if (menu_switch) chat_reset();
        menu_switch = 0;
        return (http_response){.status = menu_status, .body = strdup(menu_body)};
    }
    if (!declining) return http_request(method, path, json, token);
    assert(!strcmp(method, "POST"));
    assert(!strcmp(path, "/channels/1165665327712063540/call/stop-ringing"));
    assert(!strcmp(json, "{\"recipients\":[\"123\"]}"));
    decline_requests++;
    return (http_response){.status = 204};
}

static struct { void *p; size_t size; } decline_allocations[32];
static size_t decline_allocated;
static void *decline_malloc(size_t size)
{
    assert(decline_allocated < 32);
    void *p = malloc(size);
    assert(p);
    decline_allocations[decline_allocated].p = p;
    decline_allocations[decline_allocated++].size = size;
    return p;
}
static void decline_free(void *p)
{
    for (size_t i = 0; i < decline_allocated; i++)
        if (decline_allocations[i].p == p) {
            memset(p, 'x', decline_allocations[i].size - 1);
            ((char *)p)[decline_allocations[i].size - 1] = 0;
            return; // Retain poisoned allocations until the handler returns.
        }
    assert(!p);
}
static void decline_call(void)
{
    cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"123\",\"username\":\"Tester\"}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    cJSON_Hooks hooks = {decline_malloc, decline_free};
    cJSON_InitHooks(&hooks);
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    declining = 1;
    api_voice_decline(sv[0], "{\"channel\":\"1165665327712063540\"}");
    declining = 0;
    assert(decline_requests == 1);
    cJSON_InitHooks(NULL);
    for (size_t i = 0; i < decline_allocated; i++) free(decline_allocations[i].p);
    close(sv[0]);
    close(sv[1]);
}

static const char *audio_owner = "app";
static int audio_choice, audio_fallback;
static vau_route_status audio_input = {0, "app", 0};
void web_routes(vau_route_status *speaker, vau_route_status *microphone)
{
    *speaker = (vau_route_status){audio_choice, audio_owner, audio_fallback};
    *microphone = audio_input;
}

static usb_headset_device usb_fixture[] = {
    {.vid = 0x1234, .pid = 0x5678, .name = "Desk mic", .can_record = 1, .eligible = 1, .active = 1, .active_in = 1,
     .reason = "In use"},
    {.vid = 0xffff, .pid = 1, .name = "PS5 headset", .can_play = 1, .can_record = 1,
     .kernel_driver_attached = 1, .reason = "PS5 is using it; taken during calls"},
    {.vid = 2, .pid = 3, .name = "USB DAC", .can_play = 1, .reason = "Replug to use again"},
};
static size_t usb_count;
size_t web_usb_devices(usb_headset_device *out, size_t capacity)
{
    for (size_t i = 0; out && i < capacity && i < usb_count; i++) out[i] = usb_fixture[i];
    return usb_count;
}

static void usb_inventory_json(void)
{
    for (usb_count = 0; usb_count <= 3; usb_count += 3) {
        char *json = voice_json();
        cJSON *o = cJSON_Parse(json);
        free(json);
        assert(o);
        cJSON *devices = cJSON_GetObjectItemCaseSensitive(o, "usb_devices");
        assert(cJSON_IsArray(devices) && cJSON_GetArraySize(devices) == (int)usb_count);
        for (size_t i = 0; i < usb_count; i++) {
            cJSON *d = cJSON_GetArrayItem(devices, (int)i);
            assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "vid")) == usb_fixture[i].vid);
            assert(cJSON_GetNumberValue(cJSON_GetObjectItem(d, "pid")) == usb_fixture[i].pid);
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "name")), usb_fixture[i].name));
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "play")) == usb_fixture[i].can_play);
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "record")) == usb_fixture[i].can_record);
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "ps5")) == usb_fixture[i].kernel_driver_attached);
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "active")) == usb_fixture[i].active);
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "active_out")) == usb_fixture[i].active_out);
            assert(cJSON_IsTrue(cJSON_GetObjectItem(d, "active_in")) == usb_fixture[i].active_in);
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d, "reason")), usb_fixture[i].reason));
        }
        cJSON_Delete(o);
    }
    usb_count = 0;
}

static void h265_prefs_api(void)
{
    char directory[] = "/tmp/web-h265-prefs-XXXXXX";
    assert(mkdtemp(directory));
    prefs_load(directory, 1);
    prefs_set("golive_h265", 0);
    const char *bodies[] = {"{\"golive_h265\":1}", "{\"golive_h265\":1}",
                            "{\"golive_h265\":0,\"user\":1}", "{\"golive_h265\":1,\"bogus\":1}"};
    for (int i = 0; i < 4; ++i) {
        h265_enable_value = i == 1;
        int before = h265_enable_calls;
        int sv[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        struct timeval limit = {.tv_sec = 2};
        assert(!setsockopt(sv[1], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit));
        api_prefs(sv[0], bodies[i]);
        char response[1024]; ssize_t n = read(sv[1], response, sizeof response - 1);
        assert(n > 0); response[n] = 0;
        assert(strstr(response, i == 3 ? "400 Bad Request" : "202 Accepted"));
        assert(h265_enable_calls == before + (i != 3));
        assert(i == 3 || h265_enable_user == (i == 2 ? 1 : -1));
        assert(prefs_get("golive_h265") == (i == 1));
        close(sv[0]); close(sv[1]);
    }
    const char *states[] = {"", "ok", "testing", "refused", "unknown", "stuck", "busy", "unavailable"};
    for (unsigned i = 0; i < sizeof states / sizeof *states; ++i) {
        h265_state = states[i];
        char *body = voice_json(); cJSON *o = cJSON_Parse(body); free(body);
        assert(o);
        cJSON *bc = cJSON_GetObjectItemCaseSensitive(o, "broadcast");
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "encoder_h265")), states[i]));
        cJSON_Delete(o);
    }
    h265_state = "";
    char path[256]; snprintf(path, sizeof path, "%s/prefs-00000001", directory);
    unlink(path); rmdir(directory);
}

static void usb_prefs_api(void)
{
    char directory[] = "/tmp/web-usb-prefs-XXXXXX";
    assert(mkdtemp(directory));
    prefs_load(directory, 1);
    const char *bodies[] = {
        "{\"usb_headset\":2,\"usb_headset_vid\":4660,\"usb_headset_pid\":22136}",
        "{\"usb_headset\":3}", "{\"usb_headset\":1}", "{\"usb_headset\":0}",
        "{\"usb_headset\":4}", "{\"usb_headset_vid\":65536}", "{\"usb_headset_pid\":-1}",
        "{\"usb_headset\":1.5}", "{\"usb_headset_vid\":\"4660\"}"
    };
    for (size_t i = 0; i < sizeof bodies / sizeof *bodies; i++) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_prefs(sv[0], bodies[i]);
        close(sv[0]);
        char reply[2048];
        ssize_t n = read(sv[1], reply, sizeof reply - 1);
        assert(n > 0);
        reply[n] = 0;
        close(sv[1]);
        assert(strstr(reply, i < 4 ? "202 Accepted" : "400 Bad Request"));
    }
    prefs_load(directory, 1);
    assert(prefs_get("usb_headset") == 0 && prefs_get("usb_headset_vid") == 4660 && prefs_get("usb_headset_pid") == 22136);
    // R1-16: api_prefs must validate every field before applying or persisting any.
    {
        int before = prefs_get("call_volume");
        int before_mic = prefs_get("mic_gain");
        const char *bad_multi[] = {
            "{\"call_volume\":8,\"mic_gain\":999}",
            "{\"call_volume\":8,\"unknown_setting\":1}",
            "{\"call_volume\":8,\"mic_gain\":1.5}",
            "{\"call_volume\":8,\"mic_gain\":\"7\"}",
            "{\"call_volume\":8,\"mic_gain\":2147483648}"
        };
        for (size_t i = 0; i < sizeof bad_multi / sizeof *bad_multi; i++) {
            int sv[2];
            assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
            api_prefs(sv[0], bad_multi[i]);
            close(sv[0]);
            char reply[2048];
            ssize_t n = read(sv[1], reply, sizeof reply - 1);
            assert(n > 0);
            reply[n] = 0;
            close(sv[1]);
            assert(strstr(reply, "400 Bad Request"));
            assert(prefs_get("call_volume") == before && prefs_get("mic_gain") == before_mic);
        }
        prefs_load(directory, 1);
        assert(prefs_get("call_volume") == before && prefs_get("mic_gain") == before_mic);
        // A valid multi-field update applies and persists every field atomically.
        {
            int sv[2];
            assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
            api_prefs(sv[0], "{\"call_volume\":8,\"mic_gain\":7}");
            close(sv[0]);
            char reply[2048];
            ssize_t n = read(sv[1], reply, sizeof reply - 1);
            assert(n > 0);
            reply[n] = 0;
            close(sv[1]);
            assert(strstr(reply, "202 Accepted"));
            assert(prefs_get("call_volume") == 8 && prefs_get("mic_gain") == 7);
            prefs_load(directory, 1);
            assert(prefs_get("call_volume") == 8 && prefs_get("mic_gain") == 7);
        }
        // R11-14: unloaded prefs returns 503 without mutating values.
        prefs_load(directory, -1);
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_prefs(sv[0], "{\"call_volume\":9}");
        close(sv[0]);
        char reply[2048];
        ssize_t n = read(sv[1], reply, sizeof reply - 1);
        assert(n > 0);
        reply[n] = 0;
        close(sv[1]);
        assert(strstr(reply, "503 Service Unavailable"));
        assert(prefs_get("call_volume") == before);
        prefs_load(directory, 1);
        assert(prefs_get("call_volume") == 8 && prefs_get("mic_gain") == 7);
    }
    // Inventory survives Off, including the kernel-held device and its explanation.
    usb_inventory_json();
    char path[256];
    snprintf(path, sizeof path, "%s/prefs-00000001", directory);
    assert(unlink(path) == 0 && rmdir(directory) == 0);
}

static void voice_post(const char *key, const char *what, const char *body, const char *status, const char *entry)
{
    int sv[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    char request[512], response[1024];
    int length = snprintf(request, sizeof request,
        "POST /api/voice/%s HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
        "X-Core-Key: %s\r\nContent-Length: %zu\r\n\r\n%s", what, key, strlen(body), body);
    assert(write(sv[1], request, (size_t)length) == length);
    handle(sv[0], 1); close(sv[0]);
    ssize_t n = recv(sv[1], response, sizeof response - 1, MSG_WAITALL); close(sv[1]);
    assert(n > 0); response[n] = 0;
    assert(strstr(response, status) && (!entry || strstr(response, entry)));
}

static void person_post(const char *key, const char *body, const char *status, const char *entry)
{
    voice_post(key, "person", body, status, entry);
}

static void person_api(const char *key)
{
    cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"123\",\"username\":\"Tester\"}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    char directory[] = "/tmp/web-people-XXXXXX", path[256];
    assert(mkdtemp(directory));
    prefs_load(directory, 1);
    const char *bad[] = {
        "{}", "{\"user\":\"2\"}", "{\"user\":2,\"volume\":20}", "{\"user\":\"\",\"volume\":20}",
        "{\"user\":\"123\",\"muted\":true}", "{\"user\":\"0123\",\"volume\":20}",
        "{\"user\":\"2x\",\"volume\":20}", "{\"user\":\"2\",\"other\":1,\"volume\":20}",
        "{\"user\":\"123456789012345678901\",\"volume\":20}", "{\"user\":\"2\\u0000x\",\"volume\":20}",
        "{\"user\":\"2\",\"volume\":-1,\"muted\":true}", "{\"user\":\"2\",\"volume\":201}",
        "{\"user\":\"2\",\"volume\":0.5}", "{\"user\":\"2\",\"volume\":\"5\"}",
        "{\"user\":\"2\",\"muted\":1}", "{\"user\":\"2\",\"muted\":null}",
        "{\"user\":\"2\",\"muted\":true}junk", "{\"user\":\"2\",\"volume\":10,\"volume\":0}"
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        person_post(key, bad[i], "400 Bad Request", NULL);
    voice_post(key, "dismiss", "{}", "202 Accepted", NULL);
    person_post("wrong", "{\"user\":\"2\",\"volume\":20}", "403 Forbidden", NULL);
    person_post(key, "{\"user\":\"2\",\"muted\":true}", "200 OK", "\"volume\":100,\"muted\":true");
    person_post(key, "{\"user\":\"2\",\"volume\":0}", "200 OK", "\"volume\":0,\"muted\":true");
    person_post(key, "{\"user\":\"2\",\"volume\":100,\"muted\":false}", "200 OK", "\"volume\":100,\"muted\":false");
    char *text = voice_json();
    assert(text && strstr(text, "\"people\":{}")); free(text);

    snprintf(path, sizeof path, "%s/people-00000001", directory);
    FILE *f = fopen(path, "w"); assert(f);
    for (int i = 0; i < 257; i++)
        fprintf(f, "10000000000000000%03d 200 0\n", i);
    assert(!fclose(f));
    prefs_load(directory, 1);
    person_post(key, "{\"user\":\"2\",\"volume\":200}", "507 Insufficient Storage", "256");
    person_post(key, "{\"user\":\"10000000000000000255\",\"muted\":true}", "200 OK", "\"volume\":200,\"muted\":true");
    prefs_load(directory, 1);
    text = voice_json();
    cJSON *json = cJSON_Parse(text); free(text);
    cJSON *people = cJSON_GetObjectItemCaseSensitive(json, "people");
    assert(cJSON_IsObject(people) && cJSON_GetArraySize(people) == 256);
    cJSON *last = cJSON_GetObjectItemCaseSensitive(people, "10000000000000000255");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(last, "volume")) == 200);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(last, "muted")));
    assert(!cJSON_GetObjectItemCaseSensitive(people, "10000000000000000256"));
    cJSON_Delete(json);
    person_post(key, "{\"user\":\"10000000000000000000\",\"volume\":100}", "200 OK", NULL);
    person_post(key, "{\"user\":\"2\",\"volume\":200}", "200 OK", "\"volume\":200,\"muted\":false");
    assert(!unlink(path) && !rmdir(directory));
    person_post(key, "{\"user\":\"2\",\"volume\":1}", "503 Service Unavailable", "Could not save");
    assert(voice_people_get("2").volume == 200);
    prefs_load(NULL, -1);
    chat_reset();
}

static void relay_api(const char *key)
{
    cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"123\",\"username\":\"Tester\"}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    char me[32]; assert(chat_me_id(me, sizeof me));
    char directory[] = "/tmp/web-relay-prefs-XXXXXX";
    assert(mkdtemp(directory));
    prefs_load(directory, 1);
    char *text = voice_json(); // between two users: the settings are here, who they belong to is not
    cJSON *json = cJSON_Parse(text); free(text);
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(json, "prefs_loaded")) && !cJSON_HasObjectItem(json, "welcome"));
    cJSON_Delete(json);
    welcome_load(directory, 1, 1, "0.8.4");
    text = voice_json();
    json = cJSON_Parse(text); free(text);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(json, "welcome")), "upgrade") && cJSON_IsTrue(cJSON_GetObjectItem(json, "welcome_check")) &&
           cJSON_GetNumberValue(cJSON_GetObjectItem(json, "welcome_user")) == 1);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "prefs_loaded")));
    cJSON *overlay = cJSON_GetObjectItemCaseSensitive(json, "overlay");
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(overlay, "relay")));
    assert(!cJSON_GetObjectItemCaseSensitive(overlay, "pick"));
    cJSON_Delete(json);
    const char *bodies[] = {"{}", "{\"dir\":\"both\"}", "{\"dir\":\"input\"}", "{\"dir\":\"output\"}"};
    for (int i = 0; i < 6; i++) {
        int sv[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        const char *body = bodies[i < 2 ? 2 : i - 2];
        char request[1024];
        int length = snprintf(request, sizeof request,
            "POST /api/voice/relay_pick HTTP/1.0\r\nHost: localhost\r\n%sX-Core-Key: %s\r\nContent-Length: %zu\r\n\r\n%s",
            i == 0 ? "" : "X-Discord-Native: 1\r\n", i == 1 ? "wrong" : key, strlen(body), body);
        assert(write(sv[1], request, (size_t)length) == length);
        handle(sv[0], 1); close(sv[0]);
        char response[2048]; ssize_t n = read(sv[1], response, sizeof response - 1); close(sv[1]);
        assert(n > 0); response[n] = 0;
        assert(strstr(response, i < 2 ? "403 Forbidden" : i < 4 ? "400 Bad Request" : "202 Accepted"));
    }
    chat_reset();
    text = voice_json(); json = cJSON_Parse(text); free(text);
    overlay = cJSON_GetObjectItemCaseSensitive(json, "overlay");
    cJSON *pick = cJSON_GetObjectItemCaseSensitive(overlay, "pick");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(pick, "seq")) == 2);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pick, "dir")), "output"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pick, "result")), "failed")); // Host reload refuses.
    assert(prefs_get("overlay") == 1 && prefs_get("speaker") == 0 && prefs_get("microphone") == 0);
    cJSON_Delete(json);
    char path[256]; snprintf(path, sizeof path, "%s/prefs-00000001", directory);
    // A failed pick only previews overlay in RAM; the file may never have been written.
    assert((unlink(path) == 0 || errno == ENOENT) && rmdir(directory) == 0);
}

static void effective_owner_json(void)
{
    static const char *const owners[] = {"app", "bluetooth", "usb_headset"};
    for (unsigned i = 0; i < sizeof owners / sizeof owners[0]; ++i) {
        audio_owner = owners[i];
        char *json = voice_json();
        assert(json);
        cJSON *o = cJSON_Parse(json);
        free(json);
        assert(o);
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(o, "controller_available")));
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "controller")), "off"));
        cJSON *owner = cJSON_GetObjectItemCaseSensitive(o, "effective_owner");
        assert(cJSON_IsString(owner) && !strcmp(owner->valuestring, owners[i]));
        cJSON *output = cJSON_GetObjectItemCaseSensitive(o, "output");
        const char *legacy = i == 0 ? "tv" : owners[i];
        assert(cJSON_IsString(output) && !strcmp(output->valuestring, legacy));
        cJSON *speaker = cJSON_GetObjectItemCaseSensitive(o, "speaker");
        cJSON *microphone = cJSON_GetObjectItemCaseSensitive(o, "microphone");
        assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(speaker, "choice")) == 0);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(speaker, "effective")), owners[i]));
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(speaker, "fallback")));
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(microphone, "effective")), "app"));
        cJSON *preferences = cJSON_GetObjectItemCaseSensitive(o, "prefs");
        cJSON *saved = cJSON_GetObjectItemCaseSensitive(preferences, "controller_audio");
        assert(cJSON_IsNumber(saved) && saved->valueint == prefs_get("controller_audio"));
        cJSON_Delete(o);
    }
    audio_owner = "bluetooth";
    audio_choice = 4;
    audio_fallback = 1;
    audio_input = (vau_route_status){3, "bluetooth", 0};
    char *json = voice_json();
    cJSON *o = cJSON_Parse(json);
    free(json);
    assert(o);
    cJSON *speaker = cJSON_GetObjectItemCaseSensitive(o, "speaker");
    cJSON *microphone = cJSON_GetObjectItemCaseSensitive(o, "microphone");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(speaker, "choice")) == 4);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(speaker, "effective")), "bluetooth"));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(speaker, "fallback")));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(microphone, "choice")) == 3);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(microphone, "effective")), "bluetooth"));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(microphone, "fallback")));
    cJSON_Delete(o);
    audio_owner = "app";
    audio_choice = audio_fallback = 0;
    audio_input = (vau_route_status){0, "app", 0};
}

static int remote_reads;
static int web_registry(long key, void *data, int size, int writing)
{
    assert(!writing);
    assert(pthread_mutex_trylock(&rp_status_lock) == 0);
    pthread_mutex_unlock(&rp_status_lock);
    long base = key - ((key - 125829376) / 65536) * 65536;
    if (base == 125829376) {
        assert(size == 4);
        *(int *)data = key == base ? 0x200 : 0;
    } else if (base == 125829632) {
        assert(size == 17);
        strcpy(data, key == base ? CONSOLE_DUMMY_NAME : "");
    } else assert(0);
    return 0;
}

static int web_get_allowed(int32_t uid, void *out)
{
    assert(uid == 0x200);
    assert(pthread_mutex_trylock(&rp_status_lock) == 0);
    pthread_mutex_unlock(&rp_status_lock);
    ++remote_reads;
    *(unsigned char *)out = 1;
    return 0;
}

static int web_set_allowed(int32_t uid, int32_t on)
{
    (void)uid;
    (void)on;
    assert(0);
    return -1;
}

static void remoteplay_dummy_api(void)
{
    rp_activate_test_init(web_registry, NULL, web_get_allowed, web_set_allowed);
    rp_status.next = 0;
    // 1. No dummy user: /api/voice reports exists/activated/paired/in_use all false.
    console_user_test_reset();
    console_user_test_name(0x100, "Player", 1);
    console_user_test_foreground(0x100);
    console_user_poll();
    memset(web_rp_list, 0, sizeof web_rp_list);
    web_rp_list[0] = (rp_user){.id = 0x100, .name = "Player", .has_account = 1, .paired = 0};
    web_rp_count = 1;
    web_rp_fg_val = 0x100;
    web_rp_use_val = -1;
    web_bc_needs_pairing_val = 0;
    web_bc_dummy_active_val = 0;
    web_bc_notice_val = "";
    char *json = voice_json();
    cJSON *o = cJSON_Parse(json);
    free(json);
    assert(o);
    cJSON *bc = cJSON_GetObjectItemCaseSensitive(o, "broadcast");
    cJSON *dummy = cJSON_GetObjectItemCaseSensitive(bc, "dummy");
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "exists")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "activated")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "paired")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "in_use")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "active")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "in_front")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "restart_needed")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dummy, "remote_play")), ""));
    assert(remote_reads == 0);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dummy, "id")), ""));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "notice")), ""));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "backend")), "wireless"));
    cJSON *users = cJSON_GetObjectItemCaseSensitive(bc, "users");
    assert(cJSON_GetArraySize(users) == 1);
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(users, 0), "dummy")));
    cJSON_Delete(o);

    // 2. Dummy exists, not activated and not paired.
    console_user_test_reset();
    console_user_test_name(0x100, "Player", 1);
    console_user_test_name(0x200, CONSOLE_DUMMY_NAME, 1);
    console_user_test_foreground(0x100);
    console_user_poll();
    web_rp_list[1] = (rp_user){.id = 0x200, .name = CONSOLE_DUMMY_NAME, .has_account = 0, .paired = 0};
    web_rp_count = 2;
    rp_status.next = 0; // Expire the snapshot taken before the dummy existed.
    json = voice_json();
    o = cJSON_Parse(json);
    free(json);
    assert(o);
    bc = cJSON_GetObjectItemCaseSensitive(o, "broadcast");
    dummy = cJSON_GetObjectItemCaseSensitive(bc, "dummy");
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "exists")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "activated")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dummy, "remote_play")), "on"));
    assert(remote_reads == 1);
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "paired")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(dummy, "in_use")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dummy, "id")), "00000200"));
    users = cJSON_GetObjectItemCaseSensitive(bc, "users");
    assert(cJSON_GetArraySize(users) == 2);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(users, 1), "dummy")));
    cJSON_Delete(o);

    // 3. Dummy activated, paired, selected and live: notice and all existing fields preserved.
    web_rp_list[1] = (rp_user){.id = 0x200, .name = CONSOLE_DUMMY_NAME, .has_account = 1, .paired = 1,
                               .console = "PS5-LivingRoom", .since = 1700000000};
    web_rp_use_val = 0x200;
    web_rp_fg_val = 0x200;
    web_bc_needs_pairing_val = 1;
    web_bc_dummy_active_val = 1;
    web_bc_notice_val = "Press the PS button on your controller and pick your account.";
    json = voice_json();
    o = cJSON_Parse(json);
    free(json);
    assert(o);
    bc = cJSON_GetObjectItemCaseSensitive(o, "broadcast");
    dummy = cJSON_GetObjectItemCaseSensitive(bc, "dummy");
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "exists")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "activated")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "paired")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "in_use")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "active")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dummy, "in_front")));
    assert(remote_reads == 1);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "use")), "00000200"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "backend")), "remote_play"));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(bc, "paired")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "pair_user")), CONSOLE_DUMMY_NAME));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "pair_console")), "PS5-LivingRoom"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "notice")),
                   "Press the PS button on your controller and pick your account."));
    cJSON_Delete(o);

    // An unreadable switch after activation must replace the cached "on".
    rp_activate_test_init(web_registry, NULL, NULL, web_set_allowed);
    rp_status.next = 0;
    dummy = cJSON_CreateObject();
    remoteplay_status(dummy);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dummy, "remote_play")), ""));
    cJSON_Delete(dummy);

    // 4. Remote Play endpoints forward explicit dummy uid without remapping to real owner.
    web_pair_calls = web_unpair_calls = web_use_calls = web_pairing_changes = 0;
    const struct {
        const char *path;
        const char *body;
    } reqs[] = {
        {"/api/remoteplay/pair", "{\"user\":\"00000200\",\"pin\":\"12345678\"}"},
        {"/api/remoteplay/use", "{\"user\":\"00000200\"}"},
        {"/api/remoteplay/unpair", "{\"user\":\"00000200\"}"},
    };
    for (size_t i = 0; i < sizeof reqs / sizeof *reqs; i++) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_remoteplay(sv[0], reqs[i].path, reqs[i].body);
        assert(web_pairing_changes == web_use_calls); // Pair completes asynchronously.
        close(sv[0]);
        char reply[1024];
        ssize_t n = read(sv[1], reply, sizeof reply - 1);
        close(sv[1]);
        assert(n > 0);
        reply[n] = 0;
        assert(strstr(reply, "202 Accepted"));
    }
    assert(web_pair_calls == 1 && web_last_pair_user == 0x200 && !strcmp(web_last_pair_pin, "12345678"));
    assert(web_use_calls == 1 && web_last_use_user == 0x200);
    assert(web_unpair_calls == 1 && web_last_unpair_user == 0x200);

    // 5. Real rp_pair.c storage: dummy pairing stays under dummy uid, never remapped to real owner.
    char rpdir[] = "/tmp/web-rp-dummy-XXXXXX";
    assert(mkdtemp(rpdir));
    rp_init(rpdir);
    const char dummy_keys[16] = "DUMMY_PAIR_KEYS";
    const char owner_keys[16] = "OWNER_PAIR_KEYS";
    assert(rp_save_pairing(0x200, dummy_keys, sizeof dummy_keys, "PS5-Test", CONSOLE_DUMMY_NAME) == 0);
    char bin_dummy[256], txt_dummy[256], bin_owner[256], use_file[256];
    snprintf(bin_dummy, sizeof bin_dummy, "%s/remoteplay-00000200.bin", rpdir);
    snprintf(txt_dummy, sizeof txt_dummy, "%s/remoteplay-00000200.txt", rpdir);
    snprintf(bin_owner, sizeof bin_owner, "%s/remoteplay-00000100.bin", rpdir);
    snprintf(use_file, sizeof use_file, "%s/remoteplay-use", rpdir);
    struct stat st;
    assert(stat(bin_dummy, &st) == 0 && (st.st_mode & 0777) == 0600 && st.st_size == (off_t)sizeof dummy_keys);
    assert(stat(txt_dummy, &st) == 0);
    assert(stat(bin_owner, &st) != 0); // never remapped to the real owner
    assert(rp_is_paired(0x200) && !rp_is_paired(0x100) && rp_used() == 0x200);
    // Verify remoteplay-use holds the dummy uid and txt records the dummy name.
    FILE *uf = fopen(use_file, "r");
    char buf[128] = "";
    assert(uf && fgets(buf, sizeof buf, uf) && !strcmp(buf, "00000200\n"));
    fclose(uf);
    FILE *tf = fopen(txt_dummy, "r");
    assert(tf && fgets(buf, sizeof buf, tf) && !strcmp(buf, "PS5-Test\n"));
    assert(fgets(buf, sizeof buf, tf) && !strcmp(buf, CONSOLE_DUMMY_NAME "\n"));
    fclose(tf);
    // Pairing a normal user keeps its files separate and does not overwrite dummy remoteplay-use.
    assert(rp_save_pairing(0x100, owner_keys, sizeof owner_keys, "PS5-Test", "Player") == 0);
    assert(stat(bin_owner, &st) == 0 && rp_is_paired(0x100) && rp_used() == 0x200);
    assert(rp_use(0x100) == 0 && rp_used() == 0x100);
    assert(rp_use(0x200) == 0 && rp_used() == 0x200);
    // Selection failure is reported, but pairing keys remain available for retry.
    assert(remove(use_file) == 0 && mkdir(use_file, 0700) == 0);
    assert(rp_save_pairing(0x200, dummy_keys, sizeof dummy_keys, "PS5-Test", CONSOLE_DUMMY_NAME) == -1);
    assert(rp_is_paired(0x200));
    assert(rmdir(use_file) == 0 && rp_use(0x200) == 0);
    // Zero-account error text distinguishes dummy (offline activation + reboot) from normal user.
    assert(console_dummy_user() == 0x200);
    assert(console_is_dummy(0x200) && !console_is_dummy(0x100));
    assert(strstr(rp_zero_account_error(0x100), "PSN account id"));
    assert(strstr(rp_zero_account_error(0x200), "offline activation") &&
           strstr(rp_zero_account_error(0x200), "reboot"));
    assert(rp_unpair(0x200) == 0 && !rp_is_paired(0x200) && stat(bin_dummy, &st) != 0 && stat(use_file, &st) != 0);
    assert(rp_unpair(0x100) == 0 && !rp_is_paired(0x100));
    rp_init("");
    assert(rmdir(rpdir) == 0);

    // Reset identity and web fakes so later tests see clean defaults.
    rp_activate_test_init(NULL, NULL, NULL, NULL);
    rp_status.next = 0;
    console_user_test_reset();
    web_rp_count = 0;
    web_rp_use_val = web_rp_fg_val = -1;
    web_bc_needs_pairing_val = web_bc_dummy_active_val = 0;
    web_bc_notice_val = "";
}

// main.c's, which this test does not link.
static pthread_mutex_t signout_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t signout_cv = PTHREAD_COND_INITIALIZER;
static int signout_arm, signout_entered, signout_release, signout_rc = -1;
int core_sign_out(unsigned session)
{
    (void)session;
    pthread_mutex_lock(&signout_mu);
    int rc = signout_rc;
    if (signout_arm) {
        signout_entered = 1;
        pthread_cond_broadcast(&signout_cv);
        while (!signout_release)
            pthread_cond_wait(&signout_cv, &signout_mu);
        rc = signout_rc;
    }
    pthread_mutex_unlock(&signout_mu);
    return rc;
}
static atomic_int quit_calls;
static atomic_int last_forget_token = -1;
void core_quit(int forget_token)
{
    assert(atomic_load(&quitting) == QUIT_ACTIVE); // published before teardown begins
    atomic_store(&last_forget_token, forget_token);
    atomic_fetch_add(&quit_calls, 1);
}
void core_end_calls(void)
{
}
void app_alert(const char *context, const char *text, const char *icon, int urgent)
{
    (void)context, (void)text, (void)icon, (void)urgent;
}

static int allowed(const char *url)
{
    char host[128];
    return image_target(url, host) != NULL;
}

// What reply_rest sends for a Discord reply, read back from a socket pair.
static void rest_reply(int status, const char *body, char *out, size_t cap)
{
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    http_response r = {.status = status, .body = body ? strdup(body) : NULL, .body_len = body ? strlen(body) : 0};
    reply_rest(sv[0], r);
    close(sv[0]);
    size_t n = 0;
    for (ssize_t got; n + 1 < cap && (got = read(sv[1], out + n, cap - n - 1)) > 0;)
        n += (size_t)got;
    out[n] = 0;
    close(sv[1]);
}

// Run in both normal and CORE_LAN builds. No real health worker can be launched.
static void health_api(const char *key)
{
    for (int post = 0; post <= 1; ++post) {
        for (int variant = 0; variant < 8; ++variant) {
            // Local without headers; remote without/with valid credentials;
            // local bad Host without/with credentials; local keyed; local no Host;
            // local with the native header but no key.
            int local = variant != 1 && variant != 2;
            int keyed = variant == 2 || variant == 4 || variant == 5;
            // A POST also needs the native header, which only the keyed variants and 7 send.
            int allowed = local && variant != 3 && variant != 4 && (!post || keyed || variant == 7);
            int sv[2];
            assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
            char request[512], credentials[256] = "", response[1024];
            if (keyed) snprintf(credentials, sizeof credentials,
                "X-Discord-Native: 1\r\nX-Core-Key: %s\r\n", key);
            else if (variant == 7) snprintf(credentials, sizeof credentials, "X-Discord-Native: 1\r\n");
            int n = snprintf(request, sizeof request,
                "%s /api/health HTTP/1.0\r\n%s%sContent-Length: 0\r\n\r\n",
                post ? "POST" : "GET",
                variant == 6 ? "" : variant == 3 || variant == 4 ? "Host: attacker.invalid\r\n" :
                "Host: localhost\r\n", credentials);
            assert(write(sv[1], request, (size_t)n) == n);
            int starts = health_starts, snapshots = health_snapshots, checks = encoder_checks;
            handle(sv[0], local);
            close(sv[0]);
            ssize_t got = read(sv[1], response, sizeof response - 1);
            assert(got > 0);
            response[got] = 0;
            close(sv[1]);
            assert(strstr(response, allowed ? "200 OK" : "403 Forbidden"));
            if (variant == 3 || variant == 4) assert(strstr(response, "\r\n\r\nhost"));
            assert(health_starts == starts + (allowed && post));
            assert(encoder_checks == checks + (allowed && post && keyed));
            assert(health_snapshots == snapshots + allowed);
        }
    }
}

static void rp_setup_api(const char *key, int enable)
{
    enum { NO_KEY, NO_NATIVE, LAN, GET_ONLY, CALL, STARTING, LIVE, PAIRING, SUCCESS, ALREADY, FAILED };
    const char *expected[] = {"403 Forbidden", "403 Forbidden", "403 Forbidden", "404 Not Found",
                              "Leave the call", "Stop Go Live", "Stop Go Live", "Wait for pairing",
                              "202 Accepted", enable ? "409 Conflict" : "202 Accepted", "409 Conflict"};
    for (int i = 0; i <= FAILED; ++i) {
        in_call = i == CALL;
        picture = i == STARTING ? "starting" : "off";
        streaming = i == LIVE ? "live" : "off";
        web_rp_pair_state_val = i == PAIRING ? "pairing" : "idle";
        setup_result = i == FAILED ? RP_ACT_NOT_READY : i == ALREADY ? RP_ACT_ALREADY : RP_ACT_OK;
        activations = enables = 0;
        unsigned generation = rp_status.generation;
        rp_status.restart = 0;
        rp_status.remote = !(enable && i == SUCCESS);
        rp_status.next = INT64_MAX;
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        char request[512], response[512];
        int n = snprintf(request, sizeof request,
                         "%s /api/remoteplay/%s HTTP/1.0\r\nHost: localhost\r\n%s"
                         "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n",
                         i == GET_ONLY ? "GET" : "POST", enable ? "enable" : "activate",
                         i == NO_NATIVE ? "" : "X-Discord-Native: 1\r\n", i == NO_KEY ? "" : key);
        assert(write(sv[1], request, (size_t)n) == n);
        handle(sv[0], i != LAN);
        close(sv[0]);
        ssize_t got = read(sv[1], response, sizeof response - 1);
        close(sv[1]);
        assert(got > 0);
        response[got] = 0;
        assert(strstr(response, expected[i]));
        if (enable && i > SUCCESS) assert(strstr(response, "couldn't turn on Remote Play"));
        assert(activations == (!enable && i >= SUCCESS) && enables == (enable && i >= SUCCESS));
        assert(!rp_status.writing && rp_status.generation == generation + (i >= SUCCESS));
        assert(rp_status.next == (i >= SUCCESS ? 0 : INT64_MAX));
        assert(rp_status.restart == (!enable && (i == SUCCESS || i == ALREADY)));
        assert(rp_status.remote == (i < SUCCESS || (enable && i == SUCCESS) ? 1 : -1));
    }
}

static void qr_restart_auth(const char *key)
{
    for (int variant = 0; variant < 5; ++variant) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        char request[512], response[512];
        int n = snprintf(request, sizeof request,
                         "%s /api/qr-restart HTTP/1.0\r\nHost: localhost\r\n%s"
                         "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n",
                         variant == 4 ? "GET" : "POST",
                         variant == 1 ? "" : "X-Discord-Native: 1\r\n",
                         variant == 2 ? "wrong" : key);
        assert(write(sv[1], request, (size_t)n) == n);
        handle(sv[0], variant != 3);
        close(sv[0]);
        ssize_t got = read(sv[1], response, sizeof response - 1);
        assert(got > 0);
        response[got] = 0;
        close(sv[1]);
        assert(qr_restarts == 1);
        assert(strstr(response, variant == 0 ? "202 Accepted" : variant == 4 ? "404" : "403"));
    }
}

static atomic_int link_stop_now;
static int link_stop(void) { return link_stop_now; }
static void *link_attempt(void *arg)
{
    char token[64];
    assert(link_auth_login(token, sizeof token, 77, link_stop, 0) == -1);
    return arg;
}

static void ask_core(const char *key, const char *path, const char *want)
{
    int sv[2];
    char request[512], response[512];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    int n = snprintf(request, sizeof request,
                     "POST %s HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                     "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n", path, key);
    assert(write(sv[1], request, (size_t)n) == n);
    handle(sv[0], 1);
    close(sv[0]);
    ssize_t got = read(sv[1], response, sizeof response - 1);
    assert(got > 0);
    response[got] = 0;
    close(sv[1]);
    assert(strstr(response, want));
}

static int state_has(const char *text, int tries) // tries: 10 ms each
{
    for (;; usleep(10000)) {
        char *state = status_json(1, NULL);
        const int has = strstr(state, text) != NULL;
        free(state);
        if (has || --tries <= 0)
            return has;
    }
}

// A browser opens only while the core waits for its answer. Here none does, and the note tells that it was asked for.
static void link_browser_api(const char *key)
{
    static const char tried[] = "Could not open Discord";
    pthread_t t;
    assert(tls_global_init() == 0); // as main() does before any sign-in
    ask_core(key, "/api/link-browser", "409");
    assert(pthread_create(&t, NULL, link_attempt, NULL) == 0);
    assert(state_has("\"state\":\"link\"", 500));
    ask_core(key, "/api/link-browser", "202");
    assert(state_has(tried, 200));
    link_stop_now = 1;
    assert(pthread_join(t, NULL) == 0);
    ask_core(key, "/api/link-browser", "409");
    status_note(NULL);
}

static int answered = -1, answer_wanted;
int web_link_auth_answer(int keep)
{
    answered = keep;
    return answer_wanted ? 0 : -1;
}

static void account_answer_api(const char *key)
{
    const int32_t was = console_effective_user();
    console_user_test_foreground(77);
    for (int i = 0; i < 4; i++) {
        answer_wanted = i < 2;
        answered = -1;
        ask_core(key, i % 2 ? "/api/login-other" : "/api/login-keep", i < 2 ? "202" : "409");
        assert(answered == !(i % 2));
    }
    answer_wanted = 1; // nobody known on screen: no yes, but a no
    answered = -1;
    console_user_test_foreground(-1);
    ask_core(key, "/api/login-keep", "409");
    assert(answered == -1);
    ask_core(key, "/api/login-other", "202");
    assert(answered == 0);
    console_user_test_foreground(was);
}

static void quitting_api(const char *key)
{
    const char *targets[] = {"/api/quit", "/api/state", "/api/chat", "/api/voice",
                             "/api/events?wait=20", "/api/reconnect", "/api/link-login", "/api/qr-login", "/api/link-browser",
                             "/api/login-keep", "/api/login-other",
                             "/api/prefs", "/api/quit"};
    int preference = prefs_get("speaker");
    for (size_t i = 0; i < sizeof targets / sizeof *targets; ++i) {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        char request[1024], response[2048];
        int n = snprintf(request, sizeof request,
                         "%s %s HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                         "X-Core-Key: %s\r\nContent-Length: 13\r\n\r\n{\"speaker\":4}",
                         i == 0 || i >= 5 ? "POST" : "GET", targets[i], key);
        assert(write(sv[1], request, (size_t)n) == n);
        handle(sv[0], 1);
        if (i != 0) // /api/quit closes its acknowledgement before core_quit
            close(sv[0]);
        size_t used = 0;
        for (ssize_t got; (got = read(sv[1], response + used, sizeof response - used - 1)) > 0;)
            used += (size_t)got;
        response[used] = 0;
        close(sv[1]);
        if (i == 0)
            assert(strstr(response, "200 OK") && strstr(response, "{\"ok\":true}"));
        else
            assert(strstr(response, "503 Service Unavailable") &&
                   strstr(response, "Content-Length: 17\r\n") &&
                   strstr(response, "\r\n\r\n{\"quitting\":true}"));
        assert(quit_calls == 1 && prefs_get("speaker") == preference);
    }
    // A request dispatched before quit cannot send a late normal response.
    char response[512];
    rest_reply(200, "{\"state\":\"ready\"}", response, sizeof response);
    assert(strstr(response, "503 Service Unavailable") && strstr(response, "{\"quitting\":true}"));
    assert(!strstr(response, "ready"));
}

struct quit_racer {
    int fd, forget_token, won;
    pthread_barrier_t *gate;
};

static void *race_quit(void *arg)
{
    struct quit_racer *racer = arg;
    pthread_barrier_wait(racer->gate);
    // These requests already passed handle's initial quitting check. Exercise
    // the same ownership gate used by both /api/quit and /api/signout.
    racer->won = acknowledge_quit(racer->fd);
    if (racer->won)
        core_quit(racer->forget_token);
    return NULL;
}

static void concurrent_quit(void)
{
    enum { COUNT = 3 }; // quit, sign-out, second quit
    pthread_barrier_t gate;
    pthread_t threads[COUNT];
    struct quit_racer racers[COUNT];
    int sockets[COUNT][2];
    assert(pthread_barrier_init(&gate, NULL, COUNT) == 0);
    for (int i = 0; i < COUNT; ++i) {
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets[i]) == 0);
        racers[i] = (struct quit_racer){sockets[i][0], i == 1, 0, &gate};
        assert(pthread_create(&threads[i], NULL, race_quit, &racers[i]) == 0);
    }
    int winners = 0;
    for (int i = 0; i < COUNT; ++i) {
        assert(pthread_join(threads[i], NULL) == 0);
        winners += racers[i].won;
        close(sockets[i][0]);
        char response[512];
        size_t used = 0;
        for (ssize_t got; used + 1 < sizeof response &&
             (got = read(sockets[i][1], response + used, sizeof response - used - 1)) > 0;)
            used += (size_t)got;
        response[used] = 0;
        close(sockets[i][1]);
        if (racers[i].won)
            assert(strstr(response, "200 OK") && strstr(response, "{\"ok\":true}"));
        else
            assert(strstr(response, "503 Service Unavailable") && strstr(response, "{\"quitting\":true}"));
    }
    assert(winners == 1 && atomic_load(&quit_calls) == 1);
    assert(!web_begin_quit()); // the teardown owner cannot be claimed again
    assert(pthread_barrier_destroy(&gate) == 0);
    // Isolate the next fixture; a real core never resets quitting.
    atomic_store(&quit_calls, 0);
    atomic_store(&quitting, 0);
}

// R1-5: GET /api/state?audio_ready=1 must require loopback + native header + valid core key.
static void audio_ready_auth(const char *key)
{
    struct {
        int local, native, keyed, expect;
    } cases[] = {
        {1, 0, 0, 0},
        {1, 1, 0, 0},
        {1, 0, 1, 0},
        {0, 1, 1, 0},
        {1, 1, 1, 1},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        atomic_store(&audio_ready_calls, 0);
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        char req[512];
        int n = cases[i].keyed
            ? snprintf(req, sizeof req,
                       "GET /api/state?audio_ready=1 HTTP/1.0\r\nHost: localhost\r\n%sX-Core-Key: %s\r\n\r\n",
                       cases[i].native ? "X-Discord-Native: 1\r\n" : "", key)
            : snprintf(req, sizeof req,
                       "GET /api/state?audio_ready=1 HTTP/1.0\r\nHost: localhost\r\n%s\r\n",
                       cases[i].native ? "X-Discord-Native: 1\r\n" : "");
        assert(write(sv[1], req, (size_t)n) == n);
        handle(sv[0], cases[i].local);
        close(sv[0]);
        char resp[2048];
        ssize_t got = read(sv[1], resp, sizeof resp - 1);
        close(sv[1]);
        assert(got > 0);
        resp[got] = 0;
        assert(strstr(resp, "200 OK"));
        assert(atomic_load(&audio_ready_calls) == cases[i].expect);
    }
}

struct trickle_arg {
    int fd;
    atomic_int stop;
};

static void *trickle_sender(void *arg)
{
    struct trickle_arg *t = arg;
    const char *msg = "GET /api/state HTTP/1.0\r\nHost: localhost\r\n";
    for (size_t i = 0; msg[i] && !atomic_load(&t->stop); i++) {
        if (write(t->fd, msg + i, 1) <= 0)
            break;
        usleep(30000);
    }
    return NULL;
}

// R12-1: overall request deadline bounds slow trickle; early auth rejects before body;
// oversized Content-Length is rejected with 413.
static void request_deadline_and_bounds(const char *key)
{
    int saved_timeout = web_read_timeout_ms;
    web_read_timeout_ms = 120;
    {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        struct trickle_arg ta = {.fd = sv[1], .stop = 0};
        pthread_t th;
        assert(pthread_create(&th, NULL, trickle_sender, &ta) == 0);
        int64_t began = web_mono_ms();
        handle(sv[0], 1);
        int64_t elapsed = web_mono_ms() - began;
        atomic_store(&ta.stop, 1);
        close(sv[0]);
        assert(pthread_join(th, NULL) == 0);
        close(sv[1]);
        assert(elapsed >= 100 && elapsed < 800);
    }
    web_read_timeout_ms = 2000;
    // Unauthenticated headers with missing body must fail immediately with 403.
    {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        const char *hdr = "POST /api/send HTTP/1.0\r\nHost: localhost\r\nContent-Length: 100\r\n\r\n";
        assert(write(sv[1], hdr, strlen(hdr)) == (ssize_t)strlen(hdr));
        int64_t began = web_mono_ms();
        handle(sv[0], 1);
        int64_t elapsed = web_mono_ms() - began;
        close(sv[0]);
        char resp[512];
        ssize_t n = read(sv[1], resp, sizeof resp - 1);
        close(sv[1]);
        assert(n > 0 && elapsed < 500);
        resp[n] = 0;
        assert(strstr(resp, "403 Forbidden"));
    }
    // Oversized Content-Length must be rejected with 413 before routing.
    {
        int sv[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        char req[512];
        int n = snprintf(req, sizeof req,
                         "POST /api/send HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                         "X-Core-Key: %s\r\nContent-Length: 20000\r\n\r\n", key);
        assert(write(sv[1], req, (size_t)n) == n);
        handle(sv[0], 1);
        close(sv[0]);
        char resp[512];
        ssize_t got = read(sv[1], resp, sizeof resp - 1);
        close(sv[1]);
        assert(got > 0);
        resp[got] = 0;
        assert(strstr(resp, "413 Payload Too Large"));
    }
    web_read_timeout_ms = saved_timeout;
}

struct handle_job {
    int fd;
    int local;
};

static void *run_handle_job(void *arg)
{
    struct handle_job *j = arg;
    handle(j->fd, j->local);
    return NULL;
}

// R1-7: quit drains in-flight request handlers before core_quit; signout claims
// teardown ownership before calling core_sign_out and releases it on 502 failure.
static void quit_drain_and_signout(const char *key)
{
    cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"123\",\"username\":\"Tester\"}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    chat_set_token("test-token");

    // 1. In-flight drain: quit waits until an already-entered handler finishes.
    {
        int sv_req[2], sv_quit[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_req) == 0);
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_quit) == 0);
        char r1[512], r2[512];
        int n1 = snprintf(r1, sizeof r1,
                          "POST /api/voice/decline HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                          "X-Core-Key: %s\r\nContent-Length: 33\r\n\r\n{\"channel\":\"1165665327712063540\"}", key);
        int n2 = snprintf(r2, sizeof r2,
                          "POST /api/quit HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                          "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n", key);
        assert(write(sv_req[1], r1, (size_t)n1) == n1);
        assert(write(sv_quit[1], r2, (size_t)n2) == n2);
        pthread_mutex_lock(&drain_mu);
        drain_arm = 1;
        drain_entered = 0;
        drain_release = 0;
        pthread_mutex_unlock(&drain_mu);
        struct handle_job j1 = {sv_req[0], 1}, j2 = {sv_quit[0], 1};
        pthread_t t1, t2;
        assert(pthread_create(&t1, NULL, run_handle_job, &j1) == 0);
        pthread_mutex_lock(&drain_mu);
        while (!drain_entered)
            pthread_cond_wait(&drain_cv, &drain_mu);
        pthread_mutex_unlock(&drain_mu);
        assert(pthread_create(&t2, NULL, run_handle_job, &j2) == 0);
        // Wait for /api/quit to send 200 OK; core_quit must still be waiting on t1.
        char qresp[512];
        ssize_t qn = read(sv_quit[1], qresp, sizeof qresp - 1);
        assert(qn > 0);
        qresp[qn] = 0;
        assert(strstr(qresp, "200 OK"));
        usleep(50000);
        assert(atomic_load(&quit_calls) == 0);
        pthread_mutex_lock(&drain_mu);
        drain_release = 1;
        drain_arm = 0;
        pthread_cond_broadcast(&drain_cv);
        pthread_mutex_unlock(&drain_mu);
        assert(pthread_join(t1, NULL) == 0);
        assert(pthread_join(t2, NULL) == 0);
        assert(atomic_load(&quit_calls) == 1 && atomic_load(&last_forget_token) == 0);
        close(sv_req[0]);
        close(sv_req[1]);
        close(sv_quit[1]);
        atomic_store(&quit_calls, 0);
        atomic_store(&quitting, 0);
    }

    // Same gate used when control_loop loses its listening port during sign-out.
    assert(web_begin_signout());
    assert(!web_begin_quit());
    assert(web_finish_signout(0) && atomic_load(&quitting) == QUIT_ACTIVE);
    atomic_store(&quitting, QUIT_NONE);
    assert(web_begin_signout());
    assert(!web_finish_signout(0) && atomic_load(&quitting) == QUIT_NONE);

    // 2. Signout retains teardown ownership; a concurrent quit survives logout failure.
    for (int succeed = 0; succeed <= 1; succeed++) {
        int sv_so[2], sv_q[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_so) == 0);
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_q) == 0);
        char r_so[512], r_q[512];
        int n_so = snprintf(r_so, sizeof r_so,
                            "POST /api/signout HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                            "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n", key);
        int n_q = snprintf(r_q, sizeof r_q,
                           "POST /api/quit HTTP/1.0\r\nHost: localhost\r\nX-Discord-Native: 1\r\n"
                           "X-Core-Key: %s\r\nContent-Length: 0\r\n\r\n", key);
        assert(write(sv_so[1], r_so, (size_t)n_so) == n_so);
        assert(write(sv_q[1], r_q, (size_t)n_q) == n_q);
        pthread_mutex_lock(&signout_mu);
        signout_arm = 1;
        signout_entered = 0;
        signout_release = 0;
        signout_rc = succeed ? 0 : -1;
        pthread_mutex_unlock(&signout_mu);
        struct handle_job j_so = {sv_so[0], 1};
        pthread_t t_so;
        assert(pthread_create(&t_so, NULL, run_handle_job, &j_so) == 0);
        pthread_mutex_lock(&signout_mu);
        while (!signout_entered)
            pthread_cond_wait(&signout_cv, &signout_mu);
        pthread_mutex_unlock(&signout_mu);
        // Concurrent /api/quit during core_sign_out must fail with 503 and not run core_quit(0).
        handle(sv_q[0], 1);
        close(sv_q[0]);
        char qresp[512];
        ssize_t qn = read(sv_q[1], qresp, sizeof qresp - 1);
        close(sv_q[1]);
        assert(qn > 0);
        qresp[qn] = 0;
        assert(strstr(qresp, "503 Service Unavailable") && atomic_load(&quit_calls) == 0);
        pthread_mutex_lock(&signout_mu);
        signout_release = 1;
        signout_arm = 0;
        pthread_cond_broadcast(&signout_cv);
        pthread_mutex_unlock(&signout_mu);
        assert(pthread_join(t_so, NULL) == 0);
        char sresp[512];
        ssize_t sn = read(sv_so[1], sresp, sizeof sresp - 1);
        close(sv_so[1]);
        assert(sn > 0);
        sresp[sn] = 0;
        if (!succeed) {
            assert(strstr(sresp, "503 Service Unavailable") && atomic_load(&quit_calls) == 1);
            assert(atomic_load(&quitting) == QUIT_ACTIVE && atomic_load(&last_forget_token) == 0);
            atomic_store(&quit_calls, 0);
            atomic_store(&quitting, 0);
        } else {
            assert(strstr(sresp, "200 OK") && atomic_load(&quit_calls) == 1 && atomic_load(&last_forget_token) == 1);
            atomic_store(&quit_calls, 0);
            atomic_store(&quitting, 0);
        }
    }
    chat_set_token("");
    chat_reset();
}

// The Control Center menu: rooms, call and prefs in one answer, and no sign of an open app.
static cJSON *menu_get(const char *key, const char *query, const char *header)
{
    int sv[2];
    static char response[16384];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    int n = snprintf(response, sizeof response,
                     "GET /api/menu%s HTTP/1.0\r\nhost: localhost\r\nx-discord-native: 1\r\nx-core-key: %s\r\n%s\r\n", // as the console sends it
                     query, key, header);
    assert(write(sv[1], response, (size_t)n) == n);
    handle(sv[0], 1);
    close(sv[0]);
    size_t used = 0;
    for (ssize_t got; (got = read(sv[1], response + used, sizeof response - used - 1)) > 0;)
        used += (size_t)got;
    response[used] = 0;
    close(sv[1]);
    char *body = strstr(response, "\r\n\r\n");
    cJSON *o = strstr(response, "200 OK") && body ? cJSON_Parse(body + 4) : NULL;
    assert(o);
    return o;
}

// The list both menus are drawn from. A slot is part of the core's line to the overlay: these
// stay as they are, new settings follow at the end.
static void settings_model(void)
{
    static const char *const slots[] = {
        "golive_quality", "mic_gain", "call_volume", "overlay_glance", "overlay_pos", "overlay_hold", "notify_dm",
        "notify_server", "notify_system", "quiet_hours", "bt_handsfree", "overlay_pill_corner", "overlay_card_corner",
        "headset_volume", "overlay_open", "overlay_combo", "overlay_card_style", "overlay_card_opacity",
        "golive_bitrate", "voice_chat_audio", "theme", "overlay_menu"};
    assert(SETTINGS_SLOTS >= sizeof slots / sizeof *slots);
    size_t line = 0;
    int panel = 0;
    for (int i = 0; i < SETTINGS_COUNT; i++) {
        const struct setting_def *d = kSettingDefs + i;
        if (d->where & SETTING_BOTH) // a row somewhere: it has help
            assert(setting_help_text(d->key));
        panel += (d->where & SETTING_PANEL) != 0;
        if (d->type == SETTING_SPECIAL)
            continue;
        assert(d->slot >= 0 && d->slot < SETTINGS_SLOTS);
        if (d->slot < (int)(sizeof slots / sizeof *slots))
            assert(strcmp(slots[d->slot], d->key) == 0);
        assert(prefs_valid(d->key, d->min) && prefs_valid(d->key, d->max) && !prefs_valid(d->key, d->max + 1));
        assert(d->def >= d->min && d->def <= d->max);
        line += (size_t)snprintf(NULL, 0, "%d.", d->max);
    }
    assert(line <= 80); // overlay_line's room for them; raise it, settings[] and the overlay's values[] together
    cJSON *o = menu_settings_json(), *g, *r;
    cJSON_ArrayForEach(g, o) cJSON_ArrayForEach(r, cJSON_GetObjectItem(g, "rows"))
    {
        panel--;
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(r, "type"));
        assert(!strcmp(type, "toggle") || !strcmp(type, "choice") || !strcmp(type, "slider") || !strcmp(type, "device"));
        if (!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(r, "key")), "overlay_hold"))
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(r, "labels"), 12)), "1.5 s"));
        if (!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(r, "key")), "mic_gain"))
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(r, "labels"), 5)), "100%"));
    }
    assert(panel == 0); // every row meant for the Control Center is sent
    for (size_t i = 0; i < sizeof kMenuWords / sizeof *kMenuWords; i++) { // its words in each language
        cJSON *words = cJSON_Parse(kMenuWords[i]);
        assert(words && cJSON_GetArraySize(words) > 150 && cJSON_GetArraySize(cJSON_GetObjectItem(words, "{0} server")) >= 2);
        assert(cJSON_IsString(cJSON_GetObjectItem(words, "Rooms")));
        cJSON_Delete(words);
    }
    {   // The menu's own tests run on this list. After a change: SETTINGS_JSON=1 prints the new one.
        FILE *f = fopen("control-center/tests/settings.json", "rb");
        static char text[32768];
        assert(f);
        text[fread(text, 1, sizeof text - 1, f)] = 0;
        fclose(f);
        cJSON *sample = cJSON_Parse(text);
        assert(sample && (getenv("SETTINGS_JSON") || cJSON_Compare(sample, o, 1)));
        cJSON_Delete(sample);
    }
    if (getenv("SETTINGS_JSON")) { // prints the sample for control-center/tests
        char *s = cJSON_PrintUnformatted(o);
        puts(s);
        free(s);
    }
    cJSON_Delete(o);
}

static const char *text_of(cJSON *o, const char *key) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, key)); }

static int menu_status; // of the last menu_reply
static cJSON *menu_reply(void (*api)(int, const char *), const char *query)
{
    int sv[2];
    char *response = malloc(1 << 16);
    size_t n = 0;
    assert(response && socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    api(sv[0], query);
    shutdown(sv[0], SHUT_WR);
    for (ssize_t got; (got = read(sv[1], response + n, (1 << 16) - 1 - n)) > 0;) n += (size_t)got;
    response[n] = 0;
    close(sv[0]);
    close(sv[1]);
    char *body = strstr(response, "\r\n\r\n");
    cJSON *o = body ? cJSON_Parse(body + 4) : NULL;
    menu_status = strncmp(response, "HTTP/1.1 ", 9) == 0 ? atoi(response + 9) : 0;
    free(response);
    return o;
}

static cJSON *menu_messages(const char *query) { return menu_reply(api_menu_messages, query); }

static char noted[32];
void web_note_channel(const char *channel_id) { snprintf(noted, sizeof noted, "%s", channel_id); }

// The overlay's chat follows what is opened in the app, not what the app loads ahead.
static void overlay_follows(void)
{
    menu_body = "[]"; // Discord's answer: nothing here goes out to the network
    cJSON_Delete(menu_reply(api_messages, "channel=20"));
    assert(!strcmp(noted, "20"));
    cJSON_Delete(menu_reply(api_messages, "channel=21&prefetch=1"));
    assert(!strcmp(noted, "20"));
    menu_body = NULL;
}

// Text as pictures: what is asked for reaches the drawing, in order, and nothing out of range does.
static void menu_text(void)
{
    char me[32] = "", ask[1024];
    chat_me_id(me, sizeof me);
    snprintf(ask, sizeof ask, "{\"me\":\"%s\",%s", me, "\"texts\":[{\"text\":\"abc\",\"size\":24,\"bold\":true,\"color\":16711935,\"width\":300,\"lines\":2},"
        "{\"text\":\"\",\"size\":24,\"color\":0,\"width\":300,\"lines\":2},{\"text\":\"a\",\"size\":24,\"color\":0,\"width\":300,\"lines\":21},"
        "{\"text\":\"a\",\"size\":41,\"color\":0,\"width\":300,\"lines\":1},{\"text\":\"a\",\"size\":24,\"color\":0,\"width\":4294967596,\"lines\":1},"
        "{\"size\":24},7,{\"text\":\"last\",\"size\":10,\"color\":0,\"width\":10,\"lines\":1}]}");
    cJSON *o = menu_reply(api_menu_text, ask);
    cJSON *all = cJSON_GetObjectItem(o, "texts");
    assert(cJSON_GetArraySize(all) == 8);
    for (int i = 1; i < 7; i++)
        assert(cJSON_IsNull(cJSON_GetArrayItem(all, i)));
    assert(strcmp(text_of(cJSON_GetArrayItem(cJSON_GetArrayItem(all, 0), 0), "file"), "abc/24/1/ff00ff/2") == 0);
    assert(json_int(cJSON_GetArrayItem(cJSON_GetArrayItem(all, 0), 0), "width", 0) == 300);
    assert(strcmp(text_of(cJSON_GetArrayItem(cJSON_GetArrayItem(all, 7), 0), "file"), "last/10/0/000000/1") == 0);
    cJSON_Delete(o);
    // Asked for by another account, or not said by whom: nothing is drawn.
    for (int i = 0; i < 2; i++) {
        snprintf(ask, sizeof ask, "{%s\"texts\":[{\"text\":\"a\",\"size\":24,\"color\":0,\"width\":300,\"lines\":1}]}", i ? "\"me\":\"404\"," : "");
        o = menu_reply(api_menu_text, ask);
        assert(cJSON_IsNull(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "texts"), 0)));
        cJSON_Delete(o);
    }
    o = menu_reply(api_menu_text, "no json");
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(o, "texts")) == 0);
    cJSON_Delete(o);
}

// Messages: the lists, their order and unread marks, and one chat's messages as text.
// Names and text in styled letters arrive as plain ones: the menu's font would show empty boxes.
static void menu_chats(const char *key)
{
    const char *menu = "x-dcord-menu: 1\r\n";
    chat_reset();
    cJSON *o = menu_get(key, "?chats=1", menu);
    assert(!cJSON_GetObjectItem(o, "chats") && json_int(o, "waiting", -1) == 0); // the account has not arrived
    cJSON_Delete(o);
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"2\",\"username\":\"bob\",\"avatar\":\"b0b\"},"
        "{\"id\":\"3\",\"username\":\"Al\"},{\"id\":\"4\",\"username\":\"zoe\"}],"
        "\"relationships\":[{\"id\":\"3\",\"type\":1},{\"id\":\"4\",\"type\":1},{\"id\":\"2\",\"type\":1},{\"id\":\"9\",\"type\":2}],"
        "\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"𝗔lpha\",\"owner_id\":\"2\"},\"roles\":[{\"id\":\"10\",\"permissions\":\"3072\"}],"
        "\"channels\":[{\"id\":\"11\",\"name\":\"later\",\"type\":0,\"position\":1,\"parent_id\":\"15\",\"last_message_id\":\"900\"},"
        "{\"id\":\"12\",\"name\":\"top\",\"type\":0,\"position\":7},{\"id\":\"13\",\"name\":\"Voice\",\"type\":2},"
        "{\"id\":\"14\",\"name\":\"𝗻ews\",\"type\":5,\"position\":0,\"parent_id\":\"15\",\"last_message_id\":\"800\","
        "\"permission_overwrites\":[{\"id\":\"10\",\"type\":0,\"allow\":\"0\",\"deny\":\"2048\"}]},"
        "{\"id\":\"15\",\"name\":\"𝗖𝗵𝗮𝘁\",\"type\":4,\"position\":0}]},"
        "{\"id\":\"30\",\"properties\":{\"name\":\"Mine\",\"owner_id\":\"1\"},\"roles\":[{\"id\":\"30\",\"permissions\":\"3072\"}],"
        "\"channels\":[{\"id\":\"31\",\"name\":\"dev\",\"type\":0,\"last_message_id\":\"700\"}]}],"
        "\"merged_members\":[[{\"user_id\":\"1\",\"roles\":[]}],[{\"user_id\":\"1\",\"roles\":[]}]],\"private_channels\":["
        "{\"id\":\"20\",\"type\":1,\"recipient_ids\":[\"2\"],\"last_message_id\":\"500\"},"
        "{\"id\":\"21\",\"type\":3,\"recipient_ids\":[\"2\",\"3\"],\"last_message_id\":\"1000\"},"
        "{\"id\":\"22\",\"type\":1,\"recipient_ids\":[\"3\"]}],"
        "\"read_state\":{\"entries\":[{\"id\":\"20\",\"last_message_id\":\"400\",\"mention_count\":2},"
        "{\"id\":\"21\",\"last_message_id\":\"1000\"},{\"id\":\"11\",\"last_message_id\":\"900\"},"
        "{\"id\":\"14\",\"last_message_id\":\"99\",\"mention_count\":1},{\"id\":\"31\",\"last_message_id\":\"600\"}]},"
        "\"user_guild_settings\":{\"entries\":[{\"guild_id\":\"30\",\"muted\":true}]}}");
    assert(ready);
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    cJSON *p = cJSON_Parse("{\"user\":{\"id\":\"4\"},\"status\":\"idle\",\"activities\":[{\"type\":0,\"name\":\"𝗗oom\"}]}");
    chat_dispatch("PRESENCE_UPDATE", p);
    cJSON_Delete(p);
    assert(!cJSON_GetObjectItem((o = menu_get(key, "?rooms=1", menu)), "audio")); // only for the page that shows it
    cJSON_Delete(o);
    o = menu_get(key, "?audio=1", menu);
    const char *devices = text_of(cJSON_GetObjectItem(o, "audio"), "list"), *loaded = text_of(cJSON_GetObjectItem(o, "audio"), "overlay");
    assert(devices && strstr(devices, ";in:0:0.0.0~Automatic,1.0.0~TV / Controller;out:0:") && !strcmp(loaded, "off"));
    cJSON_Delete(o);
    o = menu_get(key, "?chats=1&guild=10&chat=11", menu);
    assert(json_int(o, "waiting", -1) == 3); // two from bob, and the mention in #news
    cJSON *chats = cJSON_GetObjectItem(o, "chats"), *list = cJSON_GetObjectItem(chats, "recent"), *r = cJSON_GetArrayItem(list, 0);
    assert(cJSON_GetArraySize(list) == 3); // the unread ones first, then newest first; never the empty one
    assert(!strcmp(text_of(r, "name"), "news") && !strcmp(text_of(r, "server"), "Alpha") && cJSON_IsFalse(cJSON_GetObjectItem(r, "can_send")));
    r = cJSON_GetArrayItem(list, 1);
    assert(!strcmp(text_of(r, "name"), "bob") && !strcmp(text_of(r, "icon"), "avatars/2_b0b") && json_int(r, "mentions", -1) == 2);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(r, "unread")) && cJSON_IsTrue(cJSON_GetObjectItem(r, "can_send")) && !cJSON_GetObjectItem(r, "kind"));
    r = cJSON_GetArrayItem(list, 2);
    assert(!strcmp(text_of(r, "name"), "bob, Al") && !strcmp(text_of(r, "server"), "Group") && !*text_of(r, "icon"));
    list = cJSON_GetObjectItem(chats, "friends"); // online first, then by name
    assert(cJSON_GetArraySize(list) == 3 && !strcmp(text_of(cJSON_GetArrayItem(list, 0), "name"), "zoe"));
    assert(!strcmp(text_of(cJSON_GetArrayItem(list, 0), "status"), "idle") && !strcmp(text_of(cJSON_GetArrayItem(list, 0), "game"), "Doom") && !*text_of(cJSON_GetArrayItem(list, 0), "chat"));
    assert(!strcmp(text_of(cJSON_GetArrayItem(list, 1), "name"), "Al") && !strcmp(text_of(cJSON_GetArrayItem(list, 1), "chat"), "22"));
    list = cJSON_GetObjectItem(chats, "servers");
    r = cJSON_GetArrayItem(list, 0);
    assert(!strcmp(text_of(r, "name"), "Mine") && cJSON_IsFalse(cJSON_GetObjectItem(r, "unread"))); // muted
    r = cJSON_GetArrayItem(list, 1);
    assert(json_int(r, "channels", -1) == 3 && json_int(r, "mentions", -1) == 1 && cJSON_IsTrue(cJSON_GetObjectItem(r, "unread")));
    list = cJSON_GetObjectItem(o, "channels"); // without a category first
    assert(cJSON_GetArraySize(list) == 3 && !strcmp(text_of(cJSON_GetArrayItem(list, 0), "name"), "top"));
    assert(!strcmp(text_of(cJSON_GetArrayItem(list, 1), "name"), "news") && !strcmp(text_of(cJSON_GetArrayItem(list, 1), "category"), "Chat"));
    assert(!strcmp(text_of(o, "chat"), "11") && !strcmp(text_of(o, "newest"), "900"));
    cJSON_Delete(o);
    for (int muted = 1; muted >= 0; muted--) { // a muted direct chat stays in the list and out of the number
        p = cJSON_Parse(muted ? "{\"guild_id\":null,\"channel_overrides\":[{\"channel_id\":\"20\",\"muted\":true}]}" : "{\"guild_id\":null,\"channel_overrides\":[]}");
        chat_dispatch("USER_GUILD_SETTINGS_UPDATE", p);
        cJSON_Delete(p);
        o = menu_get(key, "?counts=1&chats=1", menu);
        assert(json_int(o, "waiting", -1) == (muted ? 1 : 3));
        list = cJSON_GetObjectItem(cJSON_GetObjectItem(o, "chats"), "recent");
        assert(cJSON_GetArraySize(list) == 3 && !strcmp(text_of(cJSON_GetArrayItem(list, 1), "name"), "bob")); // with the unread ones
        cJSON_Delete(o);
    }

    menu_status = 200;
    menu_body = "[{\"id\":\"503\",\"channel_id\":\"20\",\"type\":6,\"author\":{\"id\":\"2\"}},"
                "{\"id\":\"502\",\"channel_id\":\"20\",\"type\":0,\"content\":\"𝗵𝗶 <@2> <@77> <@!78> <#79>\",\"mentions\":[{\"id\":\"77\",\"username\":\"new\"}],\"timestamp\":\"2026-11-06T18:14:03\",\"author\":{\"id\":\"1\",\"username\":\"me\"}},"
                "{\"id\":\"501\",\"channel_id\":\"20\",\"type\":0,\"content\":\"\",\"attachments\":[{}],\"author\":{\"id\":\"2\",\"username\":\"bob\",\"avatar\":\"b0b\"}}]";
    o = menu_messages("channel=20&before=777");
    assert(!strcmp(menu_path, "/channels/20/messages?limit=30&before=777"));
    list = cJSON_GetObjectItem(o, "messages");
    assert(json_int(o, "status", -1) == 200 && cJSON_GetArraySize(list) == 2 && cJSON_IsFalse(cJSON_GetObjectItem(o, "more")));
    assert(!strcmp(text_of(o, "newest"), "500") && !strcmp(text_of(o, "oldest"), "501") && !strcmp(text_of(o, "last"), "503") && cJSON_IsTrue(cJSON_GetObjectItem(o, "unread")));
    r = cJSON_GetArrayItem(list, 0); // the oldest first
    assert(!strcmp(text_of(r, "text"), "Attachment") && !strcmp(text_of(r, "icon"), "avatars/2_b0b") && cJSON_IsFalse(cJSON_GetObjectItem(r, "self")));
    r = cJSON_GetArrayItem(list, 1);
    assert(!strcmp(text_of(r, "text"), "hi @bob @new @unknown-user #unknown") && cJSON_IsTrue(cJSON_GetObjectItem(r, "self")) && json_int(r, "at", 0) > 1700000000);
    cJSON_Delete(o);
    o = menu_get(key, "?chat=20&faces=2_b0b,x_1,77,5_", menu); // their pictures, once here
    assert(!strcmp(text_of(cJSON_GetObjectItem(o, "faces"), "2"), "avatars/2_b0b") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "faces")) == 2);
    cJSON_Delete(o);
    // An edit or a deletion in the open chat is a reason to ask again, elsewhere it is not.
    const unsigned was = chat_edits();
    const char *const changes[] = {"MESSAGE_UPDATE", "MESSAGE_DELETE", "MESSAGE_DELETE_BULK", "MESSAGE_CREATE", "MESSAGE_ACK"};
    for (int i = 0; i < 10; i++) {
        p = cJSON_Parse(i % 2 ? "{\"id\":\"501\",\"channel_id\":\"21\"}" : "{\"id\":\"501\",\"channel_id\":\"20\"}");
        chat_dispatch(changes[i / 2], p);
        cJSON_Delete(p);
    }
    assert(chat_edits() == was + 3);
    o = menu_get(key, "?chat=20", menu);
    assert(json_int(o, "edits", -1) == (int)was + 3 && !strcmp(text_of(o, "me"), "1"));
    cJSON_Delete(o);
    // The channel's newest message, 501, was deleted: the page's end is not enough to read it.
    menu_status = 200;
    menu_body = "[{\"id\":\"480\",\"channel_id\":\"20\",\"type\":0,\"content\":\"hi\",\"author\":{\"id\":\"2\"}}]";
    o = menu_messages("channel=20");
    assert(!strcmp(text_of(o, "last"), "501"));
    cJSON_Delete(o);
    o = menu_reply(api_messages, "channel=20");
    assert(!strcmp(text_of(o, "newest"), "501") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "body")) == 1);
    cJSON_Delete(o);
    o = menu_reply(api_messages, "channel=22"); // it never had one
    assert(!strcmp(text_of(o, "newest"), ""));
    cJSON_Delete(o);
    const struct {
        const char *type, *event, *shown, *sent;
    } reading[] = {
        {NULL, NULL, "501", "501"},
        {"MESSAGE_ACK", "{\"channel_id\":\"20\",\"message_id\":\"501\"}", "400", NULL}, // read: nothing goes out again
        {"MESSAGE_ACK", "{\"channel_id\":\"20\",\"message_id\":\"700\"}", "600", NULL}, // never back
        {"MESSAGE_CREATE", "{\"id\":\"650\",\"channel_id\":\"20\",\"author\":{\"id\":\"2\"}}", "400", "700"}, // its number goes
        {"MESSAGE_CREATE", "{\"id\":\"701\",\"channel_id\":\"20\",\"author\":{\"id\":\"2\"}}", "701", "701"},
    };
    for (size_t i = 0; i < sizeof reading / sizeof *reading; i++) {
        char body[80], want[80] = "";
        if (reading[i].type) {
            p = cJSON_Parse(reading[i].event);
            chat_dispatch(reading[i].type, p);
            cJSON_Delete(p);
        }
        snprintf(body, sizeof body, "{\"channel\":\"20\",\"message\":\"%s\"}", reading[i].shown);
        if (reading[i].sent)
            snprintf(want, sizeof want, "/channels/20/messages/%s/ack", reading[i].sent);
        menu_path[0] = 0;
        o = menu_reply(api_ack, body);
        assert(o && !strcmp(menu_path, want));
        cJSON_Delete(o);
    }
    menu_switch = 1; // the account changes while Discord answers: that answer is nobody's
    o = menu_messages("channel=20");
    assert(cJSON_IsNull(o));
    cJSON_Delete(o);
    menu_status = 403; // Discord's refusal, not the core's
    menu_body = "{\"message\":\"Missing Access\"}";
    o = menu_messages("channel=20");
    assert(json_int(o, "status", -1) == 403 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "messages")) == 0);
    cJSON_Delete(o);
    menu_body = NULL;
    chat_reset();
}

// A picked status goes to the account first; Dcord's own session says it only once that is certain.
static pthread_mutex_t own_mu = PTHREAD_MUTEX_INITIALIZER;
static char own_status[16];
static int own_sets, own_refuses;
int web_gateway_set_status(const account_status *s, unsigned session)
{
    assert(session == chat_session() && s->version == 7);
    if (own_refuses)
        return -1;
    pthread_mutex_lock(&own_mu);
    snprintf(own_status, sizeof own_status, "%s", s->status);
    own_sets++;
    pthread_mutex_unlock(&own_mu);
    return 0;
}

static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    char status[16];
    int gets, patches, limited, get_status, patch_status;
    int newer_at_wait;   // somebody picks another one while we wait for Discord's limit
    int switch_at;       // the account changes during this request
    int hold, held;      // the first read waits: a second pick comes meanwhile
} account = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};

int web_usleep(useconds_t us)
{
    if (account.newer_at_wait) {
        account.newer_at_wait = 0;
        status_picks++;
    }
    return usleep(us);
}

static http_response account_discord(const char *method, const char *path, const char *json, const char *token)
{
    http_response r = {.status = 200};
    assert(!strcmp(path, "/users/@me/settings-proto/1") && !strcmp(token, "first"));
    pthread_mutex_lock(&account.mu);
    if (account.limited) {
        account.limited = 0;
        pthread_mutex_unlock(&account.mu);
        r = (http_response){.status = 429, .body = strdup("{\"retry_after\":0.01}")};
        r.body_len = strlen(r.body);
        return r;
    }
    if (!strcmp(method, "GET")) {
        account.gets++;
        r.status = account.gets == 1 || !account.get_status ? 200 : account.get_status;
        while (account.hold) {
            account.held = 1;
            pthread_cond_broadcast(&account.cv);
            pthread_cond_wait(&account.cv, &account.mu);
        }
    } else {
        assert(!strcmp(method, "PATCH"));
        account.patches++;
        if (account.patch_status)
            r.status = account.patch_status;
        else {
            cJSON *in = cJSON_Parse(json);
            const char *status = account_status_read(text_of(in, "settings")).status;
            assert(status);
            snprintf(account.status, sizeof account.status, "%s", status);
            cJSON_Delete(in);
        }
    }
    if (account.gets + account.patches == account.switch_at) {
        chat_reset();
        chat_set_token("second");
    }
    if (r.status == 200) { // version 7 and the status
        const size_t n = strlen(account.status);
        unsigned char raw[64], b64[96];
        size_t len;
        const int all = snprintf((char *)raw, sizeof raw, "\x0a\x02\x18\x07\x5a%c\x0a%c\x0a%c%s", (int)n + 4, (int)n + 2, (int)n, account.status);
        assert(mbedtls_base64_encode(b64, sizeof b64, &len, raw, (size_t)all) == 0);
        r.body = malloc(160);
        assert(r.body);
        r.body_len = (size_t)snprintf(r.body, 160, "{\"settings\":\"%s\"}", (char *)b64);
    }
    pthread_mutex_unlock(&account.mu);
    return r;
}

static _Atomic int tokens; // how often somebody read whose account it is
unsigned chat_token(char *out, size_t cap);
unsigned web_chat_token(char *out, size_t cap)
{
    const unsigned session = chat_token(out, cap);
    tokens++;
    return session;
}

static void account_is(const char *status)
{
    snprintf(account.status, sizeof account.status, "%s", status);
    account.gets = account.patches = account.limited = account.newer_at_wait = account.get_status = account.patch_status = account.switch_at = 0;
    account.hold = account.held = 0;
    own_status[0] = 0;
    own_sets = 0;
}

static void *pick_status(void *arg) // the status in, the reply out
{
    char *io = arg, body[64];
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    snprintf(body, sizeof body, "{\"status\":\"%s\"}", io);
    api_status(sv[0], body);
    close(sv[0]);
    const ssize_t n = read(sv[1], io, 1023);
    assert(n > 0);
    io[n] = 0;
    close(sv[1]);
    return NULL;
}
static int picked(const char *status, const char *want)
{
    char io[1024];
    snprintf(io, sizeof io, "%s", status);
    pick_status(io);
    return strstr(io, want) != NULL;
}

static void status_api(void)
{
    chat_reset();
    chat_set_token("first");
    status_discord = account_discord;
    account_is("online");
    assert(picked("offline", "400 Bad Request") && account.gets == 0);
    assert(picked("invisible", "202 Accepted") && !strcmp(account.status, "invisible"));
    assert(own_sets == 1 && !strcmp(own_status, "invisible"));

    account_is("online"); // Discord asks to wait a moment
    account.limited = 1;
    assert(picked("dnd", "202 Accepted") && !strcmp(account.status, "dnd") && own_sets == 1);

    account_is("online"); // and meanwhile another one is picked: this one is not sent again
    account.limited = account.newer_at_wait = 1;
    assert(picked("dnd", "202 Accepted") && account.gets + account.patches == 0 && own_sets == 0);

    account_is("online"); // the time is up before the first request: nothing was changed
    status_save_ms = 0;
    assert(picked("dnd", "Couldn't save your status.") && account.gets + account.patches == 0 && own_sets == 0);
    account_is("online"); // or while we waited for Discord's limit, which takes 60 ms here
    account.limited = 1;
    status_save_ms = 30;
    assert(picked("dnd", "Couldn't save your status.") && account.gets + account.patches == 0 && own_sets == 0);
    status_save_ms = 25000;

    account_is("online"); // not saved: our session must not say so either
    account.patch_status = 403;
    assert(picked("invisible", "409 Conflict") && own_sets == 0);
    assert(picked("invisible", "Couldn't save your status.") && own_sets == 0);
    account_is("online"); // sent, and nobody can say whether it counts
    account.patch_status = account.get_status = 502;
    assert(picked("invisible", "Couldn't confirm your status.") && own_sets == 0);

    account_is("online"); // saved, but another device was faster than the answer
    own_refuses = 1;
    assert(picked("invisible", "Couldn't confirm your status.") && account.patches == 1);
    own_refuses = 0;

    // Another account signs in meanwhile: nothing more is sent for either, and nothing set.
    for (int at = 1; at <= 2; at++) {
        account_is("online");
        account.switch_at = at;
        assert(picked("invisible", "202 Accepted") && own_sets == 0);
        assert(account.gets == 1 && account.patches == at - 1);
        chat_reset();
        chat_set_token("first");
    }

    // A pick that waited for another one while the account changed: not for the new account.
    for (int next = 0; next < 2; next++) {
        // next: a second pick while the first still reads: only the second is written.
        account_is("online");
        account.hold = 1;
        char first[1024] = "idle", second[1024] = "invisible";
        pthread_t a, b;
        const int reads = tokens;
        assert(!own_sets);
        assert(pthread_create(&a, NULL, pick_status, first) == 0);
        pthread_mutex_lock(&account.mu);
        while (!account.held)
            pthread_cond_wait(&account.cv, &account.mu);
        pthread_mutex_unlock(&account.mu);
        assert(pthread_create(&b, NULL, pick_status, second) == 0);
        while (tokens != reads + 2) // both have read whose pick it is, the second one waits
            usleep(1000);
        if (!next) {
            chat_reset();
            chat_set_token("second");
        }
        pthread_mutex_lock(&account.mu);
        account.hold = 0;
        pthread_cond_broadcast(&account.cv);
        pthread_mutex_unlock(&account.mu);
        pthread_join(a, NULL);
        pthread_join(b, NULL);
        assert(strstr(first, "202 Accepted") && strstr(second, "202 Accepted"));
        assert(account.patches == next && !strcmp(account.status, next ? "invisible" : "online"));
        assert(own_sets == next && !strcmp(own_status, next ? "invisible" : ""));
        chat_reset();
        chat_set_token("first");
    }

    status_discord = NULL;
    chat_reset();
}

static void menu_api(const char *key)
{
    status_api();
    settings_model();
    menu_text();
    overlay_follows();
    menu_chats(key);
    chat_reset();
    app_seen = 0;
    cJSON *o = menu_get(key, "?settings=1&rooms=1", "X-Dcord-Menu: 1\r\n");
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(o, "settings")) == SETTING_GROUPS);
    assert(!app_seen && cJSON_IsFalse(cJSON_GetObjectItem(o, "ready")));
    cJSON_Delete(o);
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"2\",\"username\":\"bob\",\"avatar\":\"b0b\"}],"
        "\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"Night \xc3\xa9\",\"owner_id\":\"1\",\"icon\":\"a_beef\"},"
        "\"roles\":[{\"id\":\"10\",\"permissions\":\"1051648\"}],"
        "\"channels\":[{\"id\":\"11\",\"name\":\"text\",\"type\":0},{\"id\":\"12\",\"name\":\"Empty\",\"type\":2},"
        "{\"id\":\"13\",\"name\":\"Raid\",\"type\":2}]}],"
        "\"merged_members\":[[{\"user_id\":\"1\",\"roles\":[]}]],\"private_channels\":["
        "{\"id\":\"20\",\"type\":1,\"recipient_ids\":[\"2\"]},{\"id\":\"21\",\"type\":3,\"name\":\"Crew\",\"icon\":\"c4e4\",\"recipient_ids\":[\"2\"]}]}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    chat_person friend;
    assert(chat_dm_friend("20", &friend) && !strcmp(friend.avatar, "b0b") && !chat_dm_friend("21", &friend));
    cJSON *ring = cJSON_Parse("{\"channel_id\":\"21\",\"message_id\":\"5\",\"ringing\":[]}");
    chat_dispatch("CALL_CREATE", ring);
    // Answer joins a call that is on. Once the caller hung up it must not start one and ring them.
    int voice_wanted(void); // the real one: web.c itself asks the stand-in above
    for (int on = 0; on < 2; on++) {
        int sv[2];
        char response[512], answer[40];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        snprintf(answer, sizeof answer, "{\"channel\":\"%s\"}", on ? "21" : "20"); // 20: no call any more
        api_voice_call(sv[0], answer, 1);
        shutdown(sv[0], SHUT_WR); // no reply fails the read instead of blocking it
        ssize_t got = read(sv[1], response, sizeof response - 1);
        assert(got > 0);
        response[got] = 0;
        assert(strstr(response, on ? "202 Accepted" : "409 Conflict") && voice_wanted() == on);
        close(sv[0]);
        close(sv[1]);
    }
    voice_leave();
    o = menu_get(key, "?rooms=1", "X-Dcord-Menu: 1\r\n");
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "icons"), "21")), "channel-icons/21_c4e4"));
    cJSON_Delete(o);
    chat_dispatch("CALL_DELETE", ring);
    cJSON_Delete(ring);
    cJSON *seat = cJSON_Parse("{\"guild_id\":\"10\",\"channel_id\":\"13\",\"user_id\":\"2\"}");
    chat_dispatch("VOICE_STATE_UPDATE", seat);
    cJSON_Delete(seat);
    o = menu_get(key, "?rooms=1", "X-Dcord-Menu: 1\r\n");
    assert(!app_seen && cJSON_IsTrue(cJSON_GetObjectItem(o, "ready")));
    assert(json_int(o, "rooms_total", -1) == 2 && json_int(o, "rooms_live", -1) == 1);
    cJSON *rooms = cJSON_GetObjectItem(o, "rooms"), *r = cJSON_GetArrayItem(rooms, 0);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(r, "owned"))); // your own server
    cJSON *icons = cJSON_GetObjectItem(o, "icons"); // two rooms, one server
    assert(cJSON_GetArraySize(icons) == 1 && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(icons, "10")), "icons/10_a_beef"));
    cJSON *face = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "faces"), 0);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(face, "name")), "bob"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(face, "avatar")), "avatars/2_b0b"));
    assert(cJSON_GetArraySize(rooms) == 2 && json_int(r, "count", -1) == 1); // live ones first
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(r, "channel")), "13"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(r, "server")), "Night \xc3\xa9"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(r, "names")), "bob"));
    cJSON *call = cJSON_GetObjectItem(o, "call");
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(call, "state")), "idle"));
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(call, "people")) == 0);
    assert(json_int(cJSON_GetObjectItem(o, "prefs"), "call_volume", -1) >= 0);
    cJSON_Delete(o);
    // Join a listed room: the next answer has the call, you first, with the volumes set here.
    const char *bad[] = {"{\"channel\":\"13\"}", "{\"guild\":\"10\",\"channel\":\"11\"}", "{\"guild\":\"10\"}"};
    const char *want[] = {"400 Bad Request", "409 Conflict", "400 Bad Request"};
    for (int i = 0; i < 4; i++) {
        int sv[2];
        char response[512];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        api_menu_join(sv[0], i < 3 ? bad[i] : "{\"guild\":\"10\",\"channel\":\"13\"}");
        ssize_t got = read(sv[1], response, sizeof response - 1);
        assert(got > 0);
        response[got] = 0;
        assert(strstr(response, i < 3 ? want[i] : "202 Accepted"));
        close(sv[0]);
        close(sv[1]);
    }
    o = menu_get(key, "", "X-Dcord-Menu: 1\r\n");
    call = cJSON_GetObjectItem(o, "call");
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(call, "channel")), "13"));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(call, "name")), "Raid"));
    cJSON *people = cJSON_GetObjectItem(call, "people"), *bob = cJSON_GetArrayItem(people, 1);
    assert(cJSON_GetArraySize(people) == 2 && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(people, 0), "self")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(bob, "name")), "bob") && json_int(bob, "volume", -1) == 100);
    cJSON_Delete(o);
    voice_leave();
    o = menu_get(key, "", ""); // without the header it counts as the app, as before
    assert(app_seen && !cJSON_GetObjectItem(o, "rooms") && json_int(o, "rooms_total", -1) == 2);
    cJSON_Delete(o);
    app_seen = 0;
    chat_reset();
}

// The welcome's answers: only a finished page, only for the console user who saw it.
static void welcome_api(void)
{
    char dir[] = "/tmp/web-welcome-XXXXXX", path[80];
    assert(mkdtemp(dir));
    prefs_load(dir, 1);
    welcome_load(dir, 1, 0, "0.8.4");
    int check;
    int32_t who;
    const char *const refused[] = {"", "{}", "{\"pages\":true}", "{\"user\":1}", "{\"user\":2,\"pages\":true}",
                                   "{\"user\":1,\"pages\":1}", "{\"user\":\"1\",\"check\":true}"};
    for (size_t i = 0; i < sizeof refused / sizeof *refused; i++) {
        cJSON_Delete(menu_reply(api_welcome, refused[i]));
        assert(!strcmp(welcome_state(&who, &check), "new") && check);
    }
    // A setting names its user the same way: one shown for user 2 is not saved for user 1, nor is their
    // choice of the menu counted as made. Without a name it goes to whoever is there, as before.
    static const struct { const char *body; int volume, status; } settings[] = {
        {"{\"call_volume\":7,\"user\":2}", 5, 503}, {"{\"overlay_menu\":1,\"user\":2}", 5, 503},
        {"{\"call_volume\":7,\"user\":-1}", 5, 503}, {"{\"user\":1}", 5, 400},
        {"{\"call_volume\":7,\"user\":\"1\"}", 5, 400}, {"{\"call_volume\":7,\"user\":1.9}", 5, 400},
        {"{\"call_volume\":7,\"user\":-2}", 5, 400}, {"{\"call_volume\":7,\"user\":4294967297}", 5, 400},
        {"{\"call_volume\":7,\"user\":1}", 7, 202}, {"{\"call_volume\":5}", 5, 202}};
    for (size_t i = 0; i < sizeof settings / sizeof *settings; i++) {
        cJSON_Delete(menu_reply(api_prefs, settings[i].body));
        assert(menu_status == settings[i].status);
        assert(prefs_get("call_volume") == settings[i].volume && !prefs_get("overlay_menu"));
        assert(!strcmp(welcome_state(&who, &check), "new"));
    }
    cJSON *shown = prefs_json();
    assert(json_int(shown, "user", -1) == 1);
    cJSON_Delete(shown);
    cJSON_Delete(menu_reply(api_welcome, "{\"user\":1,\"pages\":false,\"check\":true}"));
    assert(!strcmp(welcome_state(&who, &check), "new") && !check);
    cJSON_Delete(menu_reply(api_welcome, "{\"user\":1,\"pages\":true}"));
    assert(!strcmp(welcome_state(&who, &check), "") && !check);
    prefs_load(dir, -1);
    welcome_load(dir, -1, 0, "0.8.4");
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s/%s-00000001", dir, i ? "prefs" : "welcome");
        assert(unlink(path) == 0);
    }
    assert(rmdir(dir) == 0);
}

// One name the app cannot read must not cost it the whole answer (a headset's, cut after 63 bytes).
static void broken_names(void)
{
    static const char *const names[][2] = {
        {"\xe0\xb4\x85\xe0\xb4", "\xe0\xb4\x85??"}, // cut inside its second letter
        {"\xb0\xd7 \xf0\x9f\x8e\xa7 \xc3\xa9", "?? \xf0\x9f\x8e\xa7 \xc3\xa9"}, // another encoding, then whole letters
        {"\xc0\xaf \xed\xa0\x80 \xf4\x90\x80\x80 \xe0\x80\x80 \xff", "?? ??? ???? ??? ?"},
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        int sv[2];
        char response[512];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", names[i][0]);
        reply_json(sv[0], cJSON_PrintUnformatted(o));
        cJSON_Delete(o);
        shutdown(sv[0], SHUT_WR); // no reply fails the read instead of blocking it
        ssize_t got = read(sv[1], response, sizeof response - 1);
        assert(got > 0);
        response[got] = 0;
        o = cJSON_Parse(strstr(response, "\r\n\r\n") + 4);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(o, "name")), names[i][1]));
        cJSON_Delete(o);
        close(sv[0]);
        close(sv[1]);
    }
}

// What Discord gets from one of the app's or the menu's requests, and what they hear back.
static char asked[256];
static int asks;
static http_response note_discord(const char *method, const char *path, const char *json, const char *token)
{
    snprintf(asked, sizeof asked, "%s %s %s %s", method, path, json ? json : "", token);
    asks++;
    return (http_response){.status = 200};
}
static int answer_of(void (*route)(int, const char *), const char *body)
{
    char out[1024];
    int sv[2], status = 0;
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    route(sv[0], body);
    close(sv[0]);
    const ssize_t n = read(sv[1], out, sizeof out - 1);
    assert(n > 0);
    out[n] = 0;
    close(sv[1]);
    const char *s = strstr(out, "\"status\":");
    assert(s && sscanf(s, "\"status\":%d", &status) == 1);
    return status;
}

static void api_edit(int c, const char *body) { api_change(c, body, 0); }
static void api_delete(int c, const char *body) { api_change(c, body, 1); }
static void whose_words(void)
{
    chat_reset();
    chat_set_token("first");
    cJSON *ready = cJSON_Parse("{\"user\":{\"id\":\"1\"},\"guilds\":[{\"id\":\"10\",\"properties\":{\"name\":\"G\",\"owner_id\":\"1\"},"
                               "\"channels\":[{\"id\":\"11\",\"name\":\"a\",\"type\":0}]}],"
                               "\"read_state\":{\"entries\":[{\"id\":\"20\",\"flags\":4}]}}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    status_discord = note_discord;
    assert(answer_of(api_ack, "{\"channel\":\"11\",\"message\":\"5\"}") == 200);
    assert(!strcmp(asked, "POST /channels/11/messages/5/ack {\"token\":null,\"flags\":1} first"));
    assert(answer_of(api_ack, "{\"channel\":\"20\",\"message\":\"5\"}") == 200);
    assert(!strcmp(asked, "POST /channels/20/messages/5/ack {\"token\":null} first"));
    // Discord has the flag now; an answer without flags says nothing of them.
    for (int i = 0; i < 2; i++) {
        cJSON *ack = cJSON_Parse(i ? "{\"channel_id\":\"11\",\"message_id\":\"6\"}" : "{\"channel_id\":\"11\",\"message_id\":\"5\",\"flags\":1}");
        chat_dispatch("MESSAGE_ACK", ack);
        cJSON_Delete(ack);
    }
    assert(answer_of(api_ack, "{\"channel\":\"11\",\"message\":\"7\"}") == 200);
    assert(!strcmp(asked, "POST /channels/11/messages/7/ack {\"token\":null} first"));

    // Typed or pressed under an account: never sent through another one, nor before we know whose it is.
    static const struct { void (*route)(int, const char *); const char *body; } ways[] = {
        {api_send, "\"channel\":\"11\",\"content\":\"hi\"}"}, {api_react, "\"channel\":\"11\",\"message\":\"5\",\"emoji\":\"x\"}"},
        {api_edit, "\"channel\":\"11\",\"message\":\"5\",\"content\":\"hi\"}"}, {api_delete, "\"channel\":\"11\",\"message\":\"5\"}"},
        {api_dm, "\"user\":\"7\"}"}, {api_ack, "\"channel\":\"11\",\"message\":\"8\"}"}};
    for (int signed_in = 1; signed_in >= 0; signed_in--) {
        for (size_t i = 0; i < sizeof ways / sizeof *ways; i++) {
            char body[256];
            static const char *const from[] = {"\"me\":\"1\",", "", "\"me\":\"2\",", "\"me\":1,", "\"me\":\"\","};
            for (int k = 0; k < 5; k++) {
                const int before = asks, sent = k == 1 || (k == 0 && signed_in);
                snprintf(body, sizeof body, "{%s%s", from[k], ways[i].body);
                assert(answer_of(ways[i].route, body) == (sent ? 200 : 409) && asks == before + sent);
            }
        }
        chat_reset(); // the next account's token is there, but not yet who it is
        chat_set_token("second");
    }
    status_discord = NULL;
    chat_reset();
}

int main(void)
{
    // Replies may land on a socketpair end the test already closed (R20-11); the core ignores SIGPIPE too.
    signal(SIGPIPE, SIG_IGN);
    bluetooth_power();
    decline_call();
    effective_owner_json();
    remoteplay_dummy_api();
    usb_prefs_api();
    h265_prefs_api();
    welcome_api();
    broken_names();
    assert(is_id("1165665327712063540") && !is_id("") && !is_id("12a") && !is_id("1/../2"));
    assert(!is_id("123456789012345678901234")); // 24 digits: longer than any snowflake

    char v[32];
    assert(query_get("channel=11&guild=22", "guild", v, sizeof v) == 0 && strcmp(v, "22") == 0);
    assert(query_get("channel=11&guild=22", "channel", v, sizeof v) == 0 && strcmp(v, "11") == 0);
    assert(query_get("xchannel=1", "channel", v, sizeof v) == -1); // whole keys only
    assert(query_get("v=", "v", v, sizeof v) == 0 && !v[0]);
    assert(query_get("a=1", "b", v, sizeof v) == -1 && query_get(NULL, "a", v, sizeof v) == -1);
    assert(query_get("a=0123456789", "a", v, 4) == -1); // too long for out: refused, not cut

    char s[64] = "https%3A%2F%2Fcdn.discordapp.com%2Fa+b%25";
    url_decode(s);
    assert(strcmp(s, "https://cdn.discordapp.com/a b%") == 0);
    strcpy(s, "end%4");
    url_decode(s); // a cut escape stays as it is
    assert(strcmp(s, "end%4") == 0);

    assert(allowed("https://cdn.discordapp.com/avatars/1/a.png"));
    assert(allowed("https://media.discordapp.net/attachments/1/2/x.png?format=png"));
    assert(allowed("https://images-ext-1.discordapp.net/external/abc"));
    assert(allowed("https://cdn.jsdelivr.net/gh/jdecked/twemoji@15/assets/72x72/1f600.png"));
    assert(!allowed("https://cdn.jsdelivr.net/gh/someone/else@1/x.png"));       // that project only
    assert(!allowed("https://cdn.jsdelivr.net/gh/jdecked/twemoji@15/../../x")); // no climbing out
    assert(!allowed("https://cdn.discordapp.com.evil.example/x"));
    assert(!allowed("https://evil.example/cdn.discordapp.com/x"));
    assert(!allowed("https://images-ext-1.discordapp.net.evil.example/x"));
    assert(!allowed("http://cdn.discordapp.com/x"));              // TLS only
    assert(!allowed("https://cdn.discordapp.com/x\r\nHost: evil")); // no extra headers
    assert(!allowed("https://cdn.discordapp.com/x y"));

    char out[512];
    rest_reply(200, "{\"id\":\"1\"}", out, sizeof out);
    assert(strstr(out, "200 OK") && strstr(out, "{\"status\":200,\"body\":{\"id\":\"1\"}}"));
    rest_reply(502, "<html>Bad gateway</html>", out, sizeof out); // a proxy's page: status kept, body null
    assert(strstr(out, "{\"status\":502,\"body\":null}"));
    rest_reply(-1, NULL, out, sizeof out); // no answer at all
    assert(strstr(out, "{\"status\":-1,\"body\":null}"));

    // The key: none passes before the core made one, then only its 64 characters as a header.
#define REQ_FMT "POST /api/send HTTP/1.0\r\nX-Core-Key: %s\r\nContent-Length: 0\r\n\r\n"
    char req[256];
    snprintf(req, sizeof req, REQ_FMT, "");
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4) && !core_key_ok("", 0));
    unsigned char raw[32];
    for (int i = 0; i < 32; i++)
        raw[i] = (unsigned char)(i * 37 + 5);
    char dir[] = "/tmp/web-test-XXXXXX";
    assert(mkdtemp(dir));
    assert(core_key_make(dir, raw) == 0);
    char path[64], disk[CORE_KEY_LEN + 1] = "";
    snprintf(path, sizeof path, "%s/control.key", dir);
    struct stat st;
    assert(stat(path, &st) == 0 && (st.st_mode & 0777) == 0644 && st.st_size == CORE_KEY_LEN);
    FILE *f = fopen(path, "r");
    assert(f && fread(disk, 1, CORE_KEY_LEN, f) == CORE_KEY_LEN);
    fclose(f);
    unlink(path);
    core_key_keep(); // a reinstall took the file: written again
    assert(stat(path, &st) == 0 && st.st_size == CORE_KEY_LEN);
    unlink(path);
    rmdir(dir);
    core_key_keep(); // removed directory: public state must explain the failed key write
    assert(*core_key_error());
    char *key_state = status_json(0, NULL);
    assert(strstr(key_state, "\"key_error\""));
    assert(!strstr(key_state, disk));
    free(key_state);
    assert(strncmp(disk, "05", 2) == 0); // hex of raw[0]
    snprintf(req, sizeof req, REQ_FMT, disk);
    assert(key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    char wrong[CORE_KEY_LEN + 1];
    memcpy(wrong, disk, sizeof wrong);
    wrong[CORE_KEY_LEN - 1] ^= 1;
    snprintf(req, sizeof req, REQ_FMT, wrong);
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    wrong[CORE_KEY_LEN - 1] = 0; // one short
    snprintf(req, sizeof req, REQ_FMT, wrong);
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    snprintf(req, sizeof req, "POST /api/send HTTP/1.0\r\nX-Core-Key: %sx\r\n\r\n", disk); // one long
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    snprintf(req, sizeof req, "POST /api/send HTTP/1.0\r\nContent-Length: 77\r\n\r\n\r\nX-Core-Key: %s\r\n", disk);
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4)); // in the body: not a header
    snprintf(req, sizeof req, "POST /api/send HTTP/1.0\r\n\r\nX-Core-Key: %s\r\n", disk); // nor as its first line
    assert(!key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    snprintf(req, sizeof req, "POST /api/send HTTP/1.0\r\nx-core-key: %s\r\n\r\n", disk); // any case
    assert(key_header_ok(req, strstr(req, "\r\n\r\n") + 4));
    snprintf(req, sizeof req, "POST /api/send HTTP/1.0\r\nhost: evil.example\r\n\r\n");
    assert(!host_ok(-1, req, strstr(req, "\r\n\r\n") + 4));
    assert(core_key_ok(disk, CORE_KEY_LEN) && !core_key_ok(disk, CORE_KEY_LEN - 1));

    health_api(disk);
    menu_api(disk);
    whose_words();
    rp_setup_api(disk, 0);
    rp_setup_api(disk, 1);
    qr_restart_auth(disk);
    link_browser_api(disk);
    account_answer_api(disk);
    person_api(disk);
    relay_api(disk);
    audio_ready_auth(disk);
    request_deadline_and_bounds(disk);
    quit_drain_and_signout(disk);

    // The way to sign in: the link first, then what the person picks, and the link again for the next person.
    assert(browser_auth_choose(SIGN_IN_QR) == -1); // signed in
    browser_auth_allow(1);
    assert(!browser_auth_pending() && browser_auth_next() == SIGN_IN_LINK);
    assert(browser_auth_choose(SIGN_IN_LINK) == 0 && !browser_auth_pending()); // already this one
    assert(browser_auth_choose(SIGN_IN_QR) == 0 && browser_auth_pending());
    assert(browser_auth_next() == SIGN_IN_QR && !browser_auth_pending());
    ask_core(disk, "/api/browser-login", "409"); // not offered, and it changes nothing
    assert(!browser_auth_pending() && browser_auth_next() == SIGN_IN_QR);
    ask_core(disk, "/api/link-login", "202");
    assert(browser_auth_pending() && browser_auth_next() == SIGN_IN_LINK);
    ask_core(disk, "/api/qr-login", "202");
    assert(browser_auth_pending() && browser_auth_next() == SIGN_IN_QR);
    browser_auth_allow(1);
    assert(!browser_auth_pending() && browser_auth_next() == SIGN_IN_LINK);
    browser_auth_allow(0);

    // /api/state is open: the login QR only goes to the key holder.
    status_state("login");
    status_qr("https://discord.com/ra/test");
    char *state = status_json(0, NULL);
    assert(!strstr(state, "\"qr"));
    free(state);
    state = status_json(1, NULL);
    assert(strstr(state, "\"qr_url\":\"https://discord.com/ra/test\"") && !strstr(state, "\"captcha\""));
    free(state);
    // The captcha page's code is marked, with the same key rule; a sign-in code ends it.
    status_captcha("http://192.0.2.1:5/x");
    state = status_json(0, NULL);
    assert(!strstr(state, "\"qr") && !strstr(state, "\"captcha\""));
    free(state);
    state = status_json(1, NULL);
    assert(strstr(state, "\"captcha\":true"));
    free(state);
    status_qr("https://discord.com/ra/test");
    state = status_json(1, NULL);
    assert(!strstr(state, "\"captcha\""));
    free(state);
    // Refused: the app may say so without the key; it ends with the state.
    status_refused(1);
    state = status_json(0, NULL);
    assert(strstr(state, "\"refused\":true"));
    free(state);
    status_refused(0);
    state = status_json(0, NULL);
    assert(!strstr(state, "\"refused\""));
    free(state);
    // R12-3: a FIFO at param.json must not block status_reinstall_init / read_title.
    {
        char fdir[] = "/tmp/web-fifo-XXXXXX";
        assert(mkdtemp(fdir));
        char fifo[256];
        snprintf(fifo, sizeof fifo, "%s/param.json", fdir);
        assert(mkfifo(fifo, 0600) == 0);
        alarm(2);
        status_reinstall_init(fifo, fifo, 0);
        char *sj = status_json(0, NULL);
        alarm(0);
        assert(sj && strstr(sj, "\"reinstall_needed\":false"));
        free(sj);
        status_reinstall_init(NULL, NULL, 0);
        assert(unlink(fifo) == 0 && rmdir(fdir) == 0);
    }
    concurrent_quit();
    quitting_api(disk);
    puts("web: ids, queries, decoding, image allowlist, REST replies, core key, USB inventory, integer prefs API, protected relay pick, status, concurrent quit ownership and quitting replies passed");
    return 0;
}
