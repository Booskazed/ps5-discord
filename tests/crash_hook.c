// SPDX-License-Identifier: AGPL-3.0-or-later
#define main crash_core_main
#define usb_headset_rescue crash_usb_rescue
#define bc_rescue_controller crash_controller_rescue
#define stream_golive lifecycle_stream_golive
#define bc_stop_user_changed lifecycle_bc_stop_user_changed
#define gateway_switch lifecycle_gateway_switch
#define gateway_switching lifecycle_gateway_switching
#define chat_token lifecycle_chat_token
#define http_request lifecycle_http_request
// end_calls' teardown, recorded in order (R14-7, R14-12).
#define voice_leave_deferred teardown_voice_leave
#define cv_stop teardown_cv_stop
#define cv_shutdown teardown_cv_shutdown
#define vau_usb_release teardown_vau_usb_release
#define stream_stop teardown_stream_stop
#define bc_stop teardown_bc_stop
#define cv_holds_controller teardown_cv_holds_controller
#define bc_holds_controller teardown_bc_holds_controller
#define bc_state teardown_bc_state
#define voice_wait_stopped teardown_voice_wait
#define stream_wait_stopped teardown_stream_wait
#define log_flush teardown_log_flush
#define voice_mute_shutdown teardown_voice_mute_shutdown
#define usb_headset_shutdown teardown_usb_shutdown
#define hs_shutdown teardown_hs_shutdown
#define ga_tv_unmute teardown_ga_tv_unmute
#define overlay_shutdown teardown_overlay_shutdown
#define data_token_forget test_token_forget
#define session_load account_session_load
#define session_save account_session_save
#define remote_auth_login account_remote_auth_login
#define link_auth_login account_link_auth_login
#define link_auth_confirm account_link_auth_confirm
#define gateway_run account_gateway_run
#define link_auth_end account_link_auth_end
#define console_effective_user account_effective_user
#define console_user_poll account_user_poll
#define chat_me_id account_chat_me_id
#define log_printf account_log_printf
#define web_leaving account_web_leaving
#define REFUSED_WAIT_S 1
#define tls_global_init startup_tls_init
#define tls_random startup_tls_random
#define core_key_make startup_core_key_make
#define voice_init startup_voice_init
#define cv_init startup_cv_init
#define rp_init startup_rp_init
#define hs_init startup_hs_init
#define usb_headset_init startup_usb_init
#define ga_tv_start startup_ga_start
#define overlay_init startup_overlay_init
#define stream_init startup_stream_init
#include "../src/main.c"
#undef main
#undef usb_headset_rescue
#undef bc_rescue_controller
#undef stream_golive
#undef bc_stop_user_changed
#undef gateway_switch
#undef gateway_switching
#undef chat_token
#undef http_request
#undef voice_leave_deferred
#undef cv_stop
#undef cv_shutdown
#undef vau_usb_release
#undef stream_stop
#undef bc_stop
#undef cv_holds_controller
#undef bc_holds_controller
#undef bc_state
#undef voice_wait_stopped
#undef stream_wait_stopped
#undef log_flush
#undef voice_mute_shutdown
#undef usb_headset_shutdown
#undef hs_shutdown
#undef ga_tv_unmute
#undef overlay_shutdown
#undef data_token_forget
#undef session_load
#undef session_save
#undef remote_auth_login
#undef link_auth_login
#undef link_auth_confirm
#undef gateway_run
#undef link_auth_end
#undef console_effective_user
#undef console_user_poll
#undef chat_me_id
#undef log_printf
#undef web_leaving
#undef tls_global_init
#undef tls_random
#undef core_key_make
#undef voice_init
#undef cv_init
#undef rp_init
#undef hs_init
#undef usb_headset_init
#undef ga_tv_start
#undef overlay_init
#undef stream_init
#include <assert.h>
#include <stdarg.h>
#include <sys/wait.h>

