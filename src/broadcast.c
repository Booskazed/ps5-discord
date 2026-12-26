// SPDX-License-Identifier: AGPL-3.0-or-later
// Broadcast (broadcast.h), two backends behind one API (prefs golive_method: 0 automatic,
// 1 Remote Play). Phase 1 enables Remote Play only when a paired managed dummy
// user (CONSOLE_DUMMY_NAME) is selected; otherwise it falls back to the hardware encoder.
//
// Wireless (capture_bc.c): the picture from the capture helper payload, the sound from the
// core's own game-audio capture. No pairing, no controller takeover.
//
// Remote Play: the order matters: the core takes the USB DualSense from
// the system only once the Remote Play session is connected (the session's virtual
// pad is then the user's controller), and gives it back as soon as the session ends,
// so the user is never left without a controller. Afterwards the user presses PS to
// reconnect it to the console.
//
// Remote Play: vendored chiaki-ng (third_party/README.md), paired with the console itself
// per console user (rp_pair.c). Going live as the user on screen takes the USB controller
// over; as another console user it leaves the controller alone. USB:
// tools/ds5-usb-bridge/ds5_usb.c.
#include "broadcast.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "capture_bc.h"
#include "capture_layouts.h"
#include "capture_proto.h"
#include "encoder_check.h"
#include "web.h"
#include "chat.h"
#include "console_user.h"
#include "controller_voice.h"
#include "log.h"
#include "notify.h"
#include "prefs.h"
#include "headset_volume.h"
#include "rp_activate.h"
#include "rp_pair.h"
#include "stream.h"
#include "voice.h"
#ifdef __PROSPERO__
#include "ds5_usb.h"
#include "ds5_usb_owner.h"
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char state[16] = "off", error[160];
static _Atomic(const bc_sink *) sink;

static void set_state(const char *s, const char *why)
{
    pthread_mutex_lock(&lock);
    snprintf(state, sizeof state, "%s", s);
    if (why)
        snprintf(error, sizeof error, "%s", why);
    pthread_mutex_unlock(&lock);
}

const char *bc_state(void)
{
    // A literal, so that what the caller compares never changes under it.
    static const char *const names[] = {"off", "starting", "live", "error"};
    const char *r = "off";
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if (strcmp(state, names[i]) == 0)
            r = names[i];
    pthread_mutex_unlock(&lock);
    return r;
}

int bc_hides_messages(void)
{
    const char *s = bc_state();
    return (strcmp(s, "starting") == 0 || strcmp(s, "live") == 0) && !prefs_get("notify_live");
}

const char *bc_error(void)
{
    static _Thread_local char out[sizeof error];
    pthread_mutex_lock(&lock);
    memcpy(out, error, sizeof out);
    out[sizeof out - 1] = 0;
    pthread_mutex_unlock(&lock);
    return out;
}

// A call was joined or left: an earlier Go Live error no longer applies.
void bc_forget_error(void)
{
    pthread_mutex_lock(&lock);
    if (strcmp(state, "error") == 0) {
        snprintf(state, sizeof state, "off");
        error[0] = 0;
    }
    pthread_mutex_unlock(&lock);
}

void bc_set_sink(const bc_sink *s)
{
    sink = s;
}

// The prefs' golive_quality picks one; a broadcast keeps the one it started with.
static const struct {
    int w, h, fps;
} profiles[] = {{1280, 720, 30}, {1280, 720, 60}, {1920, 1080, 30}, {1920, 1080, 60}};
static _Atomic int profile;

// Both encoders take this once at stream start. Auto follows the account's Discord limits.
// prefs golive_bitrate n > 0 is
// n + 1 Mbit/s, kept within what stream.c tells Discord (max_bitrate: 10 at 720p, 20 at 1080p).
static const int recommended_mbps[] = {4, 6, 6, 8};
static int bitrate_for(int prof)
{
    static const int nitro_mbps[] = {6, 8, 9, 9};
    const int custom = prefs_get("golive_bitrate");
    const int premium = chat_premium_type();
    const int nitro = premium == 1 || premium == 2;
    const int cap = profiles[prof].h >= 1080 ? 20 : 10;
    int mbps = custom > 0 ? custom + 1 : nitro ? nitro_mbps[prof] :
        (recommended_mbps[prof] < 4 ? recommended_mbps[prof] : 4);
    mbps = mbps > cap ? cap : mbps;
    LOG("broadcast: bitrate %d bit/s (%s)", mbps * 1000000,
        custom > 0 ? "manual" : nitro ? "auto Nitro" : "auto no Nitro");
    return mbps * 1000000;
}

enum { WIRELESS = 1, REMOTE_PLAY = 2 };
static _Atomic int backend; // of the running (or last) Go Live
static _Atomic int probe_running; // the encoder check holds the capture helper; written under run_lock
static _Atomic int running_now; // a Go Live is running: bc_profile reads the encoder's own numbers
static _Atomic int32_t rp_target_uid = -1; // approved Remote Play target uid for the active run
static _Atomic int rp_target_dummy; // 1 when the active run was approved for dummy transport
static _Atomic int dummy_session; // 1 while a dummy Remote Play session is connected/live
#define DUMMY_HINT "If your controller stops responding, press the PS button and choose your account."

void bc_profile(int *w, int *h, int *fps)
{
    // While a Go Live waits for the encoder check to end, the numbers are still the check's.
    if (running_now && !probe_running && backend == WIRELESS && capture_actual_profile(w, h, fps))
        return;
    // Not live: the quality the next Go Live will use (the overlay's call page shows it).
    int p = running_now ? profile : prefs_get("golive_quality");
    p = p < 0 ? 0 : p > 3 ? 3 : p;
    *w = profiles[p].w;
    *h = profiles[p].h;
    *fps = profiles[p].fps;
}

// ---- which backend ---------------------------------------------------------------------------

#ifdef __PROSPERO__
static int (*usb_probe)(void) = ds5_usb_present; // 1: a DualSense is on USB (tests set theirs)
#else
static int (*usb_probe)(void);
#endif

static pthread_mutex_t usb_once = PTHREAD_MUTEX_INITIALIZER;
static time_t usb_at;
static int usb_present;

// A look at USB opens devices: at most every 2 s, only before starting Remote Play.
static int usb_pad(void)
{
    if (!usb_probe)
        return 0;
    pthread_mutex_lock(&usb_once);
    if (time(NULL) - usb_at >= 2 || !usb_at) {
        usb_present = usb_probe();
        usb_at = time(NULL);
    }
    const int r = usb_present;
    pthread_mutex_unlock(&usb_once);
    return r;
}

void bc_set_usb_probe(int (*probe)(void))
{
    usb_probe = probe;
    usb_at = 0; // look again
}

