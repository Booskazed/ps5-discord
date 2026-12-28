// SPDX-License-Identifier: AGPL-3.0-or-later
// Host regression tests for overlay account-switch isolation (R8-2):
// overlay_account_reset() clears chat/mentions state, invalidates in-flight fetch jobs
// via account generation, and makes the inbox mentions fetch restartable for the next user.
#include <stdio.h>
static FILE *shutdown_test_fopen(const char *path, const char *mode);
static size_t token_test_fwrite(const void *ptr, size_t size, size_t n, FILE *f);
static int token_test_fclose(FILE *f);
static int token_test_rename(const char *from, const char *to);
#define fopen shutdown_test_fopen
#define fwrite token_test_fwrite
#define fclose token_test_fclose
#define rename token_test_rename
#define OVERLAY_ACCOUNT_TEST
#include "../src/overlay.c"
#undef fopen
#undef fwrite
#undef fclose
#undef rename

#include <assert.h>
#include <stdarg.h>

// Stall inside the production write, not on the shutdown signalling mutex.
static _Atomic int stall_write, write_entered, allow_write, shutdown_done;
static int token_write_fault, token_close_fault, token_rename_fault;
static char token_visible_path[320];
static size_t token_test_fwrite(const void *ptr, size_t size, size_t n, FILE *f)
{
    if (token_visible_path[0]) {
        unsigned char old[8];
        FILE *visible = fopen(token_visible_path, "rb");
        assert(visible && fread(old, 1, sizeof old, visible) == sizeof old);
        assert(fclose(visible) == 0 && !memcmp(old, "OLDTOKEN", 8));
    }
    if (token_write_fault)
        return fwrite(ptr, size, n ? n - 1 : 0, f);
    return fwrite(ptr, size, n, f);
}
static int token_test_fclose(FILE *f)
{
    const int rc = fclose(f);
    return token_close_fault ? EOF : rc;
}
static int token_test_rename(const char *from, const char *to)
{
    if (token_rename_fault) {
        errno = EIO;
        return -1;
    }
    return rename(from, to);
}
static FILE *shutdown_test_fopen(const char *path, const char *mode)
{
    if (stall_write && strstr(path, "/text.tmp")) {
        write_entered = 1;
        while (!allow_write)
            usleep(1000);
    }
    return fopen(path, mode);
}
static void *stalled_writer(void *arg)
{
    (void)write_line_live_to(arg, "live");
    return NULL;
}
static void *stop_during_write(void *arg)
{
    overlay_stop_workers(arg);
    shutdown_done = 1;
    return NULL;
}

static char fake_me[24];
static char fake_token[256];
static int fake_http_status = 200;
static const char *fake_http_body = "[]";
static _Atomic int fake_http_calls = 0;
static char fake_http_last_token[256], fake_http_last_path[128];
static int fake_reset_during_http = 0;
static int fake_long_place = 0;
static void (*fake_msg_sink)(const char *type, cJSON *d, int mention) = NULL;
static int fake_sink_sets = 0;
static void (*fake_http_hook)(void) = NULL;

int console_language(void) { return 1; } // English
void log_printf(const char *fmt, ...)
{
    (void)fmt;
}

void chat_set_message_sink(void (*sink)(const char *type, cJSON *d, int mention))
{
    fake_msg_sink = sink;
    if (sink)
        fake_sink_sets++;
}

char chat_own_status(void) { return 0; }
int chat_me_id(char *out, size_t cap)
{
    if (!fake_me[0])
        return 0;
    snprintf(out, cap, "%s", fake_me);
    return 1;
}

unsigned chat_token(char *out, size_t cap)
{
    snprintf(out, cap, "%s", fake_token);
    return 0;
}

void chat_set_token(const char *token)
{
    snprintf(fake_token, sizeof fake_token, "%s", token);
}

int chat_place_of(const char *channel_id, chat_place *out)
{
    memset(out, 0, sizeof *out);
    if (fake_long_place) {
        memset(out->server, 'S', sizeof out->server - 1);
        memset(out->name, 'C', sizeof out->name - 1);
        return 1;
    }
    snprintf(out->server, sizeof out->server, "Guild");
    snprintf(out->name, sizeof out->name, "chan-%s", channel_id);
    return 1;
}

// R20-17: deterministic paged tree adapter; selection uses production core logic.
int chat_target_page(const char *context, const char *fallback, int offset,
                     chat_target *out, int cap, int *total)
{
    (void)context; (void)fallback;
    *total = 6;
    int n = 0;
    for (int i = offset; i < 6 && n < cap; i++, n++) {
        out[n].readonly = i == 2;
        snprintf(out[n].chan, sizeof out[n].chan, "%d", 800 + i);
        snprintf(out[n].title, sizeof out[n].title, "#chat-%d", i);
        snprintf(out[n].sub, sizeof out[n].sub, "Server");
    }
    return n;
}

int chat_msg_read(cJSON *m, chat_msg *out)
{
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(m, "id"));
    const char *chan = cJSON_GetStringValue(cJSON_GetObjectItem(m, "channel_id"));
    const char *content = cJSON_GetStringValue(cJSON_GetObjectItem(m, "content"));
    if (!id || !chan || !content)
        return 0;
    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", id);
    snprintf(out->channel, sizeof out->channel, "%s", chan);
    snprintf(out->author, sizeof out->author, "99");
    snprintf(out->name, sizeof out->name, "Sender");
    snprintf(out->text, sizeof out->text, "%s", content);
    out->at = 1700000000;
    return 1;
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    (void)method;
    snprintf(fake_http_last_path, sizeof fake_http_last_path, "%s", path);
    (void)json;
    fake_http_calls++;
    snprintf(fake_http_last_token, sizeof fake_http_last_token, "%s", token ? token : "");
    if (fake_reset_during_http) {
        fake_reset_during_http = 0;
        overlay_account_reset();
    }
    if (fake_http_hook) {
        void (*hook)(void) = fake_http_hook;
        fake_http_hook = NULL;
        hook();
    }
    http_response r = {fake_http_status, NULL, 0};
    if (fake_http_body) {
        r.body_len = strlen(fake_http_body);
        r.body = malloc(r.body_len + 1);
        assert(r.body);
        memcpy(r.body, fake_http_body, r.body_len + 1);
    }
    return r;
}

char *chat_message_json(const char *channel, const char *text, const char *nonce,
                        const char *sticker, const char *reply)
{
    (void)channel; (void)nonce; (void)sticker; (void)reply;
    return strdup(text);
}

static void run_fetch(const char *chan, const char *around, uint64_t gen)
{
    fetch_job *job = calloc(1, sizeof *job);
    assert(job);
    snprintf(job->chan, sizeof job->chan, "%s", chan);
    snprintf(job->around, sizeof job->around, "%s", around);
    job->gen = gen;
    pthread_mutex_lock(&chat_mu);
    if (gen == account_gen) {
        job->seq = ++fetch_seq;
        fetch_busy = 1;
        snprintf(fetch_chan, sizeof fetch_chan, "%s", chan);
        snprintf(fetch_around, sizeof fetch_around, "%s", around);
        fetch_nlive = 0;
        fetch_changes_clear();
    }
    pthread_mutex_unlock(&chat_mu);
    fetch_thread(job);
}

static void inject_live_msg_during_fetch(void)
{
    cJSON *ev = cJSON_Parse("{\"id\":\"505\",\"channel_id\":\"910\",\"content\":\"arrived mid-fetch\"}");
    assert(ev);
    on_message("MESSAGE_CREATE", ev, 0);
    cJSON_Delete(ev);
}

static void inject_snapshot_changes(void)
{
    static const char *const events[] = {
        "{\"id\":\"501\",\"channel_id\":\"910\"}",
        "{\"id\":\"502\",\"channel_id\":\"910\",\"content\":\"edited once\"}",
        "{\"id\":\"502\",\"channel_id\":\"910\",\"content\":\"edited twice\"}",
        "{\"id\":\"503\",\"channel_id\":\"910\",\"content\":\"deleted live\"}",
        "{\"id\":\"503\",\"channel_id\":\"910\"}"
    };
    for (size_t i = 0; i < sizeof events / sizeof *events; i++) {
        cJSON *event = cJSON_Parse(events[i]);
        assert(event);
        on_message(i == 0 || i == 4 ? "MESSAGE_DELETE" : i == 3 ? "MESSAGE_CREATE" : "MESSAGE_UPDATE", event, 0);
        cJSON_Delete(event);
    }
    // More deletions than the visible message limit must not evict earlier tombstones.
    for (int i = 0; i < OVERLAY_MSGS + 1; i++) {
        char json[96];
        snprintf(json, sizeof json, "{\"id\":\"%d\",\"channel_id\":\"910\"}", 1000 + i);
        cJSON *event = cJSON_Parse(json);
        assert(event);
        on_message("MESSAGE_DELETE", event, 0);
        cJSON_Delete(event);
    }
}

static void switch_channel_during_fetch(void)
{
    open_chat("920 921");
}

static int fail_create_on_call = 0, create_attempt = 0;
static int fault_thread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg)
{
    if (++create_attempt == fail_create_on_call)
        return EAGAIN;
    return pthread_create(t, attr, fn, arg);
}

static char shutdown_test_dir[128];
static void *test_feed_worker(void *arg)
{
    (void)arg;
    while (!feed_wait_ms(1))
        (void)write_line_live_to(shutdown_test_dir, "3|c1|o|0||0||||||");
    feed_mark_exited(&feed_exited);
    return NULL;
}
static void *test_avatar_worker(void *arg)
{
    (void)arg;
    while (!feed_wait_ms(5)) {}
    feed_mark_exited(&avatar_exited);
    return NULL;
}
static void *test_mentions_worker(void *arg)
{
    (void)arg;
    while (!feed_wait_ms(5)) {}
    feed_mark_exited(&mentions_exited);
    return NULL;
}

static pthread_mutex_t post_gate_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t post_gate_cv = PTHREAD_COND_INITIALIZER;
static int post_gate_blocked = 0, post_gate_entered = 0;
static void block_first_post(void)
{
    pthread_mutex_lock(&post_gate_mu);
    post_gate_entered = 1;
    pthread_cond_broadcast(&post_gate_cv);
    while (post_gate_blocked)
        pthread_cond_wait(&post_gate_cv, &post_gate_mu);
    pthread_mutex_unlock(&post_gate_mu);
}