static char teardown[64];
static int cv_holding;
static void teardown_note(char c)
{
    size_t n = strlen(teardown);
    if (n + 1 < sizeof teardown) {
        teardown[n] = c;
        teardown[n + 1] = 0;
    }
}
void teardown_voice_leave(void) { teardown_note('L'); }
void teardown_cv_stop(void) { teardown_note('c'); }
int teardown_cv_shutdown(unsigned timeout_ms) { assert(timeout_ms == 3000); return 0; }
void teardown_vau_usb_release(void) { teardown_note('u'); }
void teardown_stream_stop(void) { teardown_note('s'); }
void teardown_bc_stop(void) { teardown_note('b'); }
int teardown_cv_holds_controller(void)
{
    teardown_note('w');
    return cv_holding > 0 ? cv_holding-- : 0;
}
int teardown_bc_holds_controller(void) { return 0; }
const char *teardown_bc_state(void) { return "off"; }
int teardown_voice_wait(int timeout_ms) { assert(timeout_ms > 0); teardown_note('V'); return 0; }
int teardown_stream_wait(int timeout_ms) { assert(timeout_ms > 0); teardown_note('S'); return 0; }
static int flush_pipe = -1;
void teardown_log_flush(int timeout_ms)
{
    assert(timeout_ms > 0);
    if (flush_pipe >= 0 && write(flush_pipe, "F", 1) != 1)
        _exit(4);
}
void teardown_voice_mute_shutdown(void) {}
void teardown_usb_shutdown(void) {}
void teardown_hs_shutdown(void) {}
void teardown_ga_tv_unmute(int force) { (void)force; }
void teardown_overlay_shutdown(void) {}

static int forget_calls;
static char forgotten[32];
// What it deletes is tested in tests/data_logs.c; here: whose sign-in, and where.
void test_token_forget(const char *current, const char *rollback, const char *name)
{
    forget_calls++;
    assert(!strcmp(current, DATA_DIR) && !strcmp(rollback, "/data/ps5-discord"));
    // Simulate a concurrent user switch while the files go (R1-8).
    pthread_mutex_lock(&name_lock);
    snprintf(token_name, sizeof token_name, "token-00000002");
    pthread_mutex_unlock(&name_lock);
    snprintf(forgotten, sizeof forgotten, "%s", name);
}

static int fail_tls_init, fail_tls_rand, worker_inits;
int startup_tls_init(void) { return fail_tls_init ? -1 : 0; }
int startup_tls_random(void *unused, unsigned char *out, size_t len)
{
    (void)unused;
    if (fail_tls_rand)
        return -1;
    memset(out, 0x5a, len);
    return 0;
}
int startup_core_key_make(const char *dir, const unsigned char raw[32])
{
    (void)dir;
    (void)raw;
    return 0;
}
void startup_voice_init(const char *d) { (void)d; worker_inits++; }
void startup_cv_init(void) { worker_inits++; }
void startup_rp_init(const char *d) { (void)d; worker_inits++; }
void startup_hs_init(const char *d, const char *f) { (void)d; (void)f; worker_inits++; }
void startup_usb_init(void) { worker_inits++; }
void startup_ga_start(const char *d) { (void)d; worker_inits++; }
void startup_overlay_init(void) { worker_inits++; }
void startup_stream_init(void) { worker_inits++; }

// The call ends before capture teardown and the controller handback wait: the app is gone,
// so the call must not stay up, silent, holding the console mic mute meanwhile.
static void end_calls_order_case(void)
{
    teardown[0] = 0;
    cv_holding = 1; // one handback poll still waits
    end_calls();
    assert(!strncmp(teardown, "Lcusbww", 7)); // leave, stops, then the handback wait
    // Two handback loop polls (hold, release), the post-loop timeout check (cv_holds_controller),
    // then bounded voice and stream worker drains (R14-12).
    assert(!strcmp(teardown, "LcusbwwwVS"));
    assert(strchr(teardown, 'L') == strrchr(teardown, 'L'));
}

// R1-8: forget_token_files must snapshot token_name once so a user switch
// meanwhile cannot remove another user's rollback copy.
static void forget_token_snapshot_case(void)
{
    pthread_mutex_lock(&name_lock);
    snprintf(token_name, sizeof token_name, "token-00000001");
    pthread_mutex_unlock(&name_lock);
    forget_calls = 0;
    FILE *name = fopen(DATA_DIR "/agent-00000001", "w"), *other = fopen(DATA_DIR "/agent-00000002", "w");
    assert(name && other && !fclose(name) && !fclose(other));
    forget_token_files(NULL);
    assert(access(DATA_DIR "/agent-00000001", F_OK) != 0 && remove(DATA_DIR "/agent-00000002") == 0); // only that user's
    assert(forget_calls == 1 && !strcmp(forgotten, "token-00000001"));
}

