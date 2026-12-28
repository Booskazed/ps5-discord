// ps5-discord core: the background payload that holds the Discord session for the app.
// Signs in (QR or the console's browser), keeps each console user's sign-in encrypted
// (browser_storage.c), runs the gateway, calls and Go Live, and serves the app on 9041.
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <ucontext.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "app_path.h"
#include "chat.h"
#include "console_user.h"
#include "gateway.h"
#include "log.h"
#include "data_paths.h"
#include "remote_auth.h"
#include "browser_auth.h"
#include "link_auth.h"
#include "build_config.h"
#include "browser_storage.h"
#include "status.h"
#include "web.h"
#include "voice.h"
#include "voice_audio.h"
#include "controller_voice.h"
#include "broadcast.h"
#include "http.h"
#include "core_key.h"
#include "notify.h"
#include "headset.h"
#include "game_audio.h"
#include "usb_headset.h"
#include "overlay.h"
#include "playing.h"
#include "prefs.h"
#include "props.h"
#include "rp_pair.h"
#include "stream.h"
#include "watch.h"
#include "tls.h"
#include "capture_bc.h"
#include "capture_layouts.h"
#include "update.h"
#include "welcome.h"

#ifdef __PROSPERO__
#define DATA_DIR "/data/dcord"
int sceKernelSetProcessName(const char *name);
#include <ps5/klog.h>
#else
#define DATA_DIR "."
#endif
// The session is kept encrypted to this console (browser_storage.c session_save).
// One per console user (token-<user>): each signs in to their own Discord account, and the
// core runs the account of the user on screen.
static char signout_name[32]; // pinned by core_sign_out, consumed by core_quit
static char token_name[32] = "token"; // the main thread's; others read it through token_path
static pthread_mutex_t name_lock = PTHREAD_MUTEX_INITIALIZER; // core_quit runs on a request thread
static _Atomic int32_t session_user = -1;
static const char *refused; // for the next sign-in page: Discord did not take the sign-in just made, else NULL
static int32_t dropped_user = INT32_MIN; // whose saved sign-in Discord refused: not used again, even if it could not be deleted
static const char ended_soon[] = "Discord didn't accept that sign-in. Try again, or scan the QR code.";
#define ENDED_SOON_MS (10 * 60 * 1000)
static int signed_in_way;    // how the last new sign-in was made
static int64_t signed_in_at; // and when
#ifndef REFUSED_WAIT_S
#define REFUSED_WAIT_S 5
#endif

static void token_path(char *out, size_t cap)
{
    pthread_mutex_lock(&name_lock);
    snprintf(out, cap, "%s/%s", DATA_DIR, token_name);
    pthread_mutex_unlock(&name_lock);
}

// The name the sign-in is used under at Discord (props.h), in a file of its own: 0.9.1 can still read the sign-in.
static void agent_file(char out[32], const char *token_file)
{
    snprintf(out, 32, "agent%s", token_file + strlen("token"));
}

// Signing out (or a rejected token) also removes the rollback copy in the old folder, so no
// second copy of the sign-in stays behind (data_paths.c copies it there for older versions).
static void forget_token_files(const char *saved_name)
{
    char name[32];
    pthread_mutex_lock(&name_lock);
    snprintf(name, sizeof name, "%s", saved_name ? saved_name : token_name);
    pthread_mutex_unlock(&name_lock);
    data_token_forget(DATA_DIR, "/data/ps5-discord", name);
    char agent[32], path[64];
    agent_file(agent, name);
    snprintf(path, sizeof path, "%s/%s", DATA_DIR, agent);
    remove(path);
    snprintf(path, sizeof path, "/data/ps5-discord/%s", agent);
    remove(path);
}
// Control port: keeps one instance alive and serves the app's API (web.c; loopback only,
// CORE_LAN=1 opens it to the LAN for make stop).
#define CONTROL_PORT 9041