int bc_rp_is_mine(int32_t user, int32_t foreground_raw)
{
    return user >= 0 && !console_is_dummy(user) && user == foreground_raw;
}

int bc_dummy_active(void)
{
    return dummy_session != 0;
}

const char *bc_notice(void)
{
    // Usually not needed (console tests 2026-12-11), but sometimes the controller stays with the
    // dummy's session until the user picks their account once.
    return dummy_session ? DUMMY_HINT : "";
}

// Each backend has its own H.265 switch. Downloaded encoder layouts need a picture on this firmware.
static _Atomic int encoder_h265_status;

static int codec_h265(int b)
{
    if (b == REMOTE_PLAY)
        return prefs_get("golive_rp_hevc");
    if (!prefs_get("golive_h265"))
        return 0;
    uint32_t fw = capture_firmware();
    return (cap_hardware_h265(fw) || capture_layouts_has_hevc(fw)) &&
           (cap_hardware_h265(fw) || encoder_h265_status == ENCODER_WORKS);
}

// Phase-1 backend choice: allow Remote Play only when a paired managed dummy user is selected;
// otherwise fall back to the hardware encoder. Snapshot the approved target uid and the
// chosen backend's codec together.
static _Atomic int encoder_status; // 1 works, 2 failed; status reads never perform file IO

static int32_t ready_dummy(void)
{
    int32_t user = rp_used();
    return user >= 0 && console_is_dummy(user) && rp_has_account(user) ? user : -1;
}

// Ready to stream now, for deciding the lasting default: reads the PS5's own settings, so
// never under run_lock.
static int32_t usable_dummy(void)
{
    int32_t user = ready_dummy();
    return user >= 0 && !rp_activate_restart_needed() && rp_activate_remote_play_on() == 1 ? user : -1;
}

static int choose_backend(int log_fallback, int32_t *target_uid, int *target_dummy, int *h265)
{
    if (target_uid)
        *target_uid = -1;
    if (target_dummy)
        *target_dummy = 0;
    const int method = prefs_get("golive_method");
    int b = WIRELESS;
    const int32_t user = method == 1 || encoder_status == ENCODER_FAILED ? ready_dummy() : -1;
    if (user >= 0) {
        if (target_uid)
            *target_uid = user;
        if (target_dummy)
            *target_dummy = 1;
        b = REMOTE_PLAY;
        if (method != 1 && log_fallback)
            LOG("broadcast: encoder failed; automatically switching to Remote Play");
    } else if (method == 1 && log_fallback)
        LOG("broadcast: Remote Play requested, but no paired dummy user (%s) is selected; "
            "falling back to hardware encoder",
            CONSOLE_DUMMY_NAME);
    if (h265)
        *h265 = codec_h265(b);
    return b;
}

int bc_needs_pairing(void)
{
    return running_now ? backend == REMOTE_PLAY : choose_backend(0, NULL, NULL, NULL) == REMOTE_PLAY;
}

// What start/stop/worker share; each backend's run() below uses them.
static _Atomic int want, running, holding;
static _Atomic int video_h265; // snapshotted with the actual backend, never changed during run()

int bc_video_h265(void)
{
    int h265 = 0;
    if (running_now)
        return video_h265 != 0;
    choose_backend(0, NULL, NULL, &h265);
    return h265 != 0;
}
// bc_start's test-and-set of running, and the worker's way out: two presses on two request
// threads must not both start a session on the one struct of the Remote Play backend.
static pthread_mutex_t run_lock = PTHREAD_MUTEX_INITIALIZER;
static int exiting; // the worker is past run(): a start now would find nothing to keep it
static int user_changed; // guarded by run_lock; applies only to the current run
static unsigned starts; // bc_start calls: one during run()'s teardown runs it again

// Probe and Go Live reserve the same capture runner before launching either backend.
static encoder_check encoder, encoder_h265;
static int probe_h265, pending_h265, enable_h265, chain_h265;
static int32_t enable_user; // who switched H.265 on: the setting is saved for nobody else
static const char *h265_attempt = "";
static char encoder_h265_path[1024];
static char encoder_path[1024], encoder_layouts[1024];
// Serializes layout reads and persistence; always acquired outside run_lock.
static pthread_mutex_t encoder_io_lock = PTHREAD_MUTEX_INITIALIZER;
static int encoder_initialized, probe_cancel, encoder_quitting;
static int probe_picture;
static uint64_t probe_started, manual_at;
static uint64_t probe_clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec;
}
static pthread_cond_t probe_done = PTHREAD_COND_INITIALIZER;

static void encoder_publish(void)
{
    encoder_status = encoder.state;
    encoder_h265_status = encoder_h265.state;
}

void bc_encoder_init(const char *dir, const char *version)
{
    (void)version; // Only a new layout warrants retrying a refused encoder.
    snprintf(encoder_path, sizeof encoder_path, "%s/golive-encoder", dir);
    snprintf(encoder_layouts, sizeof encoder_layouts, "%s/capture-layouts.bin", dir);
    uint32_t fw = capture_firmware();
    encoder_keys keys = encoder_check_keys(fw, encoder_layouts);
    encoder_check_init(&encoder, fw, keys.h264);
    encoder_check_load(&encoder, encoder_path);
    snprintf(encoder_h265_path, sizeof encoder_h265_path, "%s/golive-encoder-h265", dir);
    encoder_check_init(&encoder_h265, fw, keys.h265);
    encoder_check_load(&encoder_h265, encoder_h265_path);
    if (encoder_h265.state != ENCODER_WORKS)
        encoder_check_init(&encoder_h265, fw, keys.h265);
    h265_attempt = "";
    pending_h265 = enable_h265 = chain_h265 = probe_h265 = 0;
    encoder_publish();
    encoder_initialized = 1;
    if (encoder.refusals && encoder.state == ENCODER_NONE) bc_encoder_pairing_changed();
}

// Caller holds encoder_io_lock, never run_lock. Pairing lookup also reads files.
static encoder_keys encoder_layout_keys(void)
{
    return encoder_initialized ? encoder_check_keys(encoder.firmware, encoder_layouts) : (encoder_keys){0};
}

static encoder_keys encoder_refresh(void)
{
    pthread_mutex_lock(&encoder_io_lock);
    encoder_keys keys = encoder_layout_keys();
    // Only results and refreshes write refusal evidence, both under encoder_io_lock.
    int paired = encoder.state == ENCODER_NONE && encoder.refusals &&
                 console_dummy_user() >= 0 && usable_dummy() >= 0;
    encoder_check saved;
    pthread_mutex_lock(&run_lock);
    int changed = encoder_initialized && encoder_check_refresh(&encoder, keys.h264);
    if (encoder_initialized) encoder_check_refresh(&encoder_h265, keys.h265);
    if (paired) changed |= encoder_check_paired(&encoder);
    encoder_publish();
    saved = encoder;
    pthread_mutex_unlock(&run_lock);
    if (changed && encoder_check_save(&saved, encoder_path))
        LOG("encoder check: could not save change");
    pthread_mutex_unlock(&encoder_io_lock);
    return keys;
}