// R2-14 / R1-11: TLS and random initialization must run before detached C++/audio workers start.
static void startup_order_case(void)
{
    worker_inits = 0;
    fail_tls_init = 1;
    fail_tls_rand = 0;
    assert(init_core_subsystems() == -1 && worker_inits == 0);

    worker_inits = 0;
    fail_tls_init = 0;
    fail_tls_rand = 1;
    assert(init_core_subsystems() == -1 && worker_inits == 0);

    worker_inits = 0;
    fail_tls_init = 0;
    fail_tls_rand = 0;
    assert(init_core_subsystems() == 0 && worker_inits == 8);
}

static int marker;
void crash_usb_rescue(void) { if (write(marker, "U", 1) != 1) _exit(3); }
void crash_controller_rescue(void) { if (write(marker, "C", 1) != 1) _exit(3); }

static int lifecycle_step, switching, logout_status, still_signed_in = 200;
static const char *logout_token = "test-token";
static int user_stops, switch_during_logout;
void lifecycle_bc_stop_user_changed(void)
{
    assert(lifecycle_step == 0);
    user_stops++;
}
int lifecycle_stream_golive(int on, const char **why)
{
    assert(!on && !why && (lifecycle_step == 0 || lifecycle_step == 1));
    lifecycle_step++;
    return 0;
}
static int switch_later; // looks until another user is on screen
int lifecycle_gateway_switching(void)
{
    if (switch_later && --switch_later == 0)
        switching = 1;
    return switching;
}
void lifecycle_gateway_switch(int on)
{
    assert(on == 1 && lifecycle_step == 1);
    lifecycle_step = 2;
    switching = on;
}
unsigned lifecycle_chat_token(char *out, size_t cap)
{
    assert(lifecycle_step == 0);
    snprintf(out, cap, "%s", logout_token);
    lifecycle_step = 1;
    return 0;
}
http_response lifecycle_http_request(const char *method, const char *path, const char *json, const char *token)
{
    if (lifecycle_step == 3) { // no proper answer: is the sign-in still good?
        assert(!strcmp(method, "GET") && !strcmp(path, "/users/@me") && !strcmp(token, "test-token"));
        return (http_response){.status = still_signed_in};
    }
    assert(lifecycle_step == 2 && !strcmp(method, "POST") && !strcmp(path, "/auth/logout"));
    assert(json && !strcmp(token, "test-token"));
    lifecycle_step = 3;
    if (switch_during_logout) {
        pthread_mutex_lock(&name_lock);
        snprintf(token_name, sizeof token_name, "token-00000002");
        pthread_mutex_unlock(&name_lock);
        logout_token = "other-token";
    }
    return (http_response){.status = logout_status};
}

static void user_lifecycle_cases(void)
{
    session_user = 1;
    check_user(1);
    assert(lifecycle_step == 0 && !switching && user_stops == 0); // unchanged user keeps Go Live
    check_user(2);
    assert(lifecycle_step == 2 && switching && user_stops == 1); // capture stops before gateway switch
    lifecycle_step = 0;
    check_user(2);
    assert(lifecycle_step == 0 && user_stops == 1); // switch already underway
    switching = 0;
    check_user(-1);check_user(-1);
    assert(lifecycle_step == 0 && user_stops == 1);
    check_user(1); // a known tick resets the grace period
    check_user(-1);check_user(-1);
    assert(lifecycle_step == 0 && user_stops == 1);
    check_user(-1);
    assert(lifecycle_step == 1 && !switching && session_user == 1 && user_stops == 2); // console sign-out/unknown
    session_user = -1;
    lifecycle_step = 0;
    check_user(-1);
    assert(lifecycle_step == 1 && !switching && user_stops == 3); // unknown session also stops capture
    const int statuses[] = {204, 401, 500};
    for (unsigned i = 0; i < sizeof statuses / sizeof *statuses; i++) {
        lifecycle_step = 0; logout_status = statuses[i];
        assert(core_sign_out(0) == (logout_status == 500 ? -1 : 0));
        assert(lifecycle_step == 3); // Go Live stops even if Discord logout fails
    }
    // The answer was lost: signed out when Discord does not know the sign-in any more, else not.
    static const int now[][2] = {{401, 0}, {200, -1}, {-1, -1}};
    for (unsigned i = 0; i < sizeof now / sizeof *now; i++) {
        lifecycle_step = 0; logout_status = -1; still_signed_in = now[i][0];
        assert(core_sign_out(0) == now[i][1]);
    }
    lifecycle_step = 0;logout_status = 204;switch_during_logout = 1;
    snprintf(token_name, sizeof token_name, "token-00000001");
    assert(core_sign_out(0) == 0 && lifecycle_step == 3);
    forget_calls = 0;
    forget_token_files(signout_name);
    assert(forget_calls == 1 && !strcmp(forgotten, "token-00000001"));
    switch_during_logout = 0;
    logout_token = "";
    for (int i = 0; i < 2; i++) {
        lifecycle_step = 0;
        assert(core_sign_out(0) == -1);
        assert(lifecycle_step == 1); // no token: the user has just changed, so nothing is ended or forgotten
    }
    logout_token = "test-token";
    lifecycle_step = 0;
    assert(core_sign_out(7) == -1 && lifecycle_step == 1); // and the next user's sign-in is there already
}