static int lc_launch_calls, lc_stop_calls, lc_reload_calls, lc_notify_calls;
static int lc_up_state, lc_outdated_state, lc_reload_return, lc_reload_outcome;
static void lc_reset_fakes(int up)
{
    lc_launch_calls = lc_stop_calls = lc_reload_calls = lc_notify_calls = 0;
    lc_up_state = up;
    lc_outdated_state = lc_reload_return = lc_reload_outcome = 0;
}
static uint64_t lc_clock, lc_launch_ms;
static uint64_t lc_fake_clock(void) { return lc_clock; }
static int lc_fake_launch(void) { lc_launch_calls++; lc_clock += lc_launch_ms; return 1; }
static void lc_fake_stop(void) { lc_stop_calls++; }
static int lc_fake_reload(void) { lc_reload_calls++; return lc_reload_return; }
static int lc_fake_reload_result(void)
{
    const int result = lc_reload_outcome;
    lc_reload_outcome = 0;
    return result;
}
static int lc_fake_running(void) { return lc_up_state; }
static int lc_gone_state;
static int lc_fake_gone(void) { return lc_gone_state; }
static int lc_menu_did;
static int lc_fake_menu_did(uint64_t since) { assert(since); return lc_menu_did; }
static int lc_fake_outdated(void) { return lc_outdated_state; }
static int lc_busy; // a game or a call
static int lc_fake_busy(void) { return lc_busy; }
static int lc_give_ups; // the notice that it is not loaded again
static void lc_fake_notify(const char *title, const char *body)
{
    assert(title && body);
    if (strstr(body, "5 seconds"))
        lc_notify_calls++;
    else
        lc_give_ups++;
}
static int mn_launches, mn_count, mn_gave_up, mn_launch_ok;
static int mn_launch(void) { mn_launches++; return mn_launch_ok; }
static int mn_unproven(void) { return mn_count; }
static int mn_clear_fails;
static int mn_clear(void) { if (mn_clear_fails) return 0; mn_count = 0; return 1; }
static void mn_give_up(void) { mn_gave_up++; }
static int mn_absent, mn_ended;
static int mn_installed(void) { return !mn_absent; }
static int mn_gone(void) { return mn_ended; }
static int mn_old, mn_reloads, mn_reload_fails, mn_loading_notes, mn_update_notes;
static int mn_outdated(void) { return mn_old; }
static int mn_reload(void) { mn_reloads++; return mn_reload_fails ? -1 : 0; }
static void mn_notify(const char *title, const char *body)
{
    assert(title && body);
    if (strstr(body, "5 seconds"))
        mn_update_notes++;
    else
        mn_loading_notes++;
}
static const menu_lifecycle_ops mn_ops = {mn_launch, mn_unproven, mn_clear, mn_installed, mn_gone, mn_give_up,
                                          mn_outdated, mn_reload, mn_notify};
// The menu in the home screen is from before an update, and the overlay does not reload it.
static void menu_updates_itself(void)
{
    menu_lifecycle m = {0};
    mn_ended = mn_count = 0;
    mn_launch_ok = mn_old = 1;
    mn_launches = mn_loading_notes = mn_update_notes = mn_reloads = 0;
    menu_lifecycle_step(&m, 1000, 1, 1, 1, &mn_ops); // the overlay goes first
    assert(mn_update_notes == 0);
    menu_lifecycle_step(&m, 3000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 7000, 1, 1, 0, &mn_ops);
    assert(mn_update_notes == 1 && mn_reloads == 0);
    for (uint64_t t = 7500; t < 7900; t += 100) // the sign-in page opens within the 5 s: put off
        menu_lifecycle_step(&m, t, 1, 1, 2, &mn_ops);
    assert(!m.reload_at && mn_reloads == 0);
    menu_lifecycle signed_in = m;
    menu_lifecycle_step(&signed_in, 400000, 1, 1, 0, &mn_ops);
    assert(mn_update_notes == 2 && mn_reloads == 0);
    menu_lifecycle_step(&signed_in, 405000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 1);
    mn_update_notes = mn_reloads = 0;
    menu_lifecycle_step(&m, 3000, 1, 1, 0, &mn_ops);
    mn_reload_fails = 1; // the overlay is just loading
    menu_lifecycle_step(&m, 8000, 1, 1, 0, &mn_ops);
    mn_reload_fails = 0;
    menu_lifecycle_step(&m, 10000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 1);
    menu_lifecycle_step(&m, 18000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 2);
    // It went: said once, when the home screen is back, then loaded.
    menu_lifecycle_step(&m, 20000, 1, 0, 1, &mn_ops);
    assert(mn_loading_notes == 0);
    mn_ended = 55;
    menu_lifecycle_step(&m, 28000, 1, 0, 1, &mn_ops);
    assert(mn_loading_notes == 0);
    menu_lifecycle_step(&m, 30000, 1, 0, 1, &mn_ops); // it is back, the overlay is not
    assert(mn_loading_notes == 1);
    menu_lifecycle_step(&m, 50000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 52000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 65000, 1, 0, 0, &mn_ops);
    assert(mn_loading_notes == 1 && mn_launches == 1);
    // Still not the right one (its build could not be noted): never a second reload.
    menu_lifecycle_step(&m, 70000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 90000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 2 && mn_update_notes == 1);
    mn_ended = 0;
    // Its lock could not be read for a moment: nothing is said, and the reload still comes.
    m = (menu_lifecycle){0};
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 3000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 5000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 7000, 1, 1, 0, &mn_ops);
    assert(mn_loading_notes == 1 && mn_update_notes == 2 && mn_reloads == 3);
    // The home screen restarted by itself before that: the new one is not reloaded.
    m = (menu_lifecycle){0};
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    mn_ended = 56;
    menu_lifecycle_step(&m, 3000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 18000, 1, 0, 0, &mn_ops);
    mn_ended = 0;
    menu_lifecycle_step(&m, 21000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 40000, 1, 1, 0, &mn_ops);
    assert(mn_loading_notes == 2 && mn_update_notes == 3 && mn_reloads == 3);
    // Sent by this core: right, even when that could not be noted.
    m = (menu_lifecycle){0};
    menu_lifecycle_step(&m, 1000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 16000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 20000, 1, 1, 0, &mn_ops);
    assert(m.checked && mn_update_notes == 3);
    mn_reloads = 2;
    mn_update_notes = mn_loading_notes = 1;
    // The app's files are not there yet: asked again. The right menu stays.
    m = (menu_lifecycle){0};
    mn_old = -1;
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    assert(!m.checked);
    mn_old = 0;
    menu_lifecycle_step(&m, 3000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 9000, 1, 1, 0, &mn_ops);
    assert(m.checked && mn_reloads == 2 && mn_update_notes == 1);
    // The first load of a console says nothing, and neither does one that is given up.
    m = (menu_lifecycle){0};
    menu_lifecycle_step(&m, 1000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 16000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 20000, 1, 1, 0, &mn_ops);
    mn_count = 2;
    mn_ended = 60;
    menu_lifecycle_step(&m, 22000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 32000, 1, 0, 0, &mn_ops);
    assert(mn_loading_notes == 1);
    mn_count = 0; // a reload that was asked for lifted the limit: now it comes, and that is said
    menu_lifecycle_step(&m, 34000, 1, 0, 1, &mn_ops);
    menu_lifecycle_step(&m, 36000, 1, 0, 1, &mn_ops);
    assert(!m.lost_at && mn_loading_notes == 2);
    // Its lock stays unreadable, but the home screen runs: nothing is said until that has ended.
    m = (menu_lifecycle){0};
    mn_ended = 0;
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 3000, 1, 0, 1, &mn_ops);
    menu_lifecycle_step(&m, 13000, 1, 0, 1, &mn_ops);
    menu_lifecycle_step(&m, 15000, 1, 0, 1, &mn_ops);
    assert(mn_loading_notes == 2);
    mn_ended = 61;
    menu_lifecycle_step(&m, 17000, 1, 0, 1, &mn_ops);
    menu_lifecycle_step(&m, 19000, 1, 0, 1, &mn_ops);
    assert(mn_loading_notes == 3);
    mn_ended = 0;
    // The reload began but failed, and the old menu is still there: one more, with its notice, then none.
    m = (menu_lifecycle){0};
    mn_old = 1;
    mn_reloads = mn_update_notes = 0;
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 7000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 1 && mn_update_notes == 1);
    menu_lifecycle_step(&m, 9000, 1, 1, 1, &mn_ops); // under way
    menu_lifecycle_step(&m, 17000, 1, 1, 1, &mn_ops);
    assert(mn_reloads == 1 && mn_update_notes == 1);
    menu_lifecycle_step(&m, 19000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 1 && mn_update_notes == 2);
    menu_lifecycle_step(&m, 23000, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 1);
    for (uint64_t t = 25000; t < 200000; t += 2000)
        menu_lifecycle_step(&m, t, 1, 1, 0, &mn_ops);
    assert(mn_reloads == 2 && mn_update_notes == 2);
    mn_reloads = 2;
    // Turned off while its reload was due: none.
    m = (menu_lifecycle){0};
    mn_count = 0;
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 3000, 0, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 9000, 0, 1, 0, &mn_ops);
    assert(mn_reloads == 2);
    mn_old = mn_count = 0;
}
static void menu_loads_itself(void)
{
    menu_lifecycle m = {0};
    mn_launch_ok = 1;
    // Waits for the overlay, then for the system UI to settle; loads once.
    menu_lifecycle_step(&m, 1000, 1, 0, 1, &mn_ops);
    menu_lifecycle_step(&m, 60000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 74000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 0);
    menu_lifecycle_step(&m, 75000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 77000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 1);
    mn_count = 1; // its loader counted
    menu_lifecycle_step(&m, 79000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 108000, 1, 1, 0, &mn_ops);
    assert(mn_count == 1);
    menu_lifecycle_step(&m, 109000, 1, 1, 0, &mn_ops);
    assert(mn_count == 0 && mn_launches == 1); // it stayed
    // The home screen started again: back after it settled, no reload asked for.
    menu_lifecycle_step(&m, 200000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 215000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 2);
    // Refused every time (this home screen had one): further and further apart.
    for (uint64_t t = 217000; t < 215000 + 60000 * 7; t += 2000)
        menu_lifecycle_step(&m, t, 1, 0, 0, &mn_ops);
    assert(mn_launches == 4);
    // A new home screen does not wait for that: it settles, and gets its own tries.
    mn_ended = 100;
    menu_lifecycle_step(&m, 636000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 650000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 4);
    menu_lifecycle_step(&m, 651000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 5 && m.tries == 1);
    menu_lifecycle_step(&m, 670000, 1, 0, 0, &mn_ops); // the same end is not a new one
    assert(mn_launches == 5);
    mn_ended = 0;
    // Its worker runs but the menu does not: that load was not a good one.
    m = (menu_lifecycle){0};
    mn_count = mn_absent = 1;
    menu_lifecycle_step(&m, 1000, 1, 1, 0, &mn_ops);
    menu_lifecycle_step(&m, 90000, 1, 1, 0, &mn_ops);
    assert(mn_count == 1 && !m.proven);
    mn_absent = 0;
    menu_lifecycle_step(&m, 92000, 1, 1, 0, &mn_ops);
    assert(mn_count == 0 && m.proven);
    // An upload that failed did not load anything: again in 10 s.
    m = (menu_lifecycle){0};
    mn_launches = mn_launch_ok = 0;
    for (uint64_t t = 1000; t <= 26000; t += 1000)
        menu_lifecycle_step(&m, t, 1, 0, 0, &mn_ops);
    assert(mn_launches == 2);
    // A core that started again waits for the overlay: that proves nothing about the menu. And a
    // count that could not be cleared is cleared later.
    m = (menu_lifecycle){0};
    mn_count = 1;
    menu_lifecycle_step(&m, 1000, 1, 1, 1, &mn_ops);
    menu_lifecycle_step(&m, 3000, 1, 1, 1, &mn_ops);
    assert(mn_count == 1);
    mn_clear_fails = 1;
    menu_lifecycle_step(&m, 31000, 1, 1, 0, &mn_ops);
    assert(mn_count == 1 && !m.proven);
    mn_clear_fails = 0;
    menu_lifecycle_step(&m, 33000, 1, 1, 0, &mn_ops);
    assert(mn_count == 0 && m.proven);
    // Two loads that never stayed, also across a restart of the console: no third one.
    m = (menu_lifecycle){0};
    mn_launches = 0;
    mn_count = 2;
    menu_lifecycle_step(&m, 1000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 16000, 1, 0, 0, &mn_ops);
    assert(mn_launches == 0 && mn_gave_up == 1);
    // Off, then on again: a new try.
    menu_lifecycle_step(&m, 18000, 0, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 20000, 1, 0, 0, &mn_ops);
    menu_lifecycle_step(&m, 35000, 1, 0, 0, &mn_ops);
    assert(mn_count == 0 && mn_launches == 1 && mn_gave_up == 1);
}
static const overlay_lifecycle_ops lc_ops = {
    .launch = lc_fake_launch,
    .stop_service = lc_fake_stop,
    .reload = lc_fake_reload,
    .reload_result = lc_fake_reload_result,
    .running = lc_fake_running,
    .outdated = lc_fake_outdated,
    .notify = lc_fake_notify,
    .gone = lc_fake_gone,
    .menu_did = lc_fake_menu_did,
};