void bc_encoder_pairing_changed(void)
{
    encoder_refresh();
}

// run_lock held. A press counts for a few seconds: the tick that reads it may start late
// (the core can wait a minute for a user at boot), and the test must not come as a surprise.
static int press_fresh(void)
{
    return (encoder.manual || pending_h265) && probe_clock() - manual_at <= 5;
}

const char *bc_encoder_state(void)
{
    pthread_mutex_lock(&run_lock);
    const char *state = encoder.stuck_current ? "stuck" :
        (probe_running && !probe_h265) || (press_fresh() && !pending_h265) ? "testing" :
        encoder.state != ENCODER_NONE ? encoder_check_status(&encoder) :
        encoder.refusals == 1 ? "refused" : "";
    pthread_mutex_unlock(&run_lock);
    return state;
}

int bc_encoder_failed(void)
{
    return encoder_status == ENCODER_FAILED;
}

static int h265_layout(void)
{
    uint32_t fw = capture_firmware();
    return cap_hardware_h265(fw) || capture_layouts_has_hevc(fw);
}

int bc_encoder_download_skip(void)
{
    return encoder_status == ENCODER_WORKS && encoder_h265_status == ENCODER_WORKS && h265_layout();
}

const char *bc_encoder_h265_state(void)
{
    int layout = h265_layout();
    int untested = prefs_get("golive_h265") && prefs_get("golive_method") == 0 &&
                   encoder_status != ENCODER_FAILED && !cap_hardware_h265(capture_firmware());
    pthread_mutex_lock(&run_lock);
    if (layout && !strcmp(h265_attempt, "unavailable")) h265_attempt = ""; // the layout has arrived since
    const char *state = encoder.stuck_current ? "stuck" :
        (probe_running && probe_h265) || (pending_h265 && press_fresh()) ? "testing" :
        encoder_h265.state == ENCODER_WORKS ? "ok" :
        !*h265_attempt && untested ? (layout ? "untested" : "unavailable") : h265_attempt;
    pthread_mutex_unlock(&run_lock);
    return state;
}

int bc_encoder_h265_enable(int32_t user, int on)
{
    if (!on) {
        pthread_mutex_lock(&encoder_io_lock);
        pthread_mutex_lock(&run_lock);
        pending_h265 = enable_h265 = chain_h265 = 0;
        if (probe_running && probe_h265) probe_cancel = 1;
        h265_attempt = "";
        pthread_mutex_unlock(&run_lock);
        prefs_set_many(user, &(pref_update){"golive_h265", 0}, 1);
        pthread_mutex_unlock(&encoder_io_lock);
        return 0;
    }
    encoder_refresh();
    int layout = h265_layout();
    int fallback = encoder_status == ENCODER_FAILED;
    int call = voice_wanted(), leaving = voice_wait_stopped(0) != 0;
    pthread_mutex_lock(&run_lock);
    int usable = fallback || (layout && encoder_h265.state == ENCODER_WORKS);
    if (usable) {
        h265_attempt = "";
        pthread_mutex_unlock(&run_lock);
        return 1;
    }
    if (encoder.stuck_current) h265_attempt = "stuck";
    else if (call) h265_attempt = "busy"; // tells the user to leave the call
    else if (leaving || running || want) h265_attempt = "unknown";
    else if (probe_running) {
        if (!probe_h265) h265_attempt = "unknown"; // a second press must not hide this test's result
    }
    else if (!layout) h265_attempt = "unavailable";
    else {
        pending_h265 = enable_h265 = 1;
        enable_user = user;
        manual_at = probe_clock();
        h265_attempt = "testing";
    }
    pthread_mutex_unlock(&run_lock);
    if (!bc_encoder_download_skip()) capture_layouts_refresh_async();
    return 0;
}

void bc_encoder_check_again(void)
{
    encoder_refresh();
    int layout = h265_layout();
    int pref = prefs_get("golive_h265");
    pthread_mutex_lock(&run_lock);
    if (encoder_initialized && !probe_running && !encoder_quitting && !encoder.stuck_current) {
        chain_h265 = pref && layout && encoder_h265.state != ENCODER_WORKS;
        if (encoder_check_again(&encoder)) manual_at = probe_clock();
        else if (chain_h265 && encoder.state == ENCODER_WORKS) {
            pending_h265 = 1;
            manual_at = probe_clock();
            chain_h265 = 0;
        }
    }
    pthread_mutex_unlock(&run_lock);
    if (!bc_encoder_download_skip()) capture_layouts_refresh_async();
}

// Returns the Remote Play user this start may fall back to, or -1. A proven encoder may
// only be busy: its first refusal moves this stream, not the saved choice.
static int32_t encoder_result(enum encoder_result result, uint64_t tested_key, int h265)
{
    pthread_mutex_lock(&encoder_io_lock);
    int32_t fallback = !h265 && result == ENCODER_REFUSED ? usable_dummy() : -1;
    encoder_keys keys = encoder_layout_keys();
    uint64_t key = h265 ? keys.h265 : keys.h264;
    encoder_check saved;
    pthread_mutex_lock(&run_lock);
    encoder_check *record = h265 ? &encoder_h265 : &encoder;
    if (encoder_initialized) encoder_check_refresh(record, key);
    // Only Check again can undo a failure on this layout, even if pairing is temporarily lost.
    // Avoid rewriting an unchanged success on the first picture of every Go Live.
    if (result == ENCODER_OK && ((!probe_running && record->state == ENCODER_FAILED) ||
        (record->state == ENCODER_WORKS && !record->refusals && !encoder.stuck_current))) {
        pthread_mutex_unlock(&run_lock);
        pthread_mutex_unlock(&encoder_io_lock);
        return -1;
    }
    // The helper opens layouts itself. Never charge ambiguous failures to
    // the new bytes. A live jam still forbids another probe in this core run.
    if (tested_key != key && result != ENCODER_OK) {
        if (result == ENCODER_STUCK) encoder.stuck_current = 1;
        result = ENCODER_UNKNOWN;
    }
    if (h265) {
        h265_attempt = result == ENCODER_OK ? "ok" : result == ENCODER_REFUSED ? "refused" :
                       result == ENCODER_STUCK ? "stuck" : "unknown";
        if (result == ENCODER_REFUSED) {
            *record = (encoder_check){.firmware = record->firmware, .key = record->key};
        } else if (result == ENCODER_OK) {
            encoder_check_result(record, result, time(NULL));
            encoder.stuck_current = 0;
        }
        if (result == ENCODER_STUCK) encoder.stuck_current = 1;
    } else {
        encoder_check_result(record, result, time(NULL));
        if (result != ENCODER_UNKNOWN) record->key = key; // what was tested: a layout that comes back gets its own chance
        if (fallback >= 0) encoder_check_paired(record);
    }
    encoder_publish();
    saved = *record;
    pthread_mutex_unlock(&run_lock);
    if (encoder_initialized && encoder_check_save(&saved, h265 ? encoder_h265_path : encoder_path))
        LOG("encoder check: could not save result");
    pthread_mutex_unlock(&encoder_io_lock);
    LOG("encoder check: %s", result == ENCODER_OK ? "ok" : result == ENCODER_REFUSED ? "refused" :
        result == ENCODER_STUCK ? "stuck" : "unknown");
    return fallback;
}