// One account's run: what is saved, what Discord answers, and what the log says afterwards.
static struct {
    int saved, codes[3], ready_at, runs, saves, switch_at, leaving; // ready_at: Discord takes the sign-in in that run; leaving: for so many looks
} run;
static char said[2048];
static char notes[2][PROPS_NOTE_MAX]; // what is saved as the name of each user's sign-in, "" nothing
static char ran_as[AGENT_MAX], took_theirs, pick, full_disk;
static int64_t held_for;
static int32_t on_screen = -1, comes = -1; // seen at the next look
static int ended;
void account_log_printf(const char *fmt, ...)
{
    va_list ap;
    const size_t n = strlen(said);
    va_start(ap, fmt);
    vsnprintf(said + n, sizeof said - n, fmt, ap);
    va_end(ap);
}
int account_session_load(const char *directory, const char *name, char *out, size_t cap)
{
    (void)directory;
    if (strncmp(name, "agent", 5) == 0) {
        assert(strcmp(name + 5, token_name + 5) == 0);
        snprintf(out, cap, "%s", notes[session_user == 1]);
        return notes[session_user == 1][0] ? 0 : SESSION_NONE;
    }
    if (run.saved == 0)
        snprintf(out, cap, "a-secret");
    errno = EACCES;
    return run.saved;
}
int account_session_save(const char *directory, const char *name, const char *token)
{
    (void)directory;
    if (strncmp(name, "agent", 5) == 0) {
        assert(strcmp(name + 5, token_name + 5) == 0 && !run.saves && !strstr(token, "a-secret")); // before the sign-in
        if (full_disk)
            return -1;
        snprintf(notes[session_user == 1], sizeof *notes, "%s", token);
        return 0;
    }
    assert(!strcmp(token, "a-secret") && notes[session_user == 1][0]);
    run.saves++;
    return 0;
}
int account_link_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void), int theirs)
{
    (void)user;
    took_theirs = theirs;
    if (pick != SIGN_IN_LINK) { // chosen on the sign-in page
        assert(browser_auth_choose(pick) == 0);
        pick = SIGN_IN_LINK;
        return -1;
    }
    assert(!stop());
    snprintf(out, cap, "a-secret");
    return 0;
}
int32_t account_effective_user(void) { return on_screen; }
void account_user_poll(void)
{
    if (comes >= 0)
        on_screen = comes;
}
void account_link_auth_end(const char *token, int (*stop)(void))
{
    assert(!strcmp(token, "a-secret") && stop());
    ended++;
}
int account_link_auth_confirm(const char *token, int32_t user, int (*stop)(void))
{
    (void)user, (void)stop;
    assert(!strcmp(token, "a-secret"));
    return 0;
}
static int goes_back; // Back while Discord answers: the browser way is picked
int account_remote_auth_login(char *out, size_t cap, int32_t user, int (*stop)(void))
{
    assert(user == session_user && !stop());
    if (goes_back)
        assert(browser_auth_choose(SIGN_IN_LINK) == 0 && stop());
    snprintf(out, cap, "a-secret");
    return 0;
}
int account_gateway_run(const char *token)
{
    assert(!strcmp(token, "a-secret") && run.runs < 3 && !run.leaving);
    const int code = run.codes[run.runs++];
    signed_in_at -= held_for;
    props_agent(token, ran_as);
    char account[AGENT_MAX];
    props_account_agent(account);
    assert(!strcmp(account, ran_as)); // pictures and calls go by the same name
    if (run.runs == run.switch_at)
        switch_later = 3; // in the wait
    if (run.runs == 1 && run.ready_at == 0)
        run.leaving = 3; // a sign-out starts, which fails in the end
    return code;
}
int account_web_leaving(void) { return run.leaving ? run.leaving-- : 0; }
int account_chat_me_id(char *out, size_t cap)
{
    snprintf(out, cap, "1");
    return run.ready_at && run.runs >= run.ready_at;
}
static int ran(int saved, int first, int second, int ready_at, int switch_at)
{
    memset(&run, 0, sizeof run);
    run.saved = saved, run.codes[0] = first, run.codes[1] = second, run.ready_at = ready_at, run.switch_at = switch_at;
    run.leaving = 2;
    said[0] = 0;
    char token[256];
    const int code = run_account(token, sizeof token);
    switching = switch_later = 0;
    assert(strstr(said, "sign-in, 20") && strstr(said, " UTC: ") && !strstr(said, "a-secret")); // when, and never the token
    return code;
}