// With the time, which the log's other lines do not have: why somebody has to sign in again is asked days later.
#define SIGN_IN_LOG(fmt, ...) \
    do { \
        char at[24]; \
        LOG("sign-in, %s UTC: " fmt, clock_text(at), ##__VA_ARGS__); \
    } while (0)
static const char *clock_text(char out[24])
{
    const time_t now = time(NULL);
    struct tm tm;
    if (!gmtime_r(&now, &tm) || !strftime(out, 24, "%Y-%m-%d %H:%M:%S", &tm))
        snprintf(out, 24, "unknown time");
    return out;
}

static int read_token(char *out, size_t cap)
{
    const int r = session_load(DATA_DIR, token_name, out, cap), error = errno;
    if (r == 1 && session_save(DATA_DIR, token_name, out) == 0) // an older build's, in the clear
        LOG("session: encrypted the saved sign-in");
    if (r == SESSION_UNREADABLE)
        SIGN_IN_LOG("the saved one could not be read (errno %d)", error);
    else
        SIGN_IN_LOG("%s", r >= 0               ? "using the saved one"
                          : r == SESSION_NONE  ? "none saved for this console user"
                          : r == SESSION_EMPTY ? "none saved, signed out here before"
                                               : "the saved one is damaged or from another console");
    if (r >= 0) {
        char name[32], note[PROPS_NOTE_MAX], agent[AGENT_MAX];
        agent_file(name, token_name);
        props_take_note(out, session_load(DATA_DIR, name, note, sizeof note) == 0 ? note : "");
        props_agent(out, agent);
        LOG("sign-in: used under the name %s", props_short(agent));
    }
    return r >= 0 ? 0 : -1;
}

// Also as soon as someone else is on screen, before check_user() acts: the PS5's browser opens as them.
static int link_stop(void)
{
    const int32_t user = console_effective_user();
    return browser_auth_pending() || gateway_switching() || (user >= 0 && user != session_user);
}

// The QR sign-in's captcha page may be up for minutes: Quit ends it too.
static int qr_stop(void)
{
    return web_leaving() || link_stop();
}

// 0 when signed in; -1 when another console user came on screen first.
static int login(char *token, size_t cap)
{
    browser_auth_allow(0); // drops a request the last user left behind
    browser_auth_allow(1);
    for (int backoff = 2;;) {
        if (gateway_switching()) {
            browser_auth_allow(0); // the next user may be signed in already
            return -1;
        }
        const int way = browser_auth_next();
        if (way == SIGN_IN_QR)
            status_state("login"); // its code takes a moment, the buttons are its own at once
        const unsigned restarts = remote_auth_restarts();
        int result = way == SIGN_IN_QR ? remote_auth_login(token, cap, session_user, qr_stop)
                                       : link_auth_login(token, cap, session_user, link_stop, way == SIGN_IN_THEIRS);
        if (result == 0) {
            http_signed_in(1);
            signed_in_at = tls_now_ms();
            char agent[AGENT_MAX];
            props_new_agent(agent); // before the first request with it
            props_name(token, agent);
            LOG("signed in under the name %s with the %s", props_short(agent), way == SIGN_IN_QR       ? "QR code"
                                         : way == SIGN_IN_THEIRS ? "browser's own sign-in"
                                                                 : "browser");
        }
        if (result == 0 && way == SIGN_IN_QR && qr_stop()) { // left while Discord was answering
            link_auth_end(token, link_stop);
            result = -1;
        }
        if (result == 0 && way != SIGN_IN_QR)
            result = link_auth_confirm(token, session_user, link_stop);
        if (result == 0) {
            console_user_poll(); // the last look may be two seconds old
            const int32_t user = console_effective_user();
            if (gateway_switching() || (user >= 0 && user != session_user)) {
                browser_auth_allow(0);
                if (way != SIGN_IN_THEIRS) // that one is the browser's
                    link_auth_end(token, link_stop);
                return -1; // signed in on the page of a user who left: not theirs to keep
            }
        }
        if (result == 0) {
            browser_auth_allow(0);
            // The name first: alone it is nobody's, but a sign-in saved without it would go on under the old one.
            char name[32], note[PROPS_NOTE_MAX];
            agent_file(name, token_name);
            props_note(token, note);
            if (session_save(DATA_DIR, name, note) != 0 || session_save(DATA_DIR, token_name, token) != 0) {
                SIGN_IN_LOG("could not persist session; login will be required on next launch");
                status_session_unsaved();
            } else
                SIGN_IN_LOG("a new one is saved");
            signed_in_way = way;
            refused = ended_soon;
            return 0;
        }
        status_state(way == SIGN_IN_QR ? "login" : "link_wait");
        if (browser_auth_pending()) { // the other way was picked: no wait
            backoff = 2;
            continue;
        }
        LOG("login failed, new code in %d s", backoff);
        for (int i = 0; i < backoff * 10 && !browser_auth_pending() && !gateway_switching() && restarts == remote_auth_restarts(); ++i)
            usleep(100000);
        backoff = browser_auth_pending() || restarts != remote_auth_restarts() ? 2 : backoff < 15 ? backoff * 2 : 30;
    }
}

// A sign-out on its way to Discord, or a quit: nothing is started, or saved under the name it deletes.
static void wait_while_leaving(void)
{
    while (web_leaving())
        usleep(100000);
}

// Runs the account on screen until its session is over: the close code, or GATEWAY_SWITCH.
static int run_account(char *token, size_t cap)
{
    int fresh = 0;
    refused = NULL;
    http_signed_in(0);
    wait_while_leaving();
    if (dropped_user == session_user || read_token(token, cap) != 0) {
        props_account(NULL);
        if (login(token, cap) != 0)
            return GATEWAY_SWITCH;
        fresh = 1;
        dropped_user = INT32_MIN;
    }
    props_account(token);
    pthread_mutex_lock(&name_lock);
    chat_set_token(token);
    pthread_mutex_unlock(&name_lock);
    char me[32];
    int code = gateway_run(token);
    // Discord can refuse a sign-in it has just given out: one more try, no loop.
    if (code == 4004 && fresh && !chat_me_id(me, sizeof me)) {
        SIGN_IN_LOG("Discord refused the new one (4004), one more try in %d s", REFUSED_WAIT_S);
        for (int i = 0; i < REFUSED_WAIT_S * 10 && !gateway_switching(); i++)
            usleep(100000);
        wait_while_leaving();
        code = gateway_switching() ? GATEWAY_SWITCH : gateway_run(token);
    }
    const int worked = chat_me_id(me, sizeof me);
    if (code != 4004)
        return code;
    if (worked || !fresh)
        refused = fresh && signed_in_way != SIGN_IN_THEIRS && tls_now_ms() - signed_in_at < ENDED_SOON_MS
                      ? ended_soon : "Discord ended your saved sign-in. Choose how to sign in again.";
    SIGN_IN_LOG("dropped, Discord ended the %s one, %s", fresh ? "new" : "saved",
                worked ? "which had worked until now" : "which did not work this time");
    dropped_user = session_user;
    return code;
}

// POST /api/signout (web.c). Discord ends the session first, so the token is dead even
// if a copy was taken; only then does the console forget it.
// -1 when Discord could not be told: the session stays, so the sign-in is never left
// alive but unknown here.
int core_sign_out(unsigned session)
{
    char token[256];
    pthread_mutex_lock(&name_lock);
    snprintf(signout_name, sizeof signout_name, "%s", token_name);
    const int same = chat_token(token, sizeof token) == session && token[0];
    pthread_mutex_unlock(&name_lock);
    if (!same) // the user or the sign-in has just changed: neither this one nor its file is meant
        return -1;
    stream_golive(0, NULL); // restore capture before logout can tear down the session
    watch_stop();
    (void)watch_wait_stopped(2000);
    for (int i = 0; i < 20 && watch_gateway_pending(); i++) // its end goes out while the session still counts
        usleep(100000);
    http_response r = http_post_json("/auth/logout", "{\"provider\":null,\"voip_provider\":null}", token);
    free(r.body);
    LOG("sign out: Discord answered %d", r.status);
    if (r.status < 0 || r.status >= 500) { // it may have worked all the same: "still signed in" only when we are
        r = http_request("GET", "/users/@me", NULL, token);
        free(r.body);
        LOG("sign out: asked again who is signed in, Discord answered %d", r.status);
        return r.status == 401 ? 0 : -1;
    }
    // 401: the token was dead already.
    return (r.status >= 200 && r.status < 300) || r.status == 401 ? 0 : -1;
}

// Quit (the app's Quit, or a sign out with forget_token): Go Live gives the USB
// controller back and the call ends first. After a sign out the app starts the core
// again, at the sign-in.
// The call ends first: kept through the capture teardown below, it would stay up with
// no app audio (on quit) and hold the console mic mute. Then Go Live gives the
// USB controller back. Exiting while the controller is still detached from the system's
// drivers could leave it dead until a reboot, so the handback gets up to 30 s; Remote
// Play's teardown after it, the rest of 10 s.
static void end_calls(void)
{
    voice_leave_deferred(); // no console IPC may delay capture/controller teardown
    cv_stop();
    vau_usb_release();
    stream_stop();
    watch_stop();
    bc_stop();
    for (int i = 0; i < 300 && (cv_holds_controller() || bc_holds_controller() || bc_encoder_busy() || (i < 100 && strcmp(bc_state(), "off") != 0 &&
                                                             strcmp(bc_state(), "error") != 0));
         i++)
        usleep(100000);
    if (bc_holds_controller())
        LOG("quit: the controller was not given back in 30 s");
    if (cv_holds_controller())
        LOG("quit: automatic controller audio did not release within 30 s");
    // Drain cancelled voice and stream worker threads (bounded) before resetting or exiting.
    (void)voice_wait_stopped(2000);
    (void)stream_wait_stopped(2000);
    (void)watch_wait_stopped(2000);
}

// What end_calls queued for the old account's gateway is gone with it; on the next
// account's it would end that account's stream or call.
static void forget_requests(void)
{
    stream_forget_gateway();
    watch_forget_gateway();
    voice_op4 old;
    voice_take_request(&old);
}

void core_end_calls(void)
{
    end_calls();
    // The leave and the stream's end go out on the gateway thread (within a second): let
    // them, or the others see us in the call until Discord times us out.
    for (int i = 0; i < 20 && (voice_request_pending() || stream_gateway_pending() || watch_gateway_pending()); i++)
        usleep(100000);
}

void core_quit(int forget_token)
{
    link_auth_quit();
    bc_encoder_shutdown();
    core_end_calls();
    if (cv_shutdown(3000) != 0)
        LOG("quit: controller audio supervisor still stopping");
    voice_mute_shutdown(); // do not exit with a queued or in-flight console release
    usb_headset_shutdown();
    hs_shutdown();
    ga_tv_unmute(1);
    overlay_shutdown();
    if (forget_token) {
        SIGN_IN_LOG("dropped, signed out in the app");
        forget_token_files(signout_name);
    }
    log_flush(500);
    _exit(0);
}

// The account follows the console user on screen: the core takes theirs, its settings
// and notifications. The one sign-in and settings file of before go to the first user.
static void use_user(int32_t user)
{
    session_user = user;
    pthread_mutex_lock(&name_lock);
    snprintf(token_name, sizeof token_name, "token-%08x", (unsigned)user);
    pthread_mutex_unlock(&name_lock);
    char path[64];
    token_path(path, sizeof path);
    FILE *f = fopen(path, "r"); // access() refuses payloads on the console
    if (!f && user >= 0) { // the legacy sign-in is for a real user, not "nobody on screen"
        data_token_migrate(DATA_DIR, token_name);
        f = fopen(path, "r");
    }
    const int signed_in = f != NULL;
    if (f)
        fclose(f);
    welcome_load(DATA_DIR, -1, 0, CORE_VERSION); // never the last user's pages with the next one's settings
    prefs_load(DATA_DIR, user);
    welcome_load(DATA_DIR, user, signed_in || prefs_found(), CORE_VERSION);
    notify_set_owner(user);
    LOG("console user %08x: their Discord account", (unsigned)user);
}

static void check_user(int32_t user)
{
    static unsigned unknown_ticks;
    if (user >= 0)
        unknown_ticks = 0;
    else if (unknown_ticks < 3 && ++unknown_ticks < 3)
        return;
    if ((user >= 0 && user == session_user) || gateway_switching())
        return;
    // Stop capture immediately, before waiting for the old account's gateway to end.
    // Three unknown ticks can mean console sign-out; stop Go Live but keep the account
    // until a real foreground user is known.
    bc_stop_user_changed();
    stream_golive(0, NULL);
    if (user < 0)
        return;
    LOG("console user %08x came on screen: switching accounts", (unsigned)user);
    voice_leave(); // release the previous console user before switching accounts
    gateway_switch(1);
}

// Another user on screen: stop Go Live first, then end the account's gateway session.
static void *watch_user(void *arg)
{
    (void)arg;
    for (;;) {
        sleep(2);
        console_user_poll();
        check_user(console_effective_user());
        bc_encoder_tick();
        web_app_close_tick();
    }
    return NULL;
}

// Any of the app's notifications (notify.h). With the app in front it shows its own;
// otherwise (home screen, a game, the PS menu, or closed with the PS button) the PS5's.
void app_alert(const char *context, const char *text, const char *icon, int urgent)
{
    if (web_app_on_screen() || !prefs_get("notify_system"))
        return;
    if (bc_hides_messages())
        return; // the stream shows the screen: viewers would read it
    if (urgent)
        notify_system(context, text, icon);
    else
        notify_message(context, text, icon);
}

static int claim_instance(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(CONTROL_PORT)};
    // The app on this console only; a development build (CORE_LAN) lets the LAN in too.
    a.sin_addr.s_addr = htonl(CORE_LAN ? INADDR_ANY : INADDR_LOOPBACK);
    int one = 1; // a just-stopped instance leaves TIME_WAIT behind; a live one still blocks bind
    if (fd >= 0)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 16) != 0) {
        int err = errno;
        if (fd >= 0)
            close(fd);
        return err > 0 ? -err : -EIO;
    }
    return fd; // kept open for the process lifetime
}