static int probe_wanted(void)
{
    pthread_mutex_lock(&run_lock);
    int go = !probe_cancel && !probe_picture && !want && !encoder_quitting &&
             probe_clock() - probe_started < 45;
    pthread_mutex_unlock(&run_lock);
    int32_t user = console_foreground_raw();
    return go && !voice_wanted() && voice_wait_stopped(0) == 0 &&
           user >= 0 && !console_is_dummy(user) && web_encoder_available();
}

static void probe_live(void)
{
    pthread_mutex_lock(&run_lock);
    probe_picture = 1;
    pthread_mutex_unlock(&run_lock);
}

static void probe_video(const uint8_t *p, size_t n, int key)
{
    (void)p; (void)n; (void)key;
}

static void *encoder_probe(void *arg)
{
    (void)arg;
    encoder_keys keys = encoder_refresh();
    const uint64_t key = probe_h265 ? keys.h265 : keys.h264;
    if (probe_wanted()) {
        const capture_params p = {.width = 1280, .height = 720, .fps = 30, .bitrate = 6000000,
            .h265 = probe_h265, .no_audio = 1, .keep_going = probe_wanted, .video = probe_video, .live = probe_live};
        if (probe_h265) LOG("encoder check: starting H.265 probe, 1280x720 at 30 fps, 6000000 bit/s");
        else LOG("encoder check: starting H.264 probe, 1280x720 at 30 fps, 6000000 bit/s");
        (void)capture_run(&p);
        // capture_run invokes probe_live synchronously on this thread. All other
        // probe_picture accesses hold run_lock; no next probe starts before we finish.
        int refusal = capture_refusal();
        enum encoder_result result = refusal == CAPTURE_REFUSED_STUCK ? ENCODER_STUCK :
            probe_picture ? ENCODER_OK :
            refusal == CAPTURE_REFUSED_UNSUPPORTED && probe_wanted() ? ENCODER_REFUSED : ENCODER_UNKNOWN;
        encoder_result(result, key, probe_h265);
    } else encoder_result(ENCODER_UNKNOWN, key, probe_h265);
    pthread_mutex_lock(&encoder_io_lock);
    pthread_mutex_lock(&run_lock);
    int set_pref = probe_h265 && enable_h265 &&
                   encoder_h265.state == ENCODER_WORKS;
    int clear_pref = probe_h265 && (!strcmp(h265_attempt, "refused") || encoder.stuck_current);
    int next_h265 = !probe_h265 && chain_h265 && encoder.state == ENCODER_WORKS && !probe_cancel;
    chain_h265 = 0;
    if (probe_h265) enable_h265 = 0;
    const int32_t user = enable_user;
    pthread_mutex_unlock(&run_lock);
    if (set_pref) prefs_set_many(user, &(pref_update){"golive_h265", 1}, 1);
    else if (clear_pref) prefs_set("golive_h265", 0); // the console cannot do it, whoever plays
    pthread_mutex_lock(&run_lock);
    if (next_h265 && !probe_cancel && !want && !encoder_quitting) {
        pending_h265 = 1;
        manual_at = probe_clock();
    }
    probe_running = 0;
    pthread_cond_broadcast(&probe_done);
    pthread_mutex_unlock(&run_lock);
    pthread_mutex_unlock(&encoder_io_lock);
    return NULL;
}

void bc_encoder_tick(void)
{
    encoder_refresh();
    int32_t user = console_foreground_raw();
    int call = voice_wanted();
    int eligible = !call && voice_wait_stopped(0) == 0 && user >= 0 &&
                   !console_is_dummy(user) && web_encoder_available();
    pthread_mutex_lock(&run_lock);
    if (!eligible && probe_running) probe_cancel = 1;
    int pending = press_fresh();
    int next_h265 = pending_h265;
    pending_h265 = 0;
    encoder.manual = 0; // Each click expires at this tick.
    if (!encoder_initialized || !eligible || encoder_quitting || running || want || probe_running ||
        !pending || encoder.stuck_current) {
        if (next_h265) {
            // Only a press on the switch is answered; Check again leaves the switch as it was.
            h265_attempt = !enable_h265 ? "" : encoder.stuck_current ? "stuck" :
                           call ? "busy" : "unknown";
            enable_h265 = 0;
        }
        pthread_mutex_unlock(&run_lock);
        return;
    }
    probe_h265 = next_h265;
    probe_running = 1;
    probe_cancel = probe_picture = 0;
    probe_started = probe_clock();
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int failed = pthread_create(&t, &attr, encoder_probe, NULL);
    pthread_attr_destroy(&attr);
    if (failed) {
        probe_running = 0;
        if (probe_h265) { h265_attempt = "unknown"; enable_h265 = 0; }
    }
    pthread_mutex_unlock(&run_lock);
}

int bc_encoder_busy(void)
{
    pthread_mutex_lock(&run_lock);
    int busy = probe_running;
    pthread_mutex_unlock(&run_lock);
    return busy;
}

void bc_encoder_shutdown(void)
{
    pthread_mutex_lock(&run_lock);
    encoder_quitting = probe_cancel = 1;
    pthread_mutex_unlock(&run_lock);
}

// ---- the wireless backend ----------------------------------------------------------------------

static int wireless_wanted(void)
{
    return want && voice_wanted();
}

static void wireless_video(const uint8_t *au, size_t n, int key)
{
    const bc_sink *s = sink;
    if (s && s->video)
        s->video(au, n, key);
}

static void wireless_audio(const uint8_t *opus, size_t n)
{
    const bc_sink *s = sink;
    if (s && s->audio)
        s->audio(opus, n);
}

static int wireless_picture;
static void wireless_live(void)
{
    if (!wireless_picture) encoder_result(ENCODER_OK, 0, video_h265);
    wireless_picture = 1;
    set_state("live", "");
}