static void refused_sign_in_cases(void)
{
    // A new one is refused at once: tried again once, no more, and the page says so afterwards.
    assert(ran(SESSION_NONE, 4004, 4004, 0, 0) == 4004 && run.runs == 2 && run.saves == 1 && refused);
    assert(strstr(said, "none saved for this") && strstr(said, "one more try") && strstr(said, "Discord ended the new one, which did not"));
    // It could not be deleted, and is there again: not used a second time.
    assert(ran(0, 4013, 0, 1, 0) == 4013 && run.runs == 1 && run.saves == 1 && !strstr(said, "using the saved one"));
    assert(ran(0, 4013, 0, 1, 0) == 4013 && strstr(said, "using the saved one"));
    // The second try works; later Discord ends it.
    dropped_user = INT32_MIN;
    assert(ran(SESSION_EMPTY, 4004, 4004, 2, 0) == 4004 && run.runs == 2 && refused == ended_soon);
    assert(strstr(said, "signed out here before") && strstr(said, "which had worked"));
    // Another code, a sign-in that had worked, and a saved one: no second try.
    dropped_user = INT32_MIN;
    assert(ran(SESSION_DAMAGED, 4013, 0, 0, 0) == 4013 && run.runs == 1 && strstr(said, "damaged") && !strstr(said, "dropped"));
    dropped_user = INT32_MIN;
    assert(ran(SESSION_UNREADABLE, 4004, 0, 1, 0) == 4004 && run.runs == 1 && refused == ended_soon);
    dropped_user = INT32_MIN, held_for = ENDED_SOON_MS; // later than that it is no fault of the way
    assert(ran(SESSION_UNREADABLE, 4004, 0, 1, 0) == 4004 && run.runs == 1 && strstr(refused, "ended your saved"));
    held_for = 0;
    assert(strstr(said, "could not be read (errno 13)"));
    dropped_user = INT32_MIN;
    assert(ran(0, 4004, 0, 0, 0) == 4004 && run.runs == 1 && run.saves == 0 && strstr(refused, "ended your saved"));
    assert(strstr(said, "using the saved one") && strstr(said, "Discord ended the saved one"));
    // Another console user comes on screen while it waits.
    dropped_user = INT32_MIN;
    assert(ran(SESSION_NONE, 4004, 0, 0, 1) == GATEWAY_SWITCH && run.runs == 1 && !strstr(said, "dropped"));
}