static void log_claim_failure(int result)
{
    if (result == -EADDRINUSE)
        LOG("already running");
    else
        LOG("control: cannot claim port %d (errno %d), quitting", CONTROL_PORT, -result);
}

static void *control_loop(void *arg)
{
    int fd = (int)(intptr_t)arg;
    for (;;) {
        web_serve(fd);
        close(fd);
        // Our port again, or the app cannot reach us and starts another core. Another one
        // already has it: that is the app's core now, this one goes.
        for (int i = 0; i < 50 && (fd = claim_instance()) < 0; i++)
            usleep(100000);
        if (fd < 0) {
            log_claim_failure(fd);
            if (web_begin_quit()) {
                web_drain_requests(5000);
                core_quit(0);
            }
            return NULL; // another thread already owns teardown
        }
        LOG("control: listening again");
    }
    return NULL;
}

int main(void);
#ifdef __PROSPERO__
static pthread_t crash_main_thread; // published before handlers/worker creation
// SDK v0.42 ships the FreeBSD ucontext header (mcontext at +0x10).
// PS5 signal delivery inserts 48 bytes after the signal mask: mcontext is
// actually at +0x40. The PS5 platform register probe and kstuff's signal
// handlers agree. Use the wire offset, even with a locally patched SDK header.
// With the old decoding, mc_rsp read the real mc_addr (six words earlier).
#define PS5_SIGNAL_MCONTEXT_OFFSET 0x40
_Static_assert(sizeof(unsigned long) == 8, "PS5 crash dump requires 64-bit words");
_Static_assert(offsetof(mcontext_t, mc_rip) == 0xa0, "unexpected PS5 register layout");
_Static_assert(offsetof(mcontext_t, mc_rsp) == 0xb8, "unexpected PS5 register layout");
_Static_assert(offsetof(mcontext_t, mc_rbp) == 0x48, "unexpected PS5 register layout");
#endif
static void on_crash(int sig, siginfo_t *info, void *context)
{
#ifdef __PROSPERO__
    // Straight to klog: LOG's copy for the web view takes a lock the crashed thread may hold.
    // rip - main gives the offset into the core image, to look up with the build's symbols.
    const unsigned char *mc = context ? (const unsigned char *)context + PS5_SIGNAL_MCONTEXT_OFFSET : NULL;
    pthread_t thread = pthread_self();
    unsigned long rip = 0, rsp = 0, rbp = 0;
    if (mc) {
        memcpy(&rip, mc + offsetof(mcontext_t, mc_rip), sizeof rip);
        memcpy(&rsp, mc + offsetof(mcontext_t, mc_rsp), sizeof rsp);
        memcpy(&rbp, mc + offsetof(mcontext_t, mc_rbp), sizeof rbp);
    }
    // Do not query a thread name here: the SDK has no matching declared getter
    // with a verified signal-safe implementation. Keep the existing thread ID.
    klog_printf("[discord] crashed: signal %d code %d addr %p rip %#lx rsp %#lx rbp %#lx thread %p main-thread %p main %p (offset %#lx)\n",
                sig, info ? info->si_code : 0, info ? info->si_addr : NULL, rip, rsp, rbp, (void *)thread,
                (void *)crash_main_thread, (void *)main, rip - (unsigned long)main);
    if (mc) {
        klog_printf("[discord] crash context %p mcontext +%#x; raw word indexes below\n", context, PS5_SIGNAL_MCONTEXT_OFFSET);
        for (unsigned i = 0; i < 28; i += 4) {
            unsigned long words[4];
            memcpy(words, mc + i * sizeof *words, sizeof words);
            klog_printf("[discord] thread %p mc[%02u..%02u] %#lx %#lx %#lx %#lx\n", (void *)thread, i, i + 3,
                        words[0], words[1], words[2], words[3]);
        }
    }
#else
    (void)info;
    (void)context;
#endif
    bc_rescue_controller();
    usb_headset_rescue();
    // Do not remove ds5-usb.taken here. Rescue cannot verify handback, nor reach a
    // separate worker's USB fd; the next lock holder must recover any surviving marker.
    // End the process here: re-raising the signal left a crashed core alive on the console,
    // still holding the control port, so the app could not start a new one ("already running").
    _exit(128 + sig);
}