static const char *run_wireless(int32_t *fallback)
{
    encoder_keys keys = encoder_refresh();
    const uint64_t tested_key = video_h265 ? keys.h265 : keys.h264;
    wireless_picture = 0;
    const capture_params p = {.width = profiles[profile].w,
                              .height = profiles[profile].h,
                              .fps = profiles[profile].fps,
                              .bitrate = bitrate_for(profile),
                              .h265 = video_h265 != 0,
                              .keep_going = wireless_wanted,
                              .video = wireless_video,
                              .audio = wireless_audio,
                              .live = wireless_live};
    LOG("broadcast: wireless capture, %dx%d at %d fps, %d bit/s", p.width, p.height, p.fps, p.bitrate);
    const char *why = capture_run(&p);
    const int refusal = capture_refusal();
    if (refusal == CAPTURE_REFUSED_STUCK)
        encoder_result(ENCODER_STUCK, tested_key, p.h265);
    else if (refusal == CAPTURE_REFUSED_UNSUPPORTED && !wireless_picture) // after a picture it is only busy
        *fallback = encoder_result(ENCODER_REFUSED, tested_key, p.h265);
    const int h265_error = why && !strcmp(why, CAP_HEVC_ERROR);
    if (p.h265 && !wireless_picture && (refusal != CAPTURE_REFUSED_NONE || h265_error)) {
        const int off = prefs_set("golive_h265", 0) == 0;
        if (h265_error && off) why = "H.265 didn't work, so it's now off. Go Live again to use H.264.";
    }
    if (!why && want && !voice_wanted())
        return NULL; // the call ended: Go Live with it
    return why;
}

#ifndef __PROSPERO__
static const char *run(int32_t target_uid, int is_dummy)
{
    (void)target_uid;
    (void)is_dummy;
    return "Broadcasting needs the console.";
}

static void rp_request_keyframe(void)
{
}

static void rp_stop(void)
{
}

static void rp_rescue(void)
{
}

static const char *rp_controller(void)
{
    return "ok";
}

#else

#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chiaki/regist.h>
#include <chiaki/session.h>

#include "ds5_usb.h"
#include "voice.h"
#include "voice_audio.h"

static ChiakiSession session;
static _Atomic int connected, quit, ds5_done, live, remote_play_off;
static _Atomic ChiakiQuitReason quit_reason;
static unsigned frames, audio_frames, keyframes, lost_frames;

static void rp_log(ChiakiLogLevel level, const char *msg, void *user)
{
    (void)user;
    // Chiaki logs the application reason but reports this one as SESSION_REQUEST_UNKNOWN.
    if (level == CHIAKI_LOG_ERROR && strstr(msg, "Reported Application Reason: 0x80108b12 ("))
        remote_play_off = 1;
    LOG("remote play: %s", msg);
}

static void event_cb(ChiakiEvent *e, void *user)
{
    (void)user;
    if (e->type == CHIAKI_EVENT_CONNECTED)
        connected = 1;
    else if (e->type == CHIAKI_EVENT_QUIT) {
        LOG("broadcast: Remote Play ended (%s)", chiaki_quit_reason_string(e->quit.reason));
        quit_reason = e->quit.reason;
        quit = 1;
    } else if (e->type == CHIAKI_EVENT_LOGIN_PIN_REQUEST)
        quit = 1;
}

// One Annex-B access unit; H.265 key pictures use IDR/CRA types 19, 20, 21.
static int has_idr(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i + 3 < n; i++) {
        if (b[i] != 0 || b[i + 1] != 0 || b[i + 2] != 1)
            continue;
        const int t = video_h265 ? (b[i + 3] >> 1) & 0x3f : b[i + 3] & 0x1f;
        if (video_h265 ? (i + 4 < n && (t == 19 || t == 20 || t == 21)) : (t == 5 || t == 7))
            return 1;
    }
    return 0;
}

static bool video_cb(uint8_t *buf, size_t size, int32_t frames_lost, bool recovered, void *user)
{
    (void)recovered;
    if (frames_lost > 0)
        lost_frames += (unsigned)frames_lost; // chiaki's count of frames Remote Play never delivered
    (void)user;
    int key = has_idr(buf, size);
    frames++;
    keyframes += key;
    const bc_sink *s = sink;
    if (s && s->video)
        s->video(buf, size, key);
    return true;
}

static void audio_header_cb(ChiakiAudioHeader *h, void *user)
{
    (void)user;
    LOG("broadcast: game audio %u ch %u Hz, %u samples per frame", h->channels, h->rate, h->frame_size);
}

static void audio_frame_cb(uint8_t *buf, size_t size, void *user)
{
    (void)user;
    audio_frames++;
    const bc_sink *s = sink;
    if (s && s->audio)
        s->audio(buf, size);
}

// live changes under it: a keyframe request (a stream thread) never reaches a session
// being torn down.
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;

static void rp_request_keyframe(void)
{
    pthread_mutex_lock(&live_lock);
    if (live)
        chiaki_session_request_idr(&session);
    pthread_mutex_unlock(&live_lock);
}

// DualSense USB report 0x01 to chiaki's controller state.
static void to_chiaki(const uint8_t *r, ChiakiControllerState *st)
{
    static const uint32_t dpad[8] = {
        CHIAKI_CONTROLLER_BUTTON_DPAD_UP,
        CHIAKI_CONTROLLER_BUTTON_DPAD_UP | CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT,
        CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT,
        CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT | CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN,
        CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN,
        CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN | CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT,
        CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT,
        CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT | CHIAKI_CONTROLLER_BUTTON_DPAD_UP,
    };
    static const struct {
        uint8_t byte, bit;
        uint32_t button;
    } map[] = {
        {8, 0x10, CHIAKI_CONTROLLER_BUTTON_BOX},   {8, 0x20, CHIAKI_CONTROLLER_BUTTON_CROSS},
        {8, 0x40, CHIAKI_CONTROLLER_BUTTON_MOON},  {8, 0x80, CHIAKI_CONTROLLER_BUTTON_PYRAMID},
        {9, 0x01, CHIAKI_CONTROLLER_BUTTON_L1},    {9, 0x02, CHIAKI_CONTROLLER_BUTTON_R1},
        {9, 0x10, CHIAKI_CONTROLLER_BUTTON_SHARE}, {9, 0x20, CHIAKI_CONTROLLER_BUTTON_OPTIONS},
        {9, 0x40, CHIAKI_CONTROLLER_BUTTON_L3},    {9, 0x80, CHIAKI_CONTROLLER_BUTTON_R3},
        {10, 0x01, CHIAKI_CONTROLLER_BUTTON_PS},   {10, 0x02, CHIAKI_CONTROLLER_BUTTON_TOUCHPAD},
    };
    chiaki_controller_state_set_idle(st);
    if ((r[8] & 0x0f) < 8)
        st->buttons |= dpad[r[8] & 0x0f];
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++)
        if (r[map[i].byte] & map[i].bit)
            st->buttons |= map[i].button;
    st->left_x = (int16_t)((r[1] - 128) * 256);
    st->left_y = (int16_t)((r[2] - 128) * 256);
    st->right_x = (int16_t)((r[3] - 128) * 256);
    st->right_y = (int16_t)((r[4] - 128) * 256);
    st->l2_state = r[5];
    st->r2_state = r[6];
}