static void name_cases(void)
{
    char ps5[AGENT_MAX];
    props_new_agent(ps5);
    dropped_user = INT32_MIN;
    session_user = 1;
    memset(notes, 0, sizeof notes);
    // Saved by an older version, no name beside it: goes on under the old one.
    ran(0, 4013, 0, 1, 0);
    assert(!strcmp(ran_as, DCORD_AGENT) && !notes[1][0] && strstr(said, "the name Linux"));
    // A new one has the PS5's, at once and after a restart.
    ran(SESSION_NONE, 4013, 0, 1, 0);
    assert(!strcmp(ran_as, ps5) && notes[1][0]);
    props_name("a-secret", NULL);
    ran(0, 4013, 0, 1, 0);
    assert(!strcmp(ran_as, ps5) && strstr(said, "the name PS5"));
    // The name could not be saved: then the sign-in is not either, or it would be used under the old one next time.
    full_disk = 1;
    ran(SESSION_NONE, 4013, 0, 1, 0);
    assert(!strcmp(ran_as, ps5) && run.saves == 0 && strstr(said, "could not persist"));
    full_disk = 0;
    // Damaged: the old one, and no sign-out.
    notes[1][2] ^= 1;
    assert(ran(0, 4013, 0, 1, 0) == 4013 && !strcmp(ran_as, DCORD_AGENT) && run.runs == 1);
    // Ended soon after the sign-in: the second way is named, unless it was the one; an hour later it is the plain text.
    for (int way = SIGN_IN_LINK; way <= SIGN_IN_THEIRS; way++) {
        dropped_user = INT32_MIN;
        pick = (char)way;
        assert(ran(SESSION_NONE, 4004, 0, 1, 0) == 4004 && took_theirs == (way == SIGN_IN_THEIRS));
        assert(way == SIGN_IN_THEIRS ? strstr(refused, "ended your saved") != NULL : refused == ended_soon);
        dropped_user = INT32_MIN;
        pick = (char)way;
        assert(ran(SESSION_NONE, 4004, 4004, 0, 0) == 4004 && run.runs == 2);
        assert(way == SIGN_IN_THEIRS ? strstr(refused, "didn't accept that sign-in. Try again") != NULL : refused == ended_soon);
        took_theirs = 0;
    }
    // Another person came on screen just before the sign-in was done: it is not saved as theirs or as anyone's.
    for (int way = SIGN_IN_LINK; way <= SIGN_IN_THEIRS; way++) {
        dropped_user = INT32_MIN;
        memset(notes, 0, sizeof notes);
        pick = (char)way, comes = 2, ended = 0;
        assert(ran(SESSION_NONE, 4013, 0, 0, 0) == GATEWAY_SWITCH && !run.runs && !run.saves && !notes[1][0]);
        assert(ended == (way != SIGN_IN_THEIRS));
        comes = on_screen = -1;
    }
    pick = SIGN_IN_QR, goes_back = 1, comes = -1, ended = 0, on_screen = session_user;
    {
        char token[256] = "";
        assert(login(token, sizeof token) == 0 && ended == 1 && signed_in_way == SIGN_IN_LINK); // the QR one is not kept
    }
    goes_back = 0;
    dropped_user = INT32_MIN;
}

int main(void)
{
    user_lifecycle_cases();
    name_cases();
    refused_sign_in_cases();
    end_calls_order_case();
    forget_token_snapshot_case();
    startup_order_case();
    // R1-11: core_quit must flush logs before calling _exit(0).
    {
        int fpipe[2];
        assert(pipe(fpipe) == 0);
        pid_t qchild = fork();
        assert(qchild >= 0);
        if (!qchild) {
            close(fpipe[0]);
            flush_pipe = fpipe[1];
            core_quit(0);
            _exit(2);
        }
        close(fpipe[1]);
        int qstatus;
        assert(waitpid(qchild, &qstatus, 0) == qchild && WIFEXITED(qstatus) && WEXITSTATUS(qstatus) == 0);
        char fbuf[2] = {0};
        assert(read(fpipe[0], fbuf, sizeof fbuf) == 1 && fbuf[0] == 'F');
        close(fpipe[0]);
    }
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(pipefd[0]);
        marker = pipefd[1];
        on_crash(SIGABRT, NULL, NULL);
        _exit(1);
    }
    close(pipefd[1]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    assert(WEXITSTATUS(status) == 128 + SIGABRT);
    char result[3] = {0};
    assert(read(pipefd[0], result, sizeof result) == 2 && !strcmp(result, "CU"));
    close(pipefd[0]);
}