#ifdef __PROSPERO__
// Startup breadcrumbs straight to klog (a crash after "starting" left no trace, 2026-11-29).
#define BOOT_STEP(what) klog_printf("[discord] boot: %s\n", what)
#else
#define BOOT_STEP(what) ((void)0)
#endif

// Initialize TLS and the per-boot control key before starting detached C++/audio workers,
// so early startup failures never tear down static globals used by running worker threads.
static int init_core_subsystems(void)
{
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    if (tls_global_init() != 0) {
        LOG("tls init failed");
        return -1;
    }
    LOG("starting, version %s", CORE_VERSION);
    unsigned char raw[32];
    if (tls_random(NULL, raw, sizeof raw) != 0) {
        LOG("control: no random bytes for the key");
        return -1;
    }
    BOOT_STEP("random ok");
    app_path_refresh();
    if (core_key_make(app_dir(), raw) != 0)
        LOG("control: cannot write %s/control.key (errno %d): the app cannot reach the core", app_dir(), errno);
    BOOT_STEP("key written");
    voice_init(DATA_DIR);
    cv_init();
    rp_init(DATA_DIR);
    hs_init(DATA_DIR, app_file("firmware")); // the adapter firmware ships in the app
    usb_headset_init();
    ga_tv_start(DATA_DIR); // marker recovery waits until app startup is past
    overlay_init(); // the in-game overlay's feed (overlay/)
    chat_set_alert(app_alert);
    chat_set_private(bc_hides_messages);
    stream_init();
    (void)watch_init();
    return 0;
}