// ---- the USB controller (callbacks run on its thread and must not block) ---------

static void usb_log(void *user, const char *message)
{
    (void)user;
    LOG("broadcast: %s", message);
}

static void usb_controller(void *user, const ds5_usb_controller *decoded, const uint8_t report[64])
{
    (void)user;
    (void)decoded;
    ChiakiControllerState st;
    to_chiaki(report, &st);
    chiaki_session_set_controller_state(&session, &st);
}

static void usb_mic(void *user, const int16_t *mono, size_t n, int muted)
{
    (void)user;
    (void)muted; // already silence while the mute button is on
    vau_ext_mic(VAU_EXT_REMOTE_PLAY, mono, n);
}

static size_t usb_playback(void *user, int16_t *stereo, size_t n)
{
    size_t got = vau_ext_playback(VAU_EXT_REMOTE_PLAY, stereo, n);
    headset_volume_apply(user, stereo, got, 2, prefs_get("headset_volume"));
    return got;
}

static int usb_service(void *user)
{
    (void)user;
    return want && !quit ? 0 : 1;
}

static void *usb_main(void *arg)
{
    (void)arg;
    // parked: enable controller USB audio before restoring the Remote Play bridge.
    if (!cv_usb_audio_enabled()) { ds5_done = 1; return NULL; }
    ds5_usb_owner owner = DS5_USB_OWNER_INIT;
    int acquired = 1;
    for (int i = 0; i < 300 && want && !quit; ++i) { // 30 s: the worker deletes its pad and hands back first
        acquired = ds5_usb_owner_try(&owner, DS5_USB_OWNER_DIR, "remote_play", usb_log, NULL);
        if (acquired != 1)
            break;
        usleep(100000);
    }
    if (acquired || !want || quit) {
        if (!acquired)
            (void)ds5_usb_owner_release(&owner, 1); // No takeover occurred.
        LOG("broadcast: USB ownership unavailable or cancelled (%d)", acquired);
        ds5_done = 1;
        return NULL;
    }
    holding = 1;
    (void)vau_ext_acquire(VAU_EXT_REMOTE_PLAY);
    ds5_usb_config config;
    ds5_usb_default_config(&config);
    config.duration_ms = 0; // until the broadcast ends
    const ds5_usb_callbacks callbacks = {.log = usb_log, .controller = usb_controller, .microphone = usb_mic,
                                         .playback = usb_playback, .service = usb_service};
    ds5_usb_stats stats = {0};
    headset_volume volume = {0};
    int r = ds5_usb_run(&config, &callbacks, &volume, &stats);
    int verified = ds5_usb_handback_verified();
    if (!verified) {
        LOG("broadcast: handback not verified; recovering before releasing USB lock");
        verified = ds5_usb_recover() == DS5_USB_OK;
    }
    if (ds5_usb_owner_release(&owner, verified))
        LOG("broadcast: could not update USB taken marker");
    holding = 0; // The lock, including physical recovery, is now released.
    LOG("broadcast: controller released (%d): mic %llu frames, played %llu, %llu reports", r,
        (unsigned long long)stats.microphone_frames, (unsigned long long)stats.playback_frames,
        (unsigned long long)stats.controller_reports);
    ds5_done = 1;
    return NULL;
}

// ---- the session -------------------------------------------------------------------