static int picture_asked;
static int picture_later(const char *text, int style, const char *key)
{
    picture_asked++;
    assert(!strcmp(text, "എടാ വാ") && style == TEXT_CHAT && strlen(key) == 16);
    return 0;
}
static int picture_now(const char *text, int style, const char *key)
{
    (void)text, (void)style, (void)key;
    return 1;
}

int main(void)
{
    // 1. User A signs in, opens a channel, receives a live mention, fetches messages & inbox mentions.
    snprintf(fake_me, sizeof fake_me, "1001");
    snprintf(fake_token, sizeof fake_token, "tokA");
    overlay_note_channel("500");
    open_chat("600 601");
    assert(strcmp(app_chan, "500") == 0);
    assert(strcmp(open_chan, "600") == 0 && strcmp(open_focus, "601") == 0);
    // Explicit overlay selection survives app navigation and all call transitions.
    const char *target, *around;
    overlay_note_channel("501");
    chat_call_channel_locked("700");
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "600") && !strcmp(around, "601"));
    chat_call_channel_locked("");
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "600"));
    open_chat("602 0"); // Chat-list Open chat (no focused message).
    chat_call_channel_locked("701");
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "602"));
    chat_back();
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "701") && !around[0]);
    chat_call_channel_locked("");
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "501"));
    // R20-16: reader requests reject malformed/oversized IDs and can be retired.
    read_mention("901");assert(!strcmp(chat_state.reader_id, "901"));
    read_mention("bad/id");read_mention("123456789012345678901234");
    assert(!strcmp(chat_state.reader_id, "901"));
    read_mention("0");assert(!chat_state.reader_id[0]);
    chat_state.unseen = 2;read_mention("901");assert(!chat_state.unseen);
    open_chat("600 601");assert(!chat_state.reader_id[0]);chat_back();
    // R20-17: only advertised destinations select; choice survives app/call changes.
    targets_page(0);
    assert(chat_state.ntargets == 4 && chat_state.target_total == 6 && chat_state.targets_loaded);
    pick_target("999"); assert(!open_chan[0]);
    pick_target("802");assert(!open_chan[0]); // read-only row cannot become a send target
    pick_target("801");
    assert(!strcmp(open_chan, "801") && !open_focus[0]);
    overlay_note_channel("501");chat_call_channel_locked("702");
    current_chat_target_locked(&target, &around);
    assert(!strcmp(target, "801") && !around[0]);
    targets_page(4);
    assert(chat_state.ntargets == 2 && chat_state.target_offset == 4);
    pick_target("800"); assert(!strcmp(open_chan, "801")); // not on displayed page
    pick_target("805"); assert(!strcmp(open_chan, "805") && !open_focus[0]);
    targets_page(100);
    assert(chat_state.target_offset == 4 && chat_state.ntargets == 2);
    const int page_revision = chat_state.target_rev;
    targets_page(-4);targets_page(1);assert(chat_state.target_rev == page_revision);
    pick_target("");pick_target("bad/id");pick_target("123456789012345678901234");
    assert(!strcmp(open_chan, "805"));
    snprintf(chat_chan, sizeof chat_chan, "805");snprintf(loaded_focus, sizeof loaded_focus, "901");
    read_mention("901");pick_target("805");
    assert(!open_focus[0] && !strcmp(loaded_focus, "901") && !chat_state.reader_id[0]);
    current_chat_target_locked(&target, &around);
    assert(strcmp(around, loaded_focus)); // production chat_tick must fetch latest again
    read_mention("901");chat_back();assert(!chat_state.reader_id[0]);
    current_chat_target_locked(&target, &around);assert(!strcmp(target, "702"));
    chat_call_channel_locked("");
    open_chat("600 601");

    chat_place destination = {0};
    snprintf(destination.name, sizeof destination.name, "General");
    char destination_title[72];
    chat_destination_title(destination_title, sizeof destination_title, &destination, "700");
    assert(!strcmp(destination_title, "#General"));
    destination.voice = 1;
    chat_destination_title(destination_title, sizeof destination_title, &destination, "700");
    assert(!strcmp(destination_title, "General (voice)"));
    chat_destination_title(destination_title, sizeof destination_title, NULL, "700");
    assert(!strcmp(destination_title, "Channel 700"));

    // Overlong 24-digit ids must be rejected rather than truncated.
    open_chat("123456789012345678901234 601");
    open_chat("600 123456789012345678901234");
    assert(strcmp(open_chan, "600") == 0 && strcmp(open_focus, "601") == 0);
    // Max-length server + channel names must fit in overlay_mention.place without truncation.
    fake_long_place = 1;
    chat_msg long_m;
    overlay_mention long_men;
    memset(&long_m, 0, sizeof long_m);
    snprintf(long_m.id, sizeof long_m.id, "99");
    snprintf(long_m.channel, sizeof long_m.channel, "999");
    to_mention(&long_m, &long_men);
    assert(strlen(long_men.place) == 63 + 4 + 1 + 63);
    fake_long_place = 0;

    fake_http_status = 200;
    fake_http_body = "[{\"id\":\"11\",\"channel_id\":\"600\",\"content\":\"user A secret\"}]";
    fetch_busy = 1;
    const uint64_t gen_a = account_gen;
    run_fetch("600", "601", gen_a);
    assert(fetch_busy == 0);
    assert(strcmp(chat_chan, "600") == 0 && strcmp(loaded_focus, "601") == 0);
    assert(chat_state.nmsg == 1 && strcmp(chat_state.msgs[0].text, "user A secret") == 0);

    cJSON *live = cJSON_Parse("{\"id\":\"12\",\"channel_id\":\"600\",\"content\":\"user A live ping\"}");
    assert(live);
    on_message("MESSAGE_CREATE", live, 1);
    cJSON_Delete(live);
    assert(chat_state.nmsg == 2 && chat_state.nmen == 1 && chat_state.unseen == 1);
    // An edited mention shows its new text; a deleted one goes, wherever its chat is.
    live = cJSON_Parse("{\"id\":\"19\",\"channel_id\":\"640\",\"content\":\"ping with a typo\"}");
    on_message("MESSAGE_CREATE", live, 1);
    cJSON_Delete(live);
    assert(chat_state.nmen == 2 && chat_state.unseen == 2);
    live = cJSON_Parse("{\"id\":\"19\",\"channel_id\":\"640\",\"content\":\"ping\",\"author\":{\"id\":\"7\"}}");
    on_message("MESSAGE_UPDATE", live, 0);
    int at = strcmp(chat_state.men[0].id, "19") ? 1 : 0;
    assert(!strcmp(chat_state.men[at].text, "ping"));
    on_message("MESSAGE_DELETE", live, 0);
    cJSON_Delete(live);
    assert(chat_state.nmen == 1 && chat_state.unseen == 1 && strcmp(chat_state.men[0].id, "19"));
    // Seen, then a newer one within the same second: the newer one is the unseen one, also once the seen one goes.
    const overlay_chat before = chat_state;
    chat_state.unseen = 0;
    live = cJSON_Parse("{\"id\":\"19\",\"channel_id\":\"640\",\"content\":\"ping\"}");
    on_message("MESSAGE_CREATE", live, 1);
    cJSON_Delete(live);
    assert(chat_state.nmen == 2 && chat_state.unseen == 1 && !strcmp(chat_state.men[0].id, "19"));
    live = cJSON_Parse("{\"id\":\"12\",\"channel_id\":\"600\"}");
    on_message("MESSAGE_DELETE", live, 0);
    cJSON_Delete(live);
    assert(chat_state.nmen == 1 && chat_state.unseen == 1);
    chat_state = before;
    // The only unseen one goes: the older ones have been seen, so no badge.
    snprintf(chat_state.men[1].id, sizeof chat_state.men[1].id, "10");
    chat_state.nmen = 2;
    live = cJSON_Parse("{\"id\":\"12\",\"channel_id\":\"600\"}");
    on_message("MESSAGE_DELETE", live, 0);
    cJSON_Delete(live);
    assert(chat_state.nmen == 1 && chat_state.unseen == 0);

    fake_http_body = "[{\"id\":\"13\",\"channel_id\":\"600\",\"content\":\"user A inbox mention\"}]";
    uint64_t checked = 0;
    assert(mentions_step(&checked) == 1 && checked == gen_a);
    assert(chat_state.nmen == 2 && strcmp(fake_http_last_token, "tokA") == 0);
    // Already fetched for User A: repeated poll does not re-hit HTTP.
    const int calls_after_a = fake_http_calls;
    assert(mentions_step(&checked) == 1 && fake_http_calls == calls_after_a);

    // A new gateway session: the open chat is loaded again.
    fetch_busy = 1;
    const uint64_t seq_before = fetch_seq;
    on_message("READY", NULL, 0);
    assert(!chat_chan[0] && !fetch_busy && fetch_seq != seq_before && !strcmp(open_chan, "600"));
    run_fetch("600", "601", gen_a);
    assert(!strcmp(chat_chan, "600"));

    // 2. Console switches user: overlay_account_reset() clears all User A state & bumps rev/gen.
    const int rev_before = open_rev;
    const int revision_before_reset = chat_state.target_rev;
    overlay_account_reset();
    assert(chat_state.target_rev != revision_before_reset && chat_state.account_epoch > 0);
    assert(!chat_state.targets_loaded && !chat_state.reader_id[0]);
    assert(account_gen == gen_a + 1);
    assert(open_rev == rev_before + 1);
    assert(chat_state.nmsg == 0 && chat_state.nmen == 0 && chat_state.unseen == 0);
    assert(chat_chan[0] == 0 && loaded_focus[0] == 0);
    assert(app_chan[0] == 0 && open_chan[0] == 0 && open_focus[0] == 0);
    assert(fail_chan[0] == 0 && fail_at == 0 && fetch_busy == 0);

    // Controller handback can block before chat_reset(): the old identity and inbox remain,
    // but neither mentions polling nor a new-generation call-channel job may use its token.
    assert(fake_token[0] == 0 && strcmp(fake_me, "1001") == 0);
    const int calls_before_handback = fake_http_calls;
    assert(mentions_step(&checked) == 0);
    run_fetch("600", "", account_gen);
    assert(fake_http_calls == calls_before_handback);
    assert(chat_state.nmsg == 0 && chat_state.nmen == 0 && chat_chan[0] == 0);
    assert(mentions_done_gen != account_gen);

    // 3. Stale in-flight fetch jobs from User A (both success and error) must be discarded and
    //    must not clear User B's fetch_busy or populate User B's state.
    chat_set_token("tokB-pending");
    fetch_busy = 1;
    fake_http_status = 200;
    fake_http_body = "[{\"id\":\"14\",\"channel_id\":\"600\",\"content\":\"stale user A leak\"}]";
    run_fetch("600", "", gen_a);
    assert(fetch_busy == 1);
    assert(chat_state.nmsg == 0 && chat_chan[0] == 0);

    fake_http_status = 500;
    fake_http_body = "";
    run_fetch("600", "", gen_a);
    assert(fetch_busy == 1 && fail_chan[0] == 0);
    fetch_busy = 0;

    // 4. An inbox mentions fetch interrupted mid-HTTP by another user switch must discard its
    //    results and leave mentions un-fetched for the new generation.
    fake_http_status = 200;
    fake_http_body = "[{\"id\":\"15\",\"channel_id\":\"700\",\"content\":\"stale mention mid-switch\"}]";
    chat_set_token("tok-interrupted");
    fake_reset_during_http = 1;
    assert(mentions_step(&checked) == 0);
    assert(chat_state.nmen == 0);
    assert(mentions_done_gen != account_gen);

    // 5. User B signs in: mentions fetch runs again for User B and sees only User B's mentions.
    snprintf(fake_me, sizeof fake_me, "2002");
    snprintf(fake_token, sizeof fake_token, "tokB");
    fake_http_body = "[{\"id\":\"21\",\"channel_id\":\"800\",\"content\":\"user B mention\"}]";
    const uint64_t gen_b = account_gen;
    assert(mentions_step(&checked) == 1 && checked == gen_b);
    assert(strcmp(fake_http_last_token, "tokB") == 0);
    assert(chat_state.nmen == 1 && strcmp(chat_state.men[0].id, "21") == 0 &&
           strcmp(chat_state.men[0].text, "user B mention") == 0);

    // Already fetched for User B, then restartable again after another switch.
    const int calls_after_b = fake_http_calls;
    assert(mentions_step(&checked) == 1 && fake_http_calls == calls_after_b);
    overlay_account_reset();
    assert(chat_state.nmen == 0 && mentions_done_gen != account_gen);

    // A queued message from A cannot be admitted with B's token.
    snprintf(fake_token, sizeof fake_token, "tokA");
    outgoing *pending = outgoing_new("600", "A secret");
    assert(pending);
    overlay_account_reset();
    snprintf(fake_token, sizeof fake_token, "tokB");
    const int posts = fake_http_calls;
    post_thread(pending);
    assert(fake_http_calls == posts);
    pending = outgoing_new("800", "B message");
    assert(pending);
    // Change the live credential without changing generation: the worker must
    // still use the credential captured when this message was queued.
    snprintf(fake_token, sizeof fake_token, "tokC");
    post_thread(pending);
    assert(fake_http_calls == posts + 1 && strcmp(fake_http_last_token, "tokB") == 0);

    // Outbox destination remains authoritative even if fallback changes before POST.
    send_text("bound message", "800");
    assert(post_count == 1);
    pending = post_q[post_head];
    post_count = post_head = 0;
    overlay_note_channel("999");
    chat_call_channel_locked("998");
    post_thread(pending);
    assert(!strcmp(fake_http_last_path, "/channels/800/messages"));
    const int bound_posts = fake_http_calls;
    send_text("no implicit call target", "");
    assert(fake_http_calls == bound_posts && post_count == 0);
    assert(strstr(chat_state.send_error, "no destination"));
    fake_http_status = 403;
    post_thread(outgoing_new("800", "rejected"));
    assert(strstr(chat_state.send_error, "HTTP 403") && strstr(chat_state.send_error, "800"));
    char error_feed[OVERLAY_FEED_MAX];
    overlay_chat_feed(error_feed, sizeof error_feed, &chat_state, 0);
    assert(strstr(error_feed, "Send failed: HTTP 403 (channel 800)"));

    // A text the console has no letters for is sent as its picture's name once that is ready.
    static overlay_chat scripts = {.nmsg = 2};
    snprintf(scripts.msgs[0].id, sizeof scripts.msgs[0].id, "1");
    snprintf(scripts.msgs[0].name, sizeof scripts.msgs[0].name, "Mira");
    snprintf(scripts.msgs[0].text, sizeof scripts.msgs[0].text, "എടാ വാ");
    snprintf(scripts.msgs[1].id, sizeof scripts.msgs[1].id, "2");
    snprintf(scripts.msgs[1].name, sizeof scripts.msgs[1].name, "\x1f" "0123456789abcdef");
    snprintf(scripts.msgs[1].text, sizeof scripts.msgs[1].text, "Привет 你好 สวัสดี مرحبا 안녕 日本 🎮");
    text_picture = picture_later;
    overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0);
    assert(strstr(error_feed, "എടാ വാ") && picture_asked == 1 && !strchr(error_feed, TEXT_PICTURE_MARK));
    text_picture = picture_now;
    overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0);
    char key[TEXT_PICTURE_KEY], other[TEXT_PICTURE_KEY], field[24];
    assert(text_picture_key("എടാ വാ", TEXT_CHAT, key) && text_picture_key("എടാ വാ", TEXT_MENTION, other) && strcmp(key, other));
    snprintf(field, sizeof field, "\t%c%s\n", TEXT_PICTURE_MARK, key);
    assert(strstr(error_feed, field) && strstr(error_feed, "Mira") && strstr(error_feed, "Привет 你好 สวัสดี مرحبا 안녕 日本 🎮"));
    // The open mention: its lines' pictures, nothing while they are drawn, its text when they cannot be.
    scripts.nmen = 1;
    snprintf(scripts.men[0].id, sizeof scripts.men[0].id, "901");
    snprintf(scripts.men[0].text, sizeof scripts.men[0].text, "രാത്രി\n9 മണിക്ക്");
    snprintf(scripts.reader_id, sizeof scripts.reader_id, "901");
    reader_pictures = reader_ready;
    assert(overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0) > 0 && !strstr(error_feed, "\nB\t"));
    assert(!strcmp(reader_page.text, "രാത്രി 9 മണിക്ക്") && !reader_page.state);
    snprintf(kept[3].key, sizeof kept[3].key, "0123456789abcdef"); // gitleaks:allow, a made-up picture name
    kept[3].width = 1;
    snprintf(reader_page.lines, sizeof reader_page.lines, "\x1f" "0123456789abcdef" "\x1f" "0123456789abcdef");
    reader_page.state = 1;
    overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0);
    assert(strstr(error_feed, "\nB\t901\t\x1f" "0123456789abcdef" "\x1f" "0123456789abcdef\n") && kept[3].used == kept_clock);
    kept[3].key[0] = 0; // it made way for others: drawn again
    overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0);
    assert(!strstr(error_feed, "\nB\t") && !reader_page.state);
    reader_page.state = -1;
    overlay_chat_feed(error_feed, sizeof error_feed, &scripts, 0);
    assert(strstr(error_feed, "\nB\t901\tരാത്രി 9 മണിക്ക്\n"));
    reader_pictures = NULL;
    // Names in the call and the rooms, and on the state line for the card and the call's title.
    static overlay_chat names = {.rooms_loaded = 1, .nrooms = 3, .room_total = 3, .room_live = 3, .call = {.channel = "77", .count = 1}};
    snprintf(names.call.server, sizeof names.call.server, "Server");
    snprintf(names.call.name, sizeof names.call.name, "രാത്രി");
    snprintf(names.call.people[0].person.id, sizeof names.call.people[0].person.id, "5");
    snprintf(names.call.people[0].person.name, sizeof names.call.people[0].person.name, "അഭി");
    const char *const in_room[] = {"You, Mira, You, അഭി", "അഭി", "You, Theo"};
    for (int i = 0; i < 3; i++) {
        chat_room *r = names.rooms + i;
        snprintf(r->guild, sizeof r->guild, "1");
        snprintf(r->chan, sizeof r->chan, "%d", 10 + i);
        snprintf(r->server, sizeof r->server, "%s", i ? "Server" : "സെർവർ");
        snprintf(r->name, sizeof r->name, "%s", i ? "Room" : "മുറി");
        snprintf(r->names, sizeof r->names, "%s", in_room[i]);
        r->count = i ? 3 : 5;
        r->you = i == 0;
    }
    assert(overlay_chat_feed(error_feed, sizeof error_feed, &names, 0) > 0);
    char keys[6][TEXT_PICTURE_KEY], want[200];
    assert(text_picture_key("രാത്രി", TEXT_ROOM, keys[0]) && text_picture_key("അഭി", TEXT_PERSON, keys[1]) &&
           text_picture_key("സെർവർ", TEXT_SERVER, keys[2]) && text_picture_key("മുറി", TEXT_ROOM, keys[3]) &&
           text_picture_key(TEXT_PICTURE_LTR "Mira" TEXT_PICTURE_LTR ", You" TEXT_PICTURE_LTR ", അഭി" TEXT_PICTURE_LTR " +2", TEXT_PEOPLE, keys[4]) && text_picture_key(TEXT_PICTURE_LTR "അഭി", TEXT_PEOPLE, keys[5]));
    snprintf(want, sizeof want, "\tServer\t\x1f%s\nU\t5\t\t\x1f%s\t", keys[0], keys[1]);
    assert(strstr(error_feed, want));
    snprintf(want, sizeof want, "\nR\t1\t10\t5\t\x1f%s\t\x1f%s\tYou, \x1f%s\n", keys[2], keys[3], keys[4]);
    assert(strstr(error_feed, want));
    snprintf(want, sizeof want, "\nR\t1\t11\t3\tServer\tRoom\t\x1f%s\n", keys[5]);
    assert(strstr(error_feed, want) && strstr(error_feed, "\tRoom\t You, Theo\n"));
    const overlay_headset no_headset = {0};
    overlay_person two[2] = {{.id = "5", .name = "അഭി", .flag = 't'}, {.id = "6", .name = "Mi|ra", .flag = '-'}};
    overlay_line(error_feed, sizeof error_feed, 'c', 'o', 1, "", 0, "മുറി", "1:00", "", "", &no_headset, two, 2, "");
    assert(text_picture_key("മുറി", TEXT_CALL, keys[0]) && text_picture_key("അഭി", TEXT_CARD, keys[1]));
    snprintf(want, sizeof want, "|0|\x1f%s|1:00|", keys[0]);
    assert(strstr(error_feed, want));
    snprintf(want, sizeof want, "|5~~\x1f%s~t,6~~Mi ra~-", keys[1]);
    assert(strstr(error_feed, want));
    text_picture = NULL;
    overlay_line(error_feed, sizeof error_feed, 'c', 'o', 1, "", 0, "മുറി", "1:00", "", "", &no_headset, two, 2, "");
    assert(strstr(error_feed, "|മുറി|") && strstr(error_feed, "~അഭി~t"));
    fake_http_status = 0;
    post_thread(outgoing_new("800", "transport failure"));
    assert(strstr(chat_state.send_error, "request failed"));
    overlay_account_reset();
    snprintf(fake_token, sizeof fake_token, "tokB");
    fake_http_status = 201;
    post_thread(outgoing_new("800", "created"));
    assert(!chat_state.send_error[0]);
    fake_http_status = 200;

    // No signed-in token: neither enqueue nor worker admission may POST.
    fake_token[0] = 0;
    const int unauth_posts = fake_http_calls;
    assert(outgoing_new("800", "unsigned message") == NULL);
    snprintf(fake_token, sizeof fake_token, "tokB");
    pending = outgoing_new("800", "empty worker token");
    assert(pending);
    pending->token[0] = 0;
    post_thread(pending);
    assert(fake_http_calls == unauth_posts);

    // Silence unused-function warnings for static command helpers under -Werror.
    chat_back();
    mentions_seen();

    // 6. R8-10: REST fetch merges live gateway messages arriving during the fetch instead of dropping them.
    {
        overlay_account_reset();
        snprintf(fake_token, sizeof fake_token, "tokM");
        overlay_note_channel("910");
        const uint64_t gen = account_gen;
        // Case A: channel 910 not yet loaded; message arrives into fetch_live while fetch is in flight.
        pthread_mutex_lock(&chat_mu);
        fetch_busy = 1;
        fetch_seq++;
        snprintf(fetch_chan, sizeof fetch_chan, "910");
        fetch_around[0] = 0;
        fetch_nlive = 0;
        const uint64_t seq = fetch_seq;
        pthread_mutex_unlock(&chat_mu);
        fake_http_status = 200;
        fake_http_body = "[{\"id\":\"502\",\"channel_id\":\"910\",\"content\":\"rest newer\"},"
                         "{\"id\":\"501\",\"channel_id\":\"910\",\"content\":\"rest older\"}]";
        fake_http_hook = inject_live_msg_during_fetch;
        fetch_job *job = calloc(1, sizeof *job);
        assert(job);
        snprintf(job->chan, sizeof job->chan, "910");
        job->gen = gen;
        job->seq = seq;
        fetch_thread(job);
        assert(fetch_busy == 0 && strcmp(chat_chan, "910") == 0);
        assert(chat_state.nmsg == 3);
        assert(strcmp(chat_state.msgs[0].id, "501") == 0 &&
               strcmp(chat_state.msgs[1].id, "502") == 0 &&
               strcmp(chat_state.msgs[2].id, "505") == 0);
        // Case B: channel 910 already loaded with newer live message 506; another REST fetch preserves 506.
        cJSON *ev2 = cJSON_Parse("{\"id\":\"506\",\"channel_id\":\"910\",\"content\":\"live 506\"}");
        assert(ev2);
        on_message("MESSAGE_CREATE", ev2, 0);
        cJSON_Delete(ev2);
        run_fetch("910", "", gen);
        assert(chat_state.nmsg == 4 && strcmp(chat_state.msgs[3].id, "506") == 0);
    }

    // R19-18/19: edits and deletes survive latest, already-loaded, and focused REST snapshots.
    for (int mode = 0; mode < 3; mode++) {
        overlay_account_reset();
        snprintf(fake_token, sizeof fake_token, "tokChanges");
        overlay_note_channel("910");
        if (mode == 1) {
            snprintf(chat_chan, sizeof chat_chan, "910");
            overlay_msg old = {.id = "501", .text = "old"};
            overlay_msg_add(&chat_state, &old);
        } else if (mode == 2)
            open_chat("910 502");
        fake_http_status = 200;
        fake_http_body = "[{\"id\":\"503\",\"channel_id\":\"910\",\"content\":\"stale deleted\"},"
                         "{\"id\":\"502\",\"channel_id\":\"910\",\"content\":\"stale text\"},"
                         "{\"id\":\"501\",\"channel_id\":\"910\",\"content\":\"deleted snapshot\"}]";
        fake_http_hook = inject_snapshot_changes;
        run_fetch("910", mode == 2 ? "502" : "", account_gen);
        assert(chat_state.nmsg == 1 && !strcmp(chat_state.msgs[0].id, "502"));
        assert(!strcmp(chat_state.msgs[0].text, "edited twice"));
        assert(!fetch_changes && !fetch_changes_failed && !fetch_busy);
    }

    pthread_mutex_lock(&chat_mu);
    fetch_change_record("501", NULL);
    fetch_change_record("502", "old account edit");
    pthread_mutex_unlock(&chat_mu);
    overlay_account_reset();
    assert(!fetch_changes && !fetch_changes_failed);

    // 7. R8-16: same-account channel/focus change while fetch is in flight discards stale response.
    {
        overlay_account_reset();
        snprintf(fake_token, sizeof fake_token, "tokS");
        open_chat("910 911");
        const uint64_t gen = account_gen;
        fake_http_status = 200;
        fake_http_body = "[{\"id\":\"601\",\"channel_id\":\"910\",\"content\":\"stale chan 910\"}]";
        fake_http_hook = switch_channel_during_fetch; // switches open_chan to "920", open_focus to "921"
        fetch_busy = 1;
        run_fetch("910", "911", gen);
        assert(fetch_busy == 0);
        assert(chat_state.nmsg == 0 && chat_chan[0] == 0 && loaded_focus[0] == 0);
        // Same-account failed fetch for stale selection must not poison fail_chan either.
        fake_http_status = 500;
        fake_http_body = "";
        fetch_busy = 1;
        run_fetch("910", "911", gen);
        assert(fetch_busy == 0 && fail_chan[0] == 0);
    }

    // 8. R8-6 (partial): overlay_read_command enforces exact size, EOF, magic and NUL-termination.
    {
        char cmd_tmpl[] = "/tmp/overlay-cmd-XXXXXX";
        int fd = mkstemp(cmd_tmpl);
        assert(fd >= 0);
        close(fd);
        overlay_command c = {.signature = OVERLAY_MAGIC, .seq = 42, .text = "mute"};
        FILE *f = fopen(cmd_tmpl, "wb");
        assert(f && fwrite(&c, 1, sizeof c, f) == sizeof c && fclose(f) == 0);
        char out[48] = "";
        assert(overlay_read_command(cmd_tmpl, out, sizeof out) == 42 && strcmp(out, "mute") == 0);
        // Trailing byte fails EOF check.
        f = fopen(cmd_tmpl, "ab");
        assert(f && fputc('X', f) == 'X' && fclose(f) == 0);
        assert(overlay_read_command(cmd_tmpl, out, sizeof out) == 0);
        // Non-NUL-terminated text fails validation.
        memset(c.text, 'A', sizeof c.text);
        f = fopen(cmd_tmpl, "wb");
        assert(f && fwrite(&c, 1, sizeof c, f) == sizeof c && fclose(f) == 0);
        assert(overlay_read_command(cmd_tmpl, out, sizeof out) == 0);
        unlink(cmd_tmpl);
    }

    // 9. R8-9: status.bin freshness handles permitted future timestamps without uint64 underflow.
    {
        assert(overlay_status_fresh(10000, 10000) == 1);
        assert(overlay_status_fresh(10500, 10000) == 1); // +500 ms ahead: permitted
        assert(overlay_status_fresh(11000, 10000) == 1); // +1000 ms boundary: permitted
        assert(overlay_status_fresh(11001, 10000) == 0); // > +1000 ms ahead: rejected
        assert(overlay_status_fresh(7001, 10000) == 1);  // 2999 ms old: fresh
        assert(overlay_status_fresh(7000, 10000) == 0);  // 3000 ms old: stale
        char st_tmpl[] = "/tmp/overlay-status-XXXXXX";
        int fd = mkstemp(st_tmpl);
        assert(fd >= 0);
        close(fd);
        struct { uint64_t signature, token, at_ms, updates; int32_t state; } st = {
            OVERLAY_MAGIC, 1, 20500, 5, 2
        };
        FILE *f = fopen(st_tmpl, "wb");
        assert(f && fwrite(&st, 1, sizeof st, f) == sizeof st && fclose(f) == 0);
        status_last_ok = 0;
        assert(running_at(st_tmpl, 20000) == 1); // +500 ms future timestamp accepted
        st.at_ms = 17000;
        f = fopen(st_tmpl, "wb");
        assert(f && fwrite(&st, 1, sizeof st, f) == sizeof st && fclose(f) == 0);
        assert(running_at(st_tmpl, 20000) == 0); // 3000 ms stale rejected
        unlink(st_tmpl);
    }

    // 10. R8-18: failed thread creation unwinds partial workers and does not register message sink.
    {
        char dir[] = "/tmp/overlay-start-fault-XXXXXX";
        assert(mkdtemp(dir));
        snprintf(shutdown_test_dir, sizeof shutdown_test_dir, "%s", dir);
        assert(write_line_live_to("", "unsafe") == -1);
        assert(write_line_unlocked("", "unsafe") == -1);
        overlay_thread_create = fault_thread_create;
        for (int fail_at_call = 1; fail_at_call <= 4; fail_at_call++) {
            fail_create_on_call = fail_at_call;
            create_attempt = 0;
            fake_msg_sink = NULL;
            fake_sink_sets = 0;
            assert(overlay_start_workers(test_feed_worker, test_avatar_worker, test_mentions_worker) == -1);
            assert(fake_msg_sink == NULL && fake_sink_sets == 0);
            assert(!feed_started && !post_started && !avatar_started && !mentions_started);
            pthread_mutex_lock(&feed_mu);
            const int feed_done = fail_at_call <= 1 || feed_exited;
            const int avatar_done = fail_at_call <= 3 || avatar_exited;
            pthread_mutex_unlock(&feed_mu);
            pthread_mutex_lock(&post_mu);
            const int post_done = fail_at_call <= 2 || post_exited;
            pthread_mutex_unlock(&post_mu);
            assert(feed_done && avatar_done && post_done);
        }
        char text[256];
        snprintf(text, sizeof text, "%s/text.bin", shutdown_test_dir);
        unlink(text);
        assert(rmdir(shutdown_test_dir) == 0);
        shutdown_test_dir[0] = 0;
        overlay_thread_create = pthread_create;
        fail_create_on_call = 0;
    }

    // 11. R8-7 & R8-8: bounded single-worker POST queue and synchronized shutdown drain + IDLE_LINE.
    {
        char dir_tmpl[] = "/tmp/overlay-shut-XXXXXX";
        assert(mkdtemp(dir_tmpl));
        snprintf(shutdown_test_dir, sizeof shutdown_test_dir, "%s", dir_tmpl);
        fake_msg_sink = NULL;
        fake_sink_sets = 0;
        assert(overlay_start_workers(test_feed_worker, test_avatar_worker, test_mentions_worker) == 0);
        assert(fake_msg_sink == on_message && fake_sink_sets == 1);

        // R8-7: block the single post_worker on the 1st message, fill all 16 queue slots, verify 17th drops.
        snprintf(fake_token, sizeof fake_token, "tokQ");
        fake_http_status = 200;
        fake_http_body = "{}";
        post_gate_blocked = 1;
        post_gate_entered = 0;
        fake_http_hook = block_first_post;
        const int posts_before = fake_http_calls;
        assert(outgoing_enqueue(outgoing_new("800", "first")) == 0);
        pthread_mutex_lock(&post_gate_mu);
        struct timespec checkpoint_deadline;
        clock_gettime(CLOCK_REALTIME, &checkpoint_deadline);
        checkpoint_deadline.tv_sec += 2;
        int checkpoint_rc = 0;
        while (!post_gate_entered && checkpoint_rc == 0)
            checkpoint_rc = pthread_cond_timedwait(&post_gate_cv, &post_gate_mu, &checkpoint_deadline);
        const int checkpoint_entered = post_gate_entered;
        if (!checkpoint_entered) {
            post_gate_blocked = 0;
            pthread_cond_broadcast(&post_gate_cv);
        }
        pthread_mutex_unlock(&post_gate_mu);
        if (!checkpoint_entered)
            overlay_stop_workers(shutdown_test_dir);
        assert(checkpoint_entered);
        for (int i = 0; i < OVERLAY_POST_Q_CAP; i++)
            assert(outgoing_enqueue(outgoing_new("800", "queued")) == 0);
        // Queue is full: next message is cleanly dropped (returns -1) instead of spawning a thread.
        assert(outgoing_enqueue(outgoing_new("800", "overflow")) == -1);
        assert(strstr(chat_state.send_error, "queue full"));
        // Account reset drops stale queued items immediately.
        overlay_account_reset();
        assert(!chat_state.send_error[0]);
        pthread_mutex_lock(&post_mu);
        assert(post_count == 0);
        pthread_mutex_unlock(&post_mu);
        // Unblock the single worker so it finishes the 1st POST cleanly.
        pthread_mutex_lock(&post_gate_mu);
        post_gate_blocked = 0;
        pthread_cond_broadcast(&post_gate_cv);
        pthread_mutex_unlock(&post_gate_mu);
        // Enqueue one fresh message and let the worker deliver it.
        snprintf(fake_token, sizeof fake_token, "tokQ2");
        assert(outgoing_enqueue(outgoing_new("800", "fresh")) == 0);
        for (int i = 0; i < 100 && fake_http_calls < posts_before + 2; i++)
            usleep(10000);
        assert(fake_http_calls == posts_before + 2);

        // R8-8: shutdown drains feed/avatar/mentions/post workers and publishes IDLE_LINE without race.
        overlay_stop_workers(shutdown_test_dir);
        assert(!feed_started && !post_started && !avatar_started && !mentions_started);
        assert(write_line_live_to(shutdown_test_dir, "3|c9|o|0||0||||||") == -1);
        char text_path[256];
        assert(snprintf(text_path, sizeof text_path, "%s/text.bin", shutdown_test_dir) < (int)sizeof text_path);
        FILE *f = fopen(text_path, "rb");
        assert(f);
        char content[64] = "";
        const size_t got = fread(content, 1, sizeof content - 1, f);
        fclose(f);
        content[got] = 0;
        assert(strcmp(content, IDLE_LINE) == 0);
        unlink(text_path);
        rmdir(shutdown_test_dir);
    }

    // Shutdown must finish despite a live file write stalled past the 2 s deadline.
    // Keep the registered sink: chat_dispatch reads/calls it without synchronization.
    {
        char dir[] = "/tmp/overlay-write-stall-XXXXXX";
        assert(mkdtemp(dir));
        feed_quitting = 0;
        stall_write = 1; write_entered = allow_write = shutdown_done = 0;
        fake_msg_sink = on_message;
        pthread_t writer, stopper;
        assert(!pthread_create(&writer, NULL, stalled_writer, dir));
        const uint64_t entry_deadline = mono_ms() + 2000;
        while (!write_entered && mono_ms() < entry_deadline)
            usleep(1000);
        const int entered = write_entered;
        if (!entered) {
            allow_write = 1;
            pthread_join(writer, NULL);
            assert(entered);
        }
        const uint64_t began = mono_ms();
        assert(!pthread_create(&stopper, NULL, stop_during_write, dir));
        while (!shutdown_done && mono_ms() - began < 2600)
            usleep(1000);
        const int bounded = shutdown_done;
        // Always unblock and join before asserting, including against the unfixed code.
        allow_write = 1;
        assert(!pthread_join(writer, NULL) && !pthread_join(stopper, NULL));
        const uint64_t idle_deadline = mono_ms() + 2000;
        int pending;
        do {
            pthread_mutex_lock(&feed_mu);
            pending = idle_pending;
            pthread_mutex_unlock(&feed_mu);
            if (pending) usleep(1000);
        } while (pending && mono_ms() < idle_deadline);
        assert(!pending);
        stall_write = 0;
        assert(bounded && feed_quitting);
        assert(fake_msg_sink == on_message);
        assert(write_line_live_to(dir, "late") == -1);
        cJSON *event = cJSON_Parse("{\"id\":\"20\",\"channel_id\":\"600\",\"content\":\"after shutdown\"}");
        assert(event);fake_msg_sink("MESSAGE_CREATE", event, 0);cJSON_Delete(event);
        char text[256];
        assert(snprintf(text, sizeof text, "%s/text.bin", dir) < (int)sizeof text);
        unlink(text);rmdir(dir);
    }

    // R19-20: even the final IDLE write may stall; its copied path outlives shutdown.
    {
        char dir[] = "/tmp/overlay-idle-stall-XXXXXX";
        assert(mkdtemp(dir));
        char text_path[256];
        snprintf(text_path, sizeof text_path, "%s/text.bin", dir);
        feed_quitting = 0;
        stall_write = 1; write_entered = allow_write = shutdown_done = 0;
        pthread_t stopper;
        const uint64_t began = mono_ms();
        assert(!pthread_create(&stopper, NULL, stop_during_write, dir));
        while (!write_entered && mono_ms() - began < 2000)
            usleep(1000);
        const int entered = write_entered;
        while (!shutdown_done && mono_ms() - began < 2600)
            usleep(1000);
        const int bounded = shutdown_done;
        pthread_mutex_lock(&feed_mu);
        const int was_pending = idle_pending;
        pthread_mutex_unlock(&feed_mu);
        const int restart_rejected = was_pending &&
            overlay_start_workers(test_feed_worker, test_avatar_worker, test_mentions_worker) == -1;
        if (bounded)
            memset(dir, 'X', strlen(dir));
        allow_write = 1;
        assert(!pthread_join(stopper, NULL));
        const uint64_t deadline = mono_ms() + 2000;
        int pending;
        do {
            pthread_mutex_lock(&feed_mu);
            pending = idle_pending;
            pthread_mutex_unlock(&feed_mu);
            if (pending) usleep(1000);
        } while (pending && mono_ms() < deadline);
        stall_write = 0;
        assert(entered && bounded && was_pending && restart_rejected && !pending);
        FILE *f = fopen(text_path, "rb");
        char content[64] = "";
        assert(f && fread(content, 1, sizeof content - 1, f) == strlen(IDLE_LINE));
        assert(!fclose(f) && !strcmp(content, IDLE_LINE));
        assert(!unlink(text_path));
        *strrchr(text_path, '/') = 0;
        assert(!rmdir(text_path));
    }

    menu_loads_itself();
    menu_updates_itself();
    {   // The home screen restarted by itself: the overlay is loaded again, without another reload.
        const uint64_t gen = account_gen;
        lc_reset_fakes(1);
        overlay_lifecycle lc = {.started = 1000, .launched = 1};
        lc_gone_state = 55;
        overlay_lifecycle_step(&lc, 9000, gen, 1, 1, 1, 0, &lc_ops); // its last beat still counts
        assert(!lc.gone && lc.launched);
        lc_up_state = 0;
        for (uint64_t t = 10000; t < 25000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 0); // the system UI settles first
        overlay_lifecycle_step(&lc, 25000, gen, 1, 1, 0, 0, &lc_ops);
        for (uint64_t t = 26000; t < 90000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);
        lc_gone_state = 56; // and the next one too
        for (uint64_t t = 90000; t < 110000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 2 && lc_reload_calls == 0);
        // Off: not loaded. On again in the new home screen: loaded, no reload needed for it.
        lc = (overlay_lifecycle){.started = 1000, .stopped_gen = gen};
        lc_reset_fakes(0);
        overlay_lifecycle_step(&lc, 200000, gen, 0, 1, 0, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 205000, gen, 1, 1, 0, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 209000, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0);
        // Loaded by a core before this one: the same.
        lc = (overlay_lifecycle){.started = 300000};
        lc_reset_fakes(1);
        lc_gone_state = 0;
        overlay_lifecycle_step(&lc, 300000, gen, 1, 1, 1, 0, &lc_ops);
        assert(!lc.launched);
        lc_gone_state = 57;
        lc_up_state = 0;
        for (uint64_t t = 301000; t < 316000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 0);
        overlay_lifecycle_step(&lc, 316000, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0);
        // It restarts while our reload is due: that reload is not needed any more.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1, .auto_reloaded = 1, .reload_at = 405000, .reload_toggle_gen = gen};
        lc_reset_fakes(0);
        lc_gone_state = 58;
        for (uint64_t t = 401000; t < 430000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && !lc.stopped_gen);
        // Even while its last beat still counts.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1, .auto_reloaded = 1, .reload_at = 503000};
        lc_reset_fakes(1);
        lc_outdated_state = 1;
        lc_gone_state = 59;
        for (uint64_t t = 501000; t < 505000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 1, 0, &lc_ops);
        lc_up_state = 0;
        // Off and on again meanwhile: the new home screen still gets its time.
        overlay_lifecycle_step(&lc, 505000, gen, 0, 1, 0, 0, &lc_ops);
        for (uint64_t t = 506000; t < 516000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 0 && lc_reload_calls == 0);
        overlay_lifecycle_step(&lc, 516000, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0);
        lc_outdated_state = 0;
        // It takes the home screen down each time: two loads, one notice, then only when asked.
        lc = (overlay_lifecycle){.started = 1000};
        lc_reset_fakes(0);
        lc_gone_state = lc_give_ups = 0;
        uint64_t t = 600000;
        for (int end = 0; end < 3; end++) {
            for (const uint64_t to = t + 25000; t < to; t += 1000)
                overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
            lc_gone_state = 70 + end;
        }
        assert(lc_launch_calls == 2 && lc_give_ups == 1 && lc_reload_calls == 0);
        for (const uint64_t to = t + 200000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 2 && lc_give_ups == 1);
        overlay_lifecycle off = lc; // off and on: a new try
        overlay_lifecycle_step(&off, t, gen, 0, 1, 0, 0, &lc_ops);
        for (uint64_t u = t + 1000; u < t + 10000; u += 1000)
            overlay_lifecycle_step(&off, u, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 3 && !off.quick_ends);
        overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 1, &lc_ops); // and so is Reload overlay
        assert(!lc.quick_ends);
        // The menu's doing does not count: that one has its own limit.
        lc = (overlay_lifecycle){.started = 1000};
        lc_reset_fakes(0);
        lc_menu_did = 1;
        for (int end = 0; end < 3; end++) {
            for (const uint64_t to = t + 25000; t < to; t += 1000)
                overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
            lc_gone_state = 80 + end;
        }
        assert(lc_launch_calls == 3 && lc_give_ups == 1);
        // The end came at 58 s, and its last beat counts until after the minute: still a quick one.
        lc_menu_did = 0;
        lc = (overlay_lifecycle){.started = 1000, .launched = 1, .loaded_at = t, .quick_ends = 1};
        lc_reset_fakes(1);
        lc_gone_state = 84;
        overlay_lifecycle_step(&lc, t + 58000, gen, 1, 1, 1, 0, &lc_ops);
        assert(lc.quick_ends == 2 && lc_give_ups == 2);
        // Sending it took 5 s, and the end came 57 s after that: quick too.
        lc = (overlay_lifecycle){.started = 1000, .quick_ends = 1, .down_since = t - 10000};
        lc_reset_fakes(0);
        lc_gone_state = 0;
        overlay_lifecycle_ops slow = lc_ops;
        slow.clock = lc_fake_clock;
        lc_clock = t;
        lc_launch_ms = 5000;
        overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &slow);
        lc_launch_ms = 0;
        assert(lc_launch_calls == 1);
        lc_gone_state = 86;
        overlay_lifecycle_step(&lc, t + 62000, gen, 1, 1, 0, 0, &slow);
        assert(lc.quick_ends == 2 && lc_give_ups == 3);
        lc_give_ups = 1;
        // Switched off while only that last beat still counts, and on again: loaded, without a reload.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        lc_reset_fakes(1);
        lc_gone_state = 85;
        overlay_lifecycle_step(&lc, t, gen, 0, 1, 1, 0, &lc_ops);
        overlay_lifecycle_step(&lc, t + 1500, gen, 0, 1, 1, 0, &lc_ops);
        lc_up_state = 0;
        for (const uint64_t to = t + 40000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t + 3000, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);
        // Ten good minutes after a quick end: loaded again, and the count starts over.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1, .loaded_at = t, .quick_ends = 1};
        lc_reset_fakes(0);
        lc_gone_state = 90;
        t += 600000;
        for (const uint64_t to = t + 20000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && !lc.quick_ends && lc_give_ups == 1);
        // A reload of ours is not that.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        lc_reset_fakes(0);
        overlay_lifecycle_step(&lc, 210000, gen, 1, 1, 0, 1, &lc_ops);
        assert(!lc.gone && lc.launched);
        lc_gone_state = 0;
    }
    // The sign-in page, however long it is open: no loader and no reload under the PS5's browser. After it all goes as
    // at a start, once and with the notice; for an overlay that is not there and for one of an older build.
    for (int older = 0; older < 2; older++) {
        const uint64_t gen = account_gen;
        lc_reset_fakes(older);
        lc_outdated_state = older;
        overlay_lifecycle lc = {.started = 1000, .hold = 1};
        uint64_t t = 1000;
        for (; t < 400000; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, older, 0, &lc_ops);
        assert(!lc_launch_calls && !lc_reload_calls && !lc_notify_calls);
        lc.hold = 0;
        for (const uint64_t to = t + 10000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, older, 0, &lc_ops);
        assert(lc_launch_calls == !older && lc_notify_calls == older && lc_reload_calls == older); // the loader gets 10 s
        for (const uint64_t to = t + 90000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, older, 0, &lc_ops);
        assert(lc_launch_calls == !older && lc_notify_calls == 1 && lc_reload_calls == 1);
        // Signed in and at once into a game or a call: it waits for the end of that, also in its last 5 s.
        lc = (overlay_lifecycle){.started = 1000};
        lc_reset_fakes(1);
        lc_outdated_state = 1;
        for (t = 1000; t < 100000; t += 1000) {
            lc.hold = overlay_hold(&lc, t, t < 90000, lc_fake_busy);
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 1, 0, &lc_ops);
            if (lc_notify_calls)
                lc_busy = 1;
        }
        for (; t < 900000; t += 1000) {
            lc.hold = overlay_hold(&lc, t, 0, lc_fake_busy);
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 1, 0, &lc_ops);
        }
        assert(!lc_reload_calls && lc_notify_calls == 1);
        lc_busy = 0;
        for (; t < 1100000; t += 1000) {
            lc.hold = overlay_hold(&lc, t, 0, lc_fake_busy);
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 1, 0, &lc_ops);
        }
        assert(lc_reload_calls == 1 && lc_notify_calls == 2 && !lc.held);
        // With nothing loaded yet: the overlay is loaded in the call, and only the reload it may need waits.
        lc = (overlay_lifecycle){.started = 1000};
        lc_reset_fakes(0);
        lc_busy = 1;
        for (t = 1000; t < 400000; t += 1000) {
            lc.hold = overlay_hold(&lc, t, t < 90000, lc_fake_busy);
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
            assert(!lc_launch_calls || t >= 93000);
        }
        assert(lc_launch_calls == 1 && !lc_reload_calls && !lc_notify_calls);
        lc_busy = 0;
        for (; t < 500000; t += 1000) {
            lc.hold = overlay_hold(&lc, t, 0, lc_fake_busy);
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        }
        assert(lc_launch_calls == 1 && lc_reload_calls == 1 && lc_notify_calls == 1);
        // Not for who was signed in from the start, not later, and not for what is asked for in Settings.
        lc_busy = 1;
        lc = (overlay_lifecycle){.started = t};
        assert(!overlay_hold(&lc, t, 0, lc_fake_busy));
        lc.held = 1;
        assert(overlay_hold(&lc, t, 0, lc_fake_busy));
        lc.stopped_gen = gen;
        assert(!overlay_hold(&lc, t, 0, lc_fake_busy));
        lc.stopped_gen = 0;
        assert(!overlay_hold(&lc, t + 60000, 0, lc_fake_busy) && !lc.held);
        lc_busy = 0;
        // A sign-in long after the start asks for no reload.
        lc = (overlay_lifecycle){.started = 1000, .launched = 1, .hold = 1};
        lc_reset_fakes(older);
        lc_outdated_state = older;
        for (const uint64_t to = t + 20000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, older, 0, &lc_ops);
        lc.hold = 0;
        for (const uint64_t to = t + 90000; t < to; t += 1000)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, older, 0, &lc_ops);
        assert(!lc_reload_calls && !lc_notify_calls);
        // Turned on again in Settings, and a sign-in within the 5 s: put off, too, and said again.
        lc = (overlay_lifecycle){.started = 1000, .stopped_gen = gen};
        lc_reset_fakes(0);
        overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc.reload_at && lc_notify_calls == 1);
        lc.hold = 1;
        for (const uint64_t to = t + 20000; (t += 1000) < to;)
            overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(!lc_reload_calls && !lc_launch_calls && lc.started == 1000);
        lc.hold = 0;
        overlay_lifecycle_step(&lc, t, gen, 1, 1, 0, 0, &lc_ops);
        assert(!lc_reload_calls && lc_notify_calls == 2);
        overlay_lifecycle_step(&lc, t + 5000, gen, 1, 1, 0, 0, &lc_ops);
        assert(lc_reload_calls == 1);
        t += 6000;
    }

    // 12. R14-11: toggle-off keeps stop_service(); toggle-on after a stop in the same ShellUI
    //     session calls the 5 s reload path once; first enable, startup, and account switch do not.
    {
        const uint64_t gen = account_gen;

        // First enable (was never running/stopped) launches normally and never auto-reloads.
        lc_reset_fakes(0);
        overlay_lifecycle lc = {.started = 1000};
        overlay_lifecycle_step(&lc, 1000, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 2500, gen, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_stop_calls == 0 && lc_launch_calls == 0 && lc_reload_calls == 0 && lc_notify_calls == 0);
        overlay_lifecycle_step(&lc, 5000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);
        overlay_lifecycle_step(&lc, 16000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 35000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);

        // Startup (enabled at boot with autoload=0) launches once and never auto-reloads.
        lc_reset_fakes(0);
        lc = (overlay_lifecycle){.started = 1000};
        overlay_lifecycle_step(&lc, 1000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 4200, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 20000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 35000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);

        // Off-then-on after a stop in the same session calls stop_service(), notifies, and reloads once.
        lc_reset_fakes(1);
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        overlay_lifecycle_step(&lc, 10000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 11000, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 11800, gen, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_stop_calls == 0);
        overlay_lifecycle_step(&lc, 12200, gen, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_stop_calls == 1 && lc_reload_calls == 0 && lc_notify_calls == 0);
        lc_up_state = 0;
        overlay_lifecycle_step(&lc, 12400, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 13000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 0 && lc_launch_calls == 0);
        overlay_lifecycle_step(&lc, 17800, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 0 && lc_launch_calls == 0);
        overlay_lifecycle_step(&lc, 18000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 1 && lc_launch_calls == 0);
        // Does not re-trigger reload or launch on subsequent ticks if worker stays down.
        overlay_lifecycle_step(&lc, 25000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 45000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 1 && lc_launch_calls == 0);

        // Toggling off during the 5 s countdown cancels it; re-enabling still reloads once.
        lc_reset_fakes(1);
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        overlay_lifecycle_step(&lc, 2000, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 3200, gen, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_stop_calls == 1);
        lc_up_state = 0;
        overlay_lifecycle_step(&lc, 3400, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 4000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 0);
        overlay_lifecycle_step(&lc, 6000, gen, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 10000, gen, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_reload_calls == 0);
        overlay_lifecycle_step(&lc, 11000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 16000, gen, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 2 && lc_reload_calls == 1);

        // Account switch after a stop (or during an armed countdown) does not auto-reload.
        lc_reset_fakes(1);
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        const uint64_t gen_user_a = account_gen;
        overlay_lifecycle_step(&lc, 2000, gen_user_a, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 3200, gen_user_a, 0, 0, lc_up_state, 0, &lc_ops);
        assert(lc_stop_calls == 1);
        lc_up_state = 0;
        overlay_lifecycle_step(&lc, 3400, gen_user_a, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_account_reset();
        const uint64_t gen_user_b = account_gen;
        assert(gen_user_b != gen_user_a);
        overlay_lifecycle_step(&lc, 4000, gen_user_b, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 10000, gen_user_b, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 25000, gen_user_b, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_reload_calls == 0 && lc_notify_calls == 0);

        lc_reset_fakes(1);
        lc = (overlay_lifecycle){.started = 1000, .launched = 1};
        const uint64_t gen_c1 = account_gen;
        overlay_lifecycle_step(&lc, 2000, gen_c1, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 3200, gen_c1, 0, 0, lc_up_state, 0, &lc_ops);
        lc_up_state = 0;
        overlay_lifecycle_step(&lc, 3400, gen_c1, 0, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 4000, gen_c1, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_notify_calls == 1 && lc_reload_calls == 0);
        overlay_account_reset();
        const uint64_t gen_c2 = account_gen;
        overlay_lifecycle_step(&lc, 6000, gen_c2, 1, 0, lc_up_state, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 10000, gen_c2, 1, 0, lc_up_state, 0, &lc_ops);
        assert(lc_reload_calls == 0);
        assert(lc_launch_calls == 1 && lc.launched && !lc.reload_at && !lc.reload_toggle_gen);
    }

    // R17-7/R19-21: reload admission never counts as startup; failure restores paced eligibility.
    {
        const uint64_t gen = account_gen;
        lc_reset_fakes(0);
        overlay_lifecycle lc = {.started = 1000};
        overlay_lifecycle_step(&lc, 1000, gen, 1, 0, 0, 1, &lc_ops);
        overlay_lifecycle_step(&lc, 7000, gen, 1, 0, 0, 1, &lc_ops);
        assert(!lc.launched && !lc_launch_calls);
        lc_reload_outcome = -1;
        overlay_lifecycle_step(&lc, 8000, gen, 1, 0, 0, 0, &lc_ops);
        overlay_lifecycle_step(&lc, 17999, gen, 1, 0, 0, 0, &lc_ops);
        assert(!lc_launch_calls && !lc.launched && !lc.auto_reloaded);
        overlay_lifecycle_step(&lc, 18000, gen, 1, 0, 0, 0, &lc_ops);
        assert(lc_launch_calls == 1 && lc.launched);

        // Both failed admission and asynchronous failure retry the toggle reload after pacing.
        for (int async = 0; async < 2; async++) {
            lc_reset_fakes(0);
            lc = (overlay_lifecycle){.started = 1000, .stopped_gen = gen};
            overlay_lifecycle_step(&lc, 2000, gen, 1, 0, 0, 0, &lc_ops);
            lc_reload_return = async ? 0 : -1;
            overlay_lifecycle_step(&lc, 7000, gen, 1, 0, 0, 0, &lc_ops);
            if (async) {
                overlay_lifecycle_step(&lc, 8000, gen, 1, 0, 0, 1, &lc_ops);
                lc_reload_outcome = -1;
                overlay_lifecycle_step(&lc, 9000, gen, 1, 0, 0, 0, &lc_ops);
            } else {
                // Thread-create failure is returned immediately and reported again as an outcome.
                lc_reload_outcome = -1;
                overlay_lifecycle_step(&lc, 8000, gen, 1, 0, 0, 0, &lc_ops);
            }
            const uint64_t retry = lc.launch_retry_at;
            assert(!lc.launched && !lc.auto_reloaded && lc.stopped_gen == gen);
            overlay_lifecycle_step(&lc, retry - 1, gen, 1, 0, 0, 0, &lc_ops);
            assert(lc_notify_calls == 1 && lc_reload_calls == 1 && !lc_launch_calls);
            lc_reload_return = 0;
            overlay_lifecycle_step(&lc, retry, gen, 1, 0, 0, 0, &lc_ops);
            overlay_lifecycle_step(&lc, retry + 5000, gen, 1, 0, 0, 0, &lc_ops);
            assert(lc_notify_calls == 2 && lc_reload_calls == 2 && !lc_launch_calls);
            lc_reload_outcome = 1;
            overlay_lifecycle_step(&lc, retry + 6000, gen, 1, 0, 1, 0, &lc_ops);
            assert(lc.launched && !lc.reload_toggle_gen);
        }
    }

    // R8-13: avatar components cannot escape cache paths or alter CDN URL structure.
    {
        chat_person who = {.id = "123456789", .avatar = "a_0123abcd"};
        char stem[64];
        assert(avatar_key(&who, stem, sizeof stem) && !strcmp(stem, "123456789_a_0123abcd"));
        who.avatar[0] = 0;
        assert(avatar_key(&who, stem, sizeof stem) && !strncmp(stem, "123456789_e", 11));
        static const char *const bad[] = {"../escape", "a/b", "a\\b", "a?b", "a#b", "a%b", "a.b", "a|b"};
        for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
            snprintf(who.avatar, sizeof who.avatar, "%s", bad[i]);
            assert(!avatar_key(&who, stem, sizeof stem) && !stem[0]);
        }
        who.avatar[0] = 0;
        snprintf(who.id, sizeof who.id, "../123");
        assert(!avatar_key(&who, stem, sizeof stem) && !stem[0]);
        who.id[0] = 0;
        assert(!avatar_key(&who, stem, sizeof stem));
        memset(who.id, '1', sizeof who.id);
        assert(!avatar_key(&who, stem, sizeof stem));
        snprintf(who.id, sizeof who.id, "123");
        memset(who.avatar, 'a', sizeof who.avatar);
        assert(!avatar_key(&who, stem, sizeof stem));
        who.avatar[0] = 0;
        assert(!avatar_key(&who, stem, 2) && !stem[0]);
    }

    // R8-13: only a complete, closed token replaces the old stop file.
    {
        char dir[] = "/tmp/overlay-stop-token-XXXXXX";
        assert(mkdtemp(dir));
        char request_path[320], stop_path[320], tmp[320];
        snprintf(request_path, sizeof request_path, "%s/request.bin", dir);
        snprintf(stop_path, sizeof stop_path, "%s/stop.bin", dir);
        snprintf(tmp, sizeof tmp, "%s/stop.bin.tmp", dir);
        unsigned char request[24] = {0};
        memcpy(request + 16, "NEWTOKEN", 8);
        FILE *f = fopen(request_path, "wb");
        assert(f && fwrite(request, 1, sizeof request, f) == sizeof request && !fclose(f));
        f = fopen(stop_path, "wb");
        assert(f && fwrite("OLDTOKEN", 1, 8, f) == 8 && !fclose(f));
        snprintf(token_visible_path, sizeof token_visible_path, "%s", stop_path);
        for (int fault = 0; fault < 3; fault++) {
            token_write_fault = fault == 0;
            token_close_fault = fault == 1;
            token_rename_fault = fault == 2;
            assert(stop_service_at(dir) == -1);
            assert(access(tmp, F_OK) == -1);
        }
        token_write_fault = token_close_fault = token_rename_fault = 0;
        assert(stop_service_at(dir) == 0);
        token_visible_path[0] = 0;
        unsigned char token[9] = {0};
        f = fopen(stop_path, "rb");
        assert(f && fread(token, 1, sizeof token, f) == 8 && !memcmp(token, "NEWTOKEN", 8));
        assert(!fclose(f));
        f = fopen(request_path, "wb");
        assert(f && fwrite(request, 1, sizeof request - 1, f) == sizeof request - 1 && !fclose(f));
        assert(stop_service_at(dir) == -1);
        assert(!unlink(request_path) && !unlink(stop_path) && !rmdir(dir));
    }

    // R12-3: FIFOs at overlay runtime file paths must fail immediately without blocking.
    {
        char fdir[] = "/tmp/overlay-fifo-XXXXXX";
        assert(mkdtemp(fdir));
        char fifo[256];
        snprintf(fifo, sizeof fifo, "%s/runtime.bin", fdir);
        assert(mkfifo(fifo, 0600) == 0);
        char cmd_text[64], out_text[64], out_chan[32];
        alarm(2);
        assert(overlay_read_command(fifo, cmd_text, sizeof cmd_text) == 0);
        assert(overlay_read_outbox(fifo, out_text, sizeof out_text, out_chan, sizeof out_chan) == 0);
        pthread_mutex_lock(&status_mu);
        status_last_ok = 0;
        pthread_mutex_unlock(&status_mu);
        assert(running_at(fifo, 5000) == 0);
        alarm(0);
        assert(unlink(fifo) == 0 && rmdir(fdir) == 0);
    }

    {
        char parent[] = "/tmp/overlay-legacy-parent-XXXXXX";
        char worker[] = "/tmp/overlay-legacy-worker-XXXXXX";
        int p = mkstemp(parent), w = mkstemp(worker);
        assert(p >= 0 && w >= 0);
        assert(!legacy_running_at(parent, worker));
        assert(!flock(p, LOCK_EX | LOCK_NB));
        assert(legacy_running_at(parent, worker));
        close(p);
        assert(!flock(w, LOCK_EX | LOCK_NB));
        assert(legacy_running_at(parent, worker));
        close(w);
        assert(!legacy_running_at(parent, worker));
        unlink(parent); unlink(worker);
        assert(!legacy_running_at(parent, worker));
    }
    puts("overlay account reset, fetch merge/selection, cmd EOF, status freshness, bounded post queue and worker lifecycle passed");
    return 0;
}