int main(void)
{
#ifdef __PROSPERO__
    crash_main_thread = pthread_self();
    // elfldr names every payload "payload.elf"; payload managers list only names ending in
    // .elf, and the name holds 19 characters at most.
    sceKernelSetProcessName("dcord-core.elf");
#endif
    props_console_version(capture_firmware());
    // A peer that hangs up mid-write (the app, a browser, Discord) must not kill the core.
    signal(SIGPIPE, SIG_IGN);
    // A crash while Go Live holds the controller would leave it dead until a reboot.
    // SA_ONSTACK: a thread with an alternate stack (the updater's) logs a stack overflow too.
    struct sigaction crash = {.sa_sigaction = on_crash, .sa_flags = SA_ONSTACK | SA_SIGINFO};
    for (int i = 0; i < 5; i++)
        sigaction((int[]){SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE}[i], &crash, NULL);
    char token[256];
    int control = claim_instance();
    if (control < 0) {
        log_claim_failure(control);
        return 1;
    }
#ifdef __PROSPERO__
    int migrated = data_prepare("/data/ps5-discord", DATA_DIR);
    if (migrated & DATA_FAILED) {
        LOG("data: cannot prepare %s; continuing with rollback disabled", DATA_DIR);
        data_recover("/data/ps5-discord", DATA_DIR);
        migrated |= DATA_COPY_FAILED;
    }
    // Keep sandbox log copying disabled. The confirmed rename-related launcher
    // freeze comes from stale registered metadata; the check below requests reinstall.
    if (log_init(DATA_DIR "/logs", NULL) != 0)
        LOG("logs: file sink or app log copying unavailable");
    app_path_refresh();
    status_reinstall_init("/user/appmeta/PPSA99072/param.json", app_file("sce_sys/param.json"), migrated & DATA_MIGRATED);
    if (migrated & DATA_MIGRATED)
        LOG("data: moved /data/ps5-discord to %s", DATA_DIR);
    if ((migrated & DATA_BOTH_EXIST) && !(migrated & DATA_COPY_FAILED))
        LOG("data: using %s; rollback copy present in /data/ps5-discord", DATA_DIR);
    if (migrated & DATA_COPY_FAILED)
        LOG("data: rollback snapshot copy incomplete; continuing with %s; will retry (rollback disabled)", DATA_DIR);
    if (migrated & DATA_COPIED)
        LOG("data: real /data/ps5-discord rollback snapshot ready");
    if (app_path_resolved())
        (void)data_cleanup(DATA_DIR, "/data/ps5-discord-probe", "/data/discord-overlay-poc", app_file("assets"));
#else
    if (log_init(DATA_DIR "/logs", NULL) != 0)
        LOG("logs: file sink unavailable");
#endif
    if (init_core_subsystems() != 0) {
        close(control);
        log_flush(500);
        _exit(1);
    }
#ifdef __PROSPERO__
    console_user_poll(); // Discover the managed user before restoring a pending encoder refusal.
#endif
    bc_encoder_init(DATA_DIR, CORE_VERSION);
#ifdef __PROSPERO__
    // Before the app is served: a swap a power cut ended is finished first.
    update_set_rollback_ready(data_rollback_ready(migrated));
    // ponytail: the updater still swaps only /data/homebrew installs; other folders refuse in
    // web.c until it can bind its install/staging pair safely (follow-up).
    update_init("/data/homebrew/PPSA99072", "/data/homebrew/.PPSA99072.update", DATA_DIR "/update-bad");
    capture_layouts_init(DATA_DIR "/capture-layouts.bin");
    BOOT_STEP("updater ready");
#endif
    // Requests only once TLS, voice and Go Live are set up (the port is ours already).
    pthread_t t;
    if (pthread_create(&t, NULL, control_loop, (void *)(intptr_t)control) != 0) {
        LOG("control: could not start control thread");
        close(control);
        log_flush(500);
        _exit(1);
    }
    BOOT_STEP("control thread started");
    // Started before anyone signed in to the console (elfldr at boot): wait for them, or
    // their sign-in would be read from token-ffffffff. A minute, in case nobody ever shows.
#ifdef __PROSPERO__
    int wait_for_real = 0;
    for (int i = 0; i < 60 && console_effective_user() < 0; i++) {
        if (console_is_dummy(console_foreground_raw())) {
            wait_for_real = 1;
            status_note("Switch back to your console user to start Dcord.");
        }
        sleep(1);
        console_user_poll();
    }
#endif
    BOOT_STEP("console user known");
    pthread_t watcher;
    if (pthread_create(&watcher, NULL, watch_user, NULL) != 0) {
        LOG("console user: could not start watcher thread");
        log_flush(500);
        _exit(1);
    }
    pthread_detach(watcher);
    for (;;) {
        int32_t user = console_effective_user();
#ifdef __PROSPERO__
        // A dummy-first boot has no Discord owner. Keep serving the app while
        // waiting, without migrating a token or preferences into the dummy.
        while (user < 0 && (wait_for_real || console_is_dummy(console_foreground_raw()))) {
            wait_for_real = 1;
            status_note("Switch back to your console user to start Dcord.");
            sleep(1);
            user = console_effective_user();
        }
        if (wait_for_real) status_note(NULL);
        wait_for_real = 0;
#endif
        // Every account switch and fresh sign-in, including a rejected token's retry.
        // Gateway reconnects stay inside gateway_run and keep this generation.
        status_session_begin();
        use_user(user);
        gateway_switch(0);
        const int code = run_account(token, sizeof token);
        playing_forget();
        if (code == GATEWAY_SWITCH) { // the user on screen changed: their account next
            // Revoke account data before controller handback can block.
            overlay_account_reset();
            chat_reset();
            status_account_reset();
            status_state("starting");
            end_calls();
            forget_requests();
            voice_account_reset();
            overlay_account_reset();
            status_state("starting");
            continue;
        }
        if (code == 4004) {
            overlay_account_reset();
            chat_reset();
            status_account_reset();
            status_state("starting");
        }
        end_calls(); // a live broadcast holds the controller: give it back before waiting
        if (code != 4004) {
            char note[128];
            snprintf(note, sizeof note, "Discord closed the session (code %d). Quit and start the app again.", code);
            status_note(note);
            status_state("stopped");
            LOG("stopped (%d)", code);
            pause(); // keep the control API up so the app can show why and quit
        }
        LOG("token rejected, logging in again");
        forget_requests();
        app_alert("Dcord", "Signed out. Open the app to sign in again.", NULL, 1);
        voice_account_reset();
        overlay_account_reset();
        forget_token_files(NULL);
        if (refused && console_effective_user() == session_user) // not on the next one's page
            status_note(refused);
    }
}