static const char *run_once(int32_t target_uid, int is_dummy, int *retry)
{
    *retry = 0;
    ChiakiRegisteredHost host;
    uint64_t id = 0;
    int mine = 0; // Go Live as the user on screen: the USB controller plays through the session
    if (target_uid < 0 || rp_load_user(target_uid, &host, sizeof host, &id, &mine) != 0)
        return "Remote Play is not paired with this console.";
    if (is_dummy || console_is_dummy(target_uid))
        mine = 0; // dummy-approved transport never claims the player's controller, regardless of foreground

    if (!rp_chiaki_ready())
        return "Remote Play could not start.";

    static ChiakiLog log;
    chiaki_log_init(&log, CHIAKI_LOG_ERROR | CHIAKI_LOG_WARNING, rp_log, NULL);
    ChiakiConnectInfo info;
    memset(&info, 0, sizeof info);
    info.ps5 = true;
    info.host = "127.0.0.1";
    memcpy(info.regist_key, host.rp_regist_key, sizeof info.regist_key);
    memcpy(info.morning, host.rp_key, sizeof info.morning);
    // Remote Play presets stop at 1080p; HEVC is SDR.
    chiaki_connect_video_profile_preset(&info.video_profile,
                                        profiles[profile].h == 1080 ? CHIAKI_VIDEO_RESOLUTION_PRESET_1080p
                                                                    : CHIAKI_VIDEO_RESOLUTION_PRESET_720p,
                                        profiles[profile].fps == 60 ? CHIAKI_VIDEO_FPS_PRESET_60
                                                                    : CHIAKI_VIDEO_FPS_PRESET_30);
    info.video_profile.codec = video_h265 ? CHIAKI_CODEC_H265 : CHIAKI_CODEC_H264;
    // chiaki's presets (10/15 Mbit/s) outran a viewer's ~4 Mbit/s estimate and turned blocky
    // (console test 2026-12-10): use the same Auto or manual bitrate as wireless.
    info.video_profile.bitrate = (unsigned)(bitrate_for(profile) / 1000); // kbit/s
    info.packet_loss_max = 0.05;
    info.enable_idr_on_fec_failure = true;
    for (int i = 0; i < 8; i++)
        info.psn_account_id[i] = (uint8_t)(id >> (8 * i));

    connected = quit = ds5_done = dummy_session = remote_play_off = 0;
    quit_reason = CHIAKI_QUIT_REASON_NONE;
    frames = audio_frames = keyframes = lost_frames = 0;
    if (chiaki_session_init(&session, &info, &log) != CHIAKI_ERR_SUCCESS)
        return "Remote Play could not start.";
    chiaki_session_set_event_cb(&session, event_cb, NULL);
    chiaki_session_set_video_sample_cb(&session, video_cb, NULL);
    ChiakiAudioSink audio = {NULL, audio_header_cb, audio_frame_cb};
    chiaki_session_set_audio_sink(&session, &audio);
    const char *why = NULL;
    const int reserve_controller = mine && want && vau_remote_play_reserve();
    if (mine && want && !reserve_controller)
        why = "Remote Play is still releasing the controller.";
    if (reserve_controller) {
        for (int i = 0; i < 300 && want && cv_holds_controller(); ++i)
            usleep(100000);
        if (cv_holds_controller())
            why = "Controller audio is still releasing. Try Go Live again.";
    }
    const int started = !why && want && chiaki_session_start(&session) == CHIAKI_ERR_SUCCESS;
    if (!started && !why && want)
        why = "Remote Play could not start.";
    for (int i = 0; !why && !connected && !quit && want && i < 200; i++) // 20 s
        usleep(100000);
    if (!why && !connected && quit)
        why = is_dummy && (remote_play_off || rp_activate_remote_play_on() == 0)
            ? "Remote Play is off for " CONSOLE_DUMMY_NAME ". Turn it on in Settings > System > Remote Play."
            : "Remote Play refused the session.";
    else if (!why && !connected && want)
        why = "Remote Play did not answer.";

    *retry = started && !connected && quit && want &&
             quit_reason == CHIAKI_QUIT_REASON_SESSION_REQUEST_RP_IN_USE;

    pthread_t usb;
    int usb_running = 0;
    if (!why && connected) {
        if (mine && want) { // not when Go Live was stopped (or the core quit) meanwhile
            LOG("broadcast: Remote Play connected, taking the controller");
            usb_running = pthread_create(&usb, NULL, usb_main, NULL) == 0;
            if (!usb_running)
                why = "The controller USB thread could not start.";
        } else if (is_dummy) {
            LOG("broadcast: Remote Play connected as dummy user (%s); the controller stays yours",
                CONSOLE_DUMMY_NAME);
            dummy_session = 1;
            app_alert("Go Live", DUMMY_HINT, NULL, 0);
        } else // another console user's session: the controller stays the user's own
            LOG("broadcast: Remote Play connected as another console user; the controller stays yours");
        pthread_mutex_lock(&live_lock);
        live = 1;
        pthread_mutex_unlock(&live_lock);
        set_state("live", "");
        unsigned tick = 0;
        while (!why && want && !quit && !(usb_running && ds5_done) && voice_wanted()) {
            usleep(200000);
            if (++tick % 25 == 0)
                LOG("broadcast: %u video frames (%u keyframes, %u lost), %u audio frames", frames, keyframes,
                    lost_frames, audio_frames);
        }
        pthread_mutex_lock(&live_lock);
        live = 0;
        pthread_mutex_unlock(&live_lock);
        dummy_session = 0;
        if (usb_running && ds5_done && want && !quit)
            why = "Plug the controller in by USB to broadcast.";
        else if (quit && want)
            why = "Remote Play ended.";
    }
    if (usb_running) {
        // The hand-back runs on the USB thread; a wedged ioctl must not keep the pad (and
        // Quit) waiting for ever: after 10 s re-enumerate it from here.
        ds5_usb_request_stop();
        for (int i = 0; i < 100 && !ds5_done; i++)
            usleep(100000);
        if (!ds5_done) {
            LOG("broadcast: the controller's USB thread is stuck, re-enumerating it");
            ds5_usb_rescue();
            for (int i = 0; i < 20 && !ds5_done; i++)
                usleep(100000);
        }
        if (!ds5_done) {
            vau_remote_play_release(0);
            LOG("broadcast: USB thread still stuck; keeping reservation, USB lock and session until it exits");
        }
        // Retain the session too: a delayed USB callback must not touch a freed session.
        // This broadcast worker is already detached; stop/API callers remain nonblocking.
        int joined = pthread_join(usb, NULL);
        if (joined) {
            LOG("broadcast: USB join failed (%d); keeping reservation and session", joined);
            return "The controller USB thread could not be joined. Restart the core.";
        }
    }
    if (usb_running)
        vau_ext_release(VAU_EXT_REMOTE_PLAY);
    if (started) { // its thread exists only then
        chiaki_session_stop(&session);
        chiaki_session_join(&session);
    }
    chiaki_session_fini(&session);
    if (reserve_controller)
        vau_remote_play_release(1);
    return why;
}

static const char *run(int32_t target_uid, int is_dummy)
{
    const char *why = NULL;
    for (int attempt = 0; attempt < 3 && want; ++attempt) {
        int retry;
        why = run_once(target_uid, is_dummy, &retry);
        if (!retry || attempt == 2 || !want) break;
        LOG("broadcast: Remote Play still in use; retrying in 2 seconds");
        for (int i = 0; i < 20 && want; ++i)
            usleep(100000);
    }
    return want ? why : NULL;
}

// ---- Remote Play: what the common parts below call -------------------------------------------

static void rp_stop(void)
{
}

static void rp_rescue(void)
{
    ds5_usb_rescue();
}

static const char *rp_controller(void)
{
    static const char *last = "ok";
    static time_t at;
    static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
    // Both processes publish handback history. Never scan while either owns USB.
    if (strcmp(bc_state(), "off") != 0 && strcmp(bc_state(), "error") != 0)
        return last;
    if (!bc_rp_is_mine(rp_used(), rp_foreground()))
        return "ok";
    if (ds5_usb_owner_busy(DS5_USB_OWNER_DIR))
        return last;
    pthread_mutex_lock(&once);
    if (time(NULL) - at >= 2) { // the app asks every poll; a scan opens USB devices
        static const char *const names[] = {"ok", "replug", "unknown"};
        last = names[ds5_usb_replug_state()];
        at = time(NULL);
    }
    const char *r = last;
    pthread_mutex_unlock(&once);
    return r;
}
#endif

// ---- start, stop, the worker (both backends) ---------------------------------------------------

static void *worker(void *arg)
{
    (void)arg;
    const char *why;
    int ended = 0;
    for (;;) {
        pthread_mutex_lock(&run_lock);
        const unsigned seen = starts;
        const int b = backend;
        const int32_t target_uid = rp_target_uid;
        const int target_dummy = rp_target_dummy;
        while (probe_running) {
            probe_cancel = 1;
            pthread_cond_wait(&probe_done, &run_lock);
        }
        const int proceed = want && voice_wanted();
        pthread_mutex_unlock(&run_lock);
        // A stop/start during teardown can select Remote Play for the next run. Check
        // USB there too (skipped for dummy transport), after the previous run has released it.
        int32_t fallback = -1;
        if (!proceed)
            why = NULL;
        else if (b == REMOTE_PLAY && !target_dummy && !usb_pad())
            why = "Remote Play needs a DualSense connected by USB.";
        else
            why = b == WIRELESS ? run_wireless(&fallback) : run(target_uid, target_dummy);
        if (fallback >= 0) {
            pthread_mutex_lock(&run_lock);
            const int retry = want && !user_changed && voice_wanted();
            if (retry) {
                backend = REMOTE_PLAY;
                rp_target_uid = fallback;
                rp_target_dummy = 1;
            }
            pthread_mutex_unlock(&run_lock);
            if (retry) {
                LOG("broadcast: encoder refused; automatically switching to Remote Play");
                // Keep the H.264 stream already negotiated with Discord.
                why = run(fallback, 1);
            }
        }
        pthread_mutex_lock(&run_lock);
        // A user switch can invalidate the borrowed capture process during cleanup.
        // Keep other failures visible; cleanup diagnostics remain in the helper log.
        if (user_changed && (!why || !strcmp(why, "Capture cleanup failed.")))
            why = "The console user changed.";
        // Stopped, then started again while run() was handing everything back: it saw the
        // stop, so it runs once more for the start (which was told yes).
        const int again = !why && want && starts != seen && voice_wanted();
        ended = want; // nobody stopped it: the call is over, even if the next one is on already
        if (!again)
            exiting = 1;
        pthread_mutex_unlock(&run_lock);
        if (!again)
            break;
        int32_t next_uid = -1;
        int next_dummy = 0, next_h265 = 0;
        // Pairing lookup reads files; recheck Stop after it, outside arbitration.
        int next_backend = choose_backend(1, &next_uid, &next_dummy, &next_h265);
        pthread_mutex_lock(&run_lock);
        if (!want || user_changed || !voice_wanted()) {
            why = user_changed ? "The console user changed." : NULL;
            ended = want;
            exiting = 1;
            pthread_mutex_unlock(&run_lock);
            break;
        }
        profile = prefs_get("golive_quality");
        backend = next_backend;
        video_h265 = next_h265;
        rp_target_uid = next_uid;
        rp_target_dummy = next_dummy;
        pthread_mutex_unlock(&run_lock);
        LOG("broadcast: started again while stopping");
        set_state("starting", "");
    }
    LOG("broadcast: off%s%s", why ? ": " : "", why ? why : "");
    set_state(why ? "error" : "off", why ? why : "");
    if (why || ended || !voice_wanted())
        stream_stop(); // the picture is gone: no frozen stream left in the call, nor one still asked for in an ended call
    if (why) {
        app_alert("Go Live stopped", why, NULL, 1); // the game is in front: say so there
    }
    pthread_mutex_lock(&run_lock);
    want = 0;
    running = 0;
    running_now = 0;
    rp_target_uid = -1;
    rp_target_dummy = 0;
    dummy_session = 0;
    exiting = 0;
    pthread_mutex_unlock(&run_lock);
    return NULL;
}

int bc_start(void)
{
    if (!voice_wanted()) {
        set_state("error", "Join a call first.");
        return -1;
    }
    int32_t rp_user_id = -1;
    int dummy = 0, h265 = 0;
    int selected = 0;
    pthread_mutex_lock(&run_lock);
    if (!running) {
        pthread_mutex_unlock(&run_lock);
        encoder_refresh();
        selected = choose_backend(1, &rp_user_id, &dummy, &h265);
        pthread_mutex_lock(&run_lock);
    }
    const int b = running ? (int)backend : selected;
    if (running) {
        rp_user_id = rp_target_uid;
        dummy = rp_target_dummy;
    }
#ifdef __PROSPERO__
    if (!running && b == REMOTE_PLAY && !dummy && vau_remote_play_reserved()) {
        pthread_mutex_unlock(&run_lock);
        set_state("error", "Remote Play is still releasing the controller.");
        return -1;
    }
#endif
    if (b == REMOTE_PLAY && rp_user_id < 0) {
        pthread_mutex_unlock(&run_lock);
        set_state("error", "Remote Play is not paired with this console.");
        return -1;
    }
    // A repeat keeps its backend. Never probe USB for dummy transport or while Remote Play holds the pad.
    if (!running && b == REMOTE_PLAY && !dummy && !usb_pad()) {
        pthread_mutex_unlock(&run_lock);
        set_state("error", "Remote Play needs a DualSense connected by USB.");
        return -1;
    }
    // Once stopped, the old worker can still report a cleanup failure or timeout and
    // stop the Discord stream. Do not accept a replacement until that worker exits.
    if (running && (!want || exiting || user_changed)) {
        pthread_mutex_unlock(&run_lock);
        set_state("error", "Go Live is stopping, try again.");
        return -1;
    }
    want = 1;
    probe_cancel = 1;
    starts++;
    if (running) {
        pthread_mutex_unlock(&run_lock);
        return 0;
    }
    running = 1;
    user_changed = 0;
    backend = b;
    video_h265 = h265;
    running_now = 1;
    rp_target_uid = rp_user_id;
    rp_target_dummy = dummy;
    profile = prefs_get("golive_quality");
    set_state("starting", "");
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int failed = pthread_create(&t, &attr, worker, NULL) != 0;
    pthread_attr_destroy(&attr);
    if (failed) {
        want = running = running_now = 0;
        rp_target_uid = -1;
        rp_target_dummy = 0;
    }
    pthread_mutex_unlock(&run_lock);
    if (failed) {
        set_state("error", "Broadcasting could not start.");
        return -1;
    }
    return 0;
}

void bc_stop(void)
{
    pthread_mutex_lock(&run_lock);
    probe_cancel = 1;
    want = 0;
    pthread_mutex_unlock(&run_lock);
    rp_stop();
}

void bc_stop_user_changed(void)
{
    pthread_mutex_lock(&run_lock);
    probe_cancel = 1;
    if (running && !exiting)
        user_changed = 1;
    want = 0;
    pthread_mutex_unlock(&run_lock);
    // The PS5 can tear capture down before the 2 s user poll sees the switch: name the cause.
    pthread_mutex_lock(&lock);
    if (strcmp(state, "error") == 0 && strcmp(error, "Capture cleanup failed.") == 0)
        snprintf(error, sizeof error, "The console user changed.");
    pthread_mutex_unlock(&lock);
    rp_stop();
}

int bc_holds_controller(void)
{
    return holding; // only the Remote Play backend ever sets it
}

void bc_rescue_controller(void)
{
    rp_rescue();
}

int bc_paced(void)
{
    return backend == WIRELESS; // never Remote Play's own video thread: it must not wait
}

void bc_request_keyframe(void)
{
    if (backend == WIRELESS)
        capture_request_keyframe();
    else
        rp_request_keyframe();
}

const char *bc_controller(void)
{
    // Only same-user Remote Play needs this prompt; dummy transport never claims the controller.
    if (running_now) {
        if (backend == WIRELESS || rp_target_dummy)
            return "ok";
    } else {
        int dummy = 0;
        if (choose_backend(0, NULL, &dummy, NULL) == WIRELESS || dummy)
            return "ok";
    }
    return rp_controller();
}
