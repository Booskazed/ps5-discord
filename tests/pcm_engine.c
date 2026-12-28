// SPDX-License-Identifier: AGPL-3.0-or-later
// Real engine sockets: authenticated priority and legacy-client lifetime.
#include "../src/core_key.h"
#include "../src/voice_audio.h"
#include "../src/console_user_test.h"
#include "../src/voice.h"
#include "../src/camera.h"
#include "../src/ws.h"
#include <arpa/inet.h>
#include <mbedtls/gcm.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <time.h>

#include "socket_deadline.h"

void voice_mute_test_drain(void);
static int pump_mute = 1;
static int call_over(const char *id) { (void)id; return 0; }
static int call_on(const char *id) { return !strcmp(id, "umm-test"); }
static void test_voice_join(const char *guild, const char *channel)
{
    voice_join(guild, channel);
    if (pump_mute) voice_mute_test_drain();
}
static int test_voice_set_flags(int mute, int deaf)
{
    int rc = voice_set_flags(mute, deaf);
    if (pump_mute) voice_mute_test_drain();
    return rc;
}
static void test_voice_tick(void)
{
    voice_tick();
    if (pump_mute) voice_mute_test_drain();
}
#define voice_tick test_voice_tick
#define voice_join test_voice_join
#define voice_set_flags test_voice_set_flags

static int fake_level_clock;
static int64_t fake_level_ms, fake_clock_advance;
static int engine_clock_gettime(clockid_t clock, struct timespec *t)
{
    if (!fake_level_clock) return clock_gettime(clock, t);
    t->tv_sec = fake_level_ms / 1000;
    t->tv_nsec = (fake_level_ms % 1000) * 1000000;
    fake_level_ms += fake_clock_advance; fake_clock_advance = 0;
    return 0;
}

// Include the real engine to exercise its parser/routing and force partial writes.
// Deterministic checks run before vau_init() starts the engine thread.
static int fail_socket_fcntl;
static int engine_fcntl(int fd, int command, ...)
{
    va_list args; va_start(args, command);
    int value = va_arg(args, int); va_end(args);
    if (fail_socket_fcntl) { errno = EINVAL; return -1; }
    return fcntl(fd, command, value);
}
static ssize_t engine_recv(int fd, void *bytes, size_t count, int flags);
static ssize_t engine_recvmsg(int fd, struct msghdr *m, int flags);
static ssize_t engine_send(int fd, const void *bytes, size_t count, int flags);
static int engine_encode(OpusEncoder *encoder, const opus_int16 *pcm, int frames,
                         unsigned char *data, opus_int32 max_bytes);
// Missing-ratchet regressions run with deterministic libdave handles, including stub builds.
static int key_test, key_available, key_token, decryptor_token, session_token;
static DAVEKeyRatchetHandle engine_ratchet(DAVESessionHandle s, const char *user)
{
    if (key_test) return key_available ? (DAVEKeyRatchetHandle)&key_token : NULL;
    return daveSessionGetKeyRatchet(s, user);
}
static void engine_ratchet_destroy(DAVEKeyRatchetHandle r)
{
    if (r != (DAVEKeyRatchetHandle)&key_token) daveKeyRatchetDestroy(r);
}
static DAVEDecryptorHandle engine_decryptor(void)
{
    return key_test ? (DAVEDecryptorHandle)&decryptor_token : daveDecryptorCreate();
}
static void engine_decryptor_destroy(DAVEDecryptorHandle d)
{
    if (d != (DAVEDecryptorHandle)&decryptor_token) daveDecryptorDestroy(d);
}
static void engine_transition(DAVEDecryptorHandle d, DAVEKeyRatchetHandle r)
{
    if (d == (DAVEDecryptorHandle)&decryptor_token) assert(r == (DAVEKeyRatchetHandle)&key_token);
    else daveDecryptorTransitionToKeyRatchet(d, r);
}
#define daveSessionGetKeyRatchet engine_ratchet
#define daveKeyRatchetDestroy engine_ratchet_destroy
#define daveDecryptorCreate engine_decryptor
#define daveDecryptorDestroy engine_decryptor_destroy
#define daveDecryptorTransitionToKeyRatchet engine_transition
#define prefs_overlay_preview engine_prefs_overlay_preview
#define prefs_overlay_finish engine_prefs_overlay_finish
#define notify_call_audio engine_notify_call_audio
#define overlay_reload engine_overlay_reload
#define overlay_state engine_overlay_state
#define fcntl engine_fcntl
#define recv engine_recv
#define recvmsg engine_recvmsg
#define send engine_send
#define opus_encode engine_encode
#define clock_gettime engine_clock_gettime
// The networks have a test of their own (tests/voice_model.c); here: when the engine asks them, and that without them
// it is as if they did not exist.
static int cleaning_wanted, cleaning_talking, cleaning_works, cleaned_frames;
static int engine_model_update(int want, int talking) { cleaning_wanted = want; cleaning_talking = talking; return want & cleaning_works; }
static void engine_model_frame(int16_t pcm[960]) { (void)pcm; cleaned_frames++; }
#define voice_model_update engine_model_update
#define voice_model_frame engine_model_frame
#include "../src/voice_audio.c"
#undef clock_gettime
#undef daveSessionGetKeyRatchet
#undef daveKeyRatchetDestroy
#undef daveDecryptorCreate
#undef daveDecryptorDestroy
#undef daveDecryptorTransitionToKeyRatchet
#undef opus_encode
#undef fcntl
#undef recv
#undef send
#undef overlay_reload
#undef overlay_state
#undef prefs_overlay_preview
#undef prefs_overlay_finish
#undef notify_call_audio
static int check_unarmed_preview, check_unarmed_reload;
uint64_t prefs_overlay_preview(void);
uint64_t engine_prefs_overlay_preview(void) {
    if (check_unarmed_preview) {
        assert(relay_pick.pending && relay_pick.preference_token == 0);
        relay_service_check();
        assert(relay_pick.pending && !strcmp(relay_pick.result, "pending"));
        check_unarmed_preview = 0;
    }
    return prefs_overlay_preview();
}
int prefs_overlay_finish(uint64_t token, const char *route);
int engine_prefs_overlay_finish(uint64_t token, const char *route) {
    assert(pthread_mutex_trylock(&mu) == 0);pthread_mutex_unlock(&mu);
    return prefs_overlay_finish(token, route);
}
static int reload_result, reload_calls, call_audio_notices;
static char last_call_audio_notice[200];
void engine_notify_call_audio(const char *text)
{
    ++call_audio_notices;
    snprintf(last_call_audio_notice, sizeof last_call_audio_notice, "%s", text ? text : "");
}
static const char *test_overlay_state = "reloading";
int engine_overlay_reload(void) {
    assert(pthread_mutex_trylock(&mu) == 0);pthread_mutex_unlock(&mu);
    if (check_unarmed_reload) {
        assert(relay_pick.pending && relay_pick.preference_token == 0);
        relay_service_check();
        assert(relay_pick.pending && !strcmp(relay_pick.result, "pending"));
        check_unarmed_reload = 0;
    }
    ++reload_calls;return reload_result;
}
static int pick_during_overlay_read;
static uint64_t activation_during_overlay_read;
const char *engine_overlay_state(void) {
    const char *observed = test_overlay_state;
    if (pick_during_overlay_read) {
        pick_during_overlay_read = 0;
        assert(vau_relay_pick(1) == 0);
    }
    if (activation_during_overlay_read) {
        ++relay_pick.activation;
        relay_pick.preference_token = activation_during_overlay_read;
        activation_during_overlay_read = 0;
    }
    return observed;
}

// 20 ms of a friend's voice, decoded already, for the next play().
static void hear(peer *p, const int16_t *stereo)
{
    assert(peer_listen(p) && p->jitter->have <= VAU_JITTER_MAX);
    memcpy(p->jitter->pcm + 2 * p->jitter->have, stereo, 4 * VAU_FRAME);
    p->jitter->have += VAU_FRAME;
}

static int fail_voice_thread_create, voice_thread_create_failures;
int voice_test_thread_create(pthread_t *thread, const pthread_attr_t *attr,
                             void *(*entry)(void *), void *context)
{
    if (fail_voice_thread_create) { ++voice_thread_create_failures; return EAGAIN; }
    return pthread_create(thread, attr, entry, context);
}

static int failed_fd = -1;
static int partial_fd = -1;
static size_t partial_left;
static int capture_fd = -1, encoded_count, packet_count;
static int16_t encoded_pcm[64][VAU_FRAME];
static vau_rtp sent_rtp[64];

static int engine_encode(OpusEncoder *encoder, const opus_int16 *pcm, int frames,
                         unsigned char *data, opus_int32 max_bytes)
{
    if (capture_fd >= 0) {
        assert(!dave_dirty);
        assert(frames == VAU_FRAME && encoded_count < 64);
        memcpy(encoded_pcm[encoded_count++], pcm, sizeof encoded_pcm[0]);
    }
    return opus_encode(encoder, pcm, frames, data, max_bytes);
}

// A connection by hand: what waits in the socket, and the RTCP the engine sent.
static struct {
    int fd;
    unsigned n, at, reports;
    struct { uint16_t n; uint8_t b[VAU_MAX_PKT]; } in[2048];
    uint32_t numbers[8]; // the seal counters of the last packets out
    unsigned out;
    uint8_t report[VAU_MAX_PKT];
    size_t report_n;
    int came, came_from, came_count; // packets the last arrival report spoke of, its first number, and the report's own
    int wanted; // the first number the last request for missing packets named
} wire_by_hand = {.fd = -1};

static ssize_t engine_recv(int fd, void *bytes, size_t count, int flags)
{
    if (fd >= 0 && fd == wire_by_hand.fd) {
        assert(flags & MSG_DONTWAIT);
        if (wire_by_hand.at == wire_by_hand.n) { errno = EAGAIN; return -1; }
        const unsigned i = wire_by_hand.at++;
        assert(wire_by_hand.in[i].n <= count);
        memcpy(bytes, wire_by_hand.in[i].b, wire_by_hand.in[i].n);
        return wire_by_hand.in[i].n;
    }
    if (fd == udp && fd >= 0) assert(flags & MSG_DONTWAIT);
    return recv(fd, bytes, count, flags);
}

// By hand a packet waited as long in the socket as the test says; -1: this system does not tell.
static int wire_waited_us = -1;
static ssize_t engine_recvmsg(int fd, struct msghdr *m, int flags)
{
    const ssize_t n = engine_recv(fd, m->msg_iov->iov_base, m->msg_iov->iov_len, flags);
    if (n < 0 || wire_waited_us < 0) { m->msg_controllen = 0; return n; }
    struct timespec t;
    engine_clock_gettime(CLOCK_REALTIME, &t);
    const int64_t came = (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000 - wire_waited_us;
    const struct timeval v = {came / 1000000, came % 1000000};
    struct cmsghdr *c = CMSG_FIRSTHDR(m);
    c->cmsg_level = SOL_SOCKET, c->cmsg_type = SCM_TIMESTAMP, c->cmsg_len = CMSG_LEN(sizeof v);
    memcpy(CMSG_DATA(c), &v, sizeof v);
    m->msg_controllen = CMSG_SPACE(sizeof v);
    return n;
}

static ssize_t engine_send(int fd, const void *bytes, size_t count, int flags)
{
    if (fd == failed_fd && failed_fd >= 0) { errno = ETIMEDOUT; return -1; }
    if (fd >= 0 && fd == wire_by_hand.fd) {
        const uint8_t *b = bytes, *tail = b + count - 4;
        assert((flags & MSG_DONTWAIT) && count > 20);
        wire_by_hand.numbers[wire_by_hand.out++ % 8] = (uint32_t)tail[0] << 24 | (uint32_t)tail[1] << 16 | (uint32_t)tail[2] << 8 | tail[3];
        if (b[1] >= 200 && b[1] <= 206) {
            wire_by_hand.report_n = voice_gcm_open_rtcp(key, b, count, wire_by_hand.report, sizeof wire_by_hand.report);
            assert(wire_by_hand.report_n);
            wire_by_hand.reports++;
            const uint8_t *r = wire_by_hand.report;
            for (size_t i = 0; i + 4 <= wire_by_hand.report_n; i += 4 * (size_t)(1 + (r[i + 2] << 8 | r[i + 3])))
                if (r[i] == 0x81 && r[i + 1] == 205) __atomic_store_n(&wire_by_hand.wanted, r[i + 12] << 8 | r[i + 13], __ATOMIC_SEQ_CST);
                else if (r[i + 1] == 205) wire_by_hand.came_from = r[i + 12] << 8 | r[i + 13], wire_by_hand.came_count = r[i + 19], __atomic_store_n(&wire_by_hand.came, r[i + 14] << 8 | r[i + 15], __ATOMIC_SEQ_CST);
        }
        return (ssize_t)count;
    }
    if (fd == capture_fd && capture_fd >= 0) {
        assert(flags & MSG_DONTWAIT);
        uint8_t plain[VAU_MAX_PKT];
        size_t n = voice_gcm_open(key, bytes, count, plain, sizeof plain);
        assert(packet_count < 64 && n > 0);
        assert(vau_rtp_parse(plain, n, &sent_rtp[packet_count++]) == 0);
        return (ssize_t)count;
    }
    if (fd == partial_fd) {
        if (!partial_left) {
            errno = EAGAIN;
            return -1;
        }
        if (count > partial_left)
            count = partial_left;
    }
    ssize_t n = send(fd, bytes, count, flags);
    if (fd == partial_fd && n > 0)
        partial_left -= (size_t)n;
    return n;
}

static void onset_frame(int value)
{
    int16_t pcm[VAU_FRAME];
    uint8_t scratch[VAU_MAX_PKT];
    for (int i = 0; i < VAU_FRAME; i++)
        pcm[i] = (int16_t)(i % 2 ? value : -value);
    mic_frame(pcm, scratch);
}

// The actual mic processing path publishes pre-gain energy for every input owner.
static void selected_input_levels(void)
{
    fake_level_clock = 1; fake_level_ms = 10000;
    audio_clients.app.fd = 123; app_framed = 1; app_tx_len = 0;
    attached = mic_wanted = 1; mute = system_mute = deaf = 0;
    assert(prefs_set("mic_gain", 0) == 0);
    const int owners[] = {ROUTE_APP, VAU_EXT_USB, VAU_EXT_BT};
    for (unsigned i = 0; i < sizeof owners / sizeof owners[0]; ++i) {
        input_owner = owners[i]; app_level_next_ms = 0;
        onset_frame(3000);
        assert(app_tx_len == 6 && !memcmp(app_tx, "L\0\2\0\xff\x7f", 6));
        app_tx_len = 0;
        onset_frame(6000); // A second capture at the same time is throttled.
        assert(!app_tx_len);
    }
    // 20 ms capture cadence averages about 15 Hz, never one frame per grain.
    app_level_next_ms = 0;
    for (int i = 0; i < 50; ++i) {
        fake_level_ms = 10000 + i * 20;
        onset_frame(12000); // Saturates at LE16 full scale, even with gain zero.
    }
    assert(app_tx_len == 15 * 6);
    for (size_t at = 0; at < app_tx_len; at += 6)
        assert(!memcmp(app_tx + at, "L\0\2\0\xff\xff", 6));
    app_tx_len = 0; app_level_next_ms = 0;
    // Mute/deafen/no call all clear mic_wanted; legacy and absent links get no L.
    for (int state = 0; state < 4; ++state) {
        mute = state == 0; system_mute = state == 1; deaf = state == 2; attached = state != 3;
        mic_wanted_update(); onset_frame(3000); assert(!app_tx_len);
    }
    attached = 1; mute = system_mute = deaf = 0; mic_wanted_update();
    app_framed = 0; onset_frame(3000); assert(!app_tx_len);
    app_framed = 1; audio_clients.app.fd = -1;
    onset_frame(3000); assert(!app_tx_len);
    audio_clients.app.fd = 123;
    int16_t pcm[VAU_FRAME] = {0}; uint8_t scratch[VAU_MAX_PKT];
    mic_process(pcm, scratch, 0); assert(!app_tx_len); // Synthetic gaps are not telemetry.
    mic_frame(pcm, scratch);
    assert(app_tx_len == 6 && !memcmp(app_tx, "L\0\2\0\0\0", 6));
    audio_clients.app.fd = -1; app_framed = 0; app_tx_len = 0; app_level_next_ms = 0;
    attached = mic_wanted = 0; mute = 1; input_owner = ROUTE_APP;
    mic_state_reset();
    assert(prefs_set("mic_gain", 5) == 0);
    fake_level_clock = 0;
}

static uint64_t take_start(void)
{
    int speaking;
    uint32_t ssrc;
    uint64_t ticket;
    assert(vau_take_speaking(&speaking, &ssrc, &ticket));
    assert(speaking == 1 && ssrc == my_ssrc && ticket != 0);
    assert(!audio_ok); // Taking a request does not mean its websocket send succeeded.
    return ticket;
}

static void assert_encoded(int index, int value)
{
    assert(index < encoded_count);
    for (int i = 0; i < VAU_FRAME; i++)
        assert(encoded_pcm[index][i] == (i % 2 ? value : -value));
}

static void voice_cleaning(void)
{
    const int was = output_owner;
    // On for everybody, echo removal only where the call is in the room.
    static const struct { int owner, want; } routes[] = {{ROUTE_APP, 3}, {VAU_EXT_REMOTE_PLAY, 3}, {VAU_EXT_BT, 2}, {VAU_EXT_USB, 2}};
    for (int on = 0; on < 4; on++)
        for (int i = 0; i < 4; i++) {
            assert(prefs_set("echo_removal", on & 1) == 0 && prefs_set("noise_removal", on >> 1) == 0);
            output_owner = routes[i].owner;
            attached = 1;
            tx();
            assert(cleaning_wanted == (routes[i].want & on));
            attached = 0; // no call
            tx();
            assert(!cleaning_wanted);
        }
    output_owner = was;
    // Off, or without a network that works, no frame goes there: the microphone's way is the one from before.
    attached = 1;
    vau_set_flags(0, 0);
    for (int how = 0; how < 3; how++) {
        assert(prefs_set("noise_removal", how > 0) == 0);
        cleaning_works = how == 1 ? 0 : ~0; // off; on, without its files; on
        assert(prefs_set("echo_removal", 0) == 0);
        cleaned_frames = mic_head = 0;
        mic_count = 2 * VAU_FRAME;
        memset(mic, 0, sizeof mic);
        tx();
        assert(!mic_count && cleaned_frames == (how == 2 ? 2 : 0));
    }
    // A change waits while somebody talks, but not for a muted microphone or after the call.
    vad_on = 1;
    tx();
    assert(cleaning_talking == 1);
    vau_set_flags(1, 0);
    vad_on = 1;
    tx();
    assert(cleaning_talking == -1);
    vau_set_flags(0, 0);
    vad_on = vad.hang = 0;
    cleaning_works = attached = 0;
    assert(prefs_set("echo_removal", 1) == 0);
}

static void speech_onsets(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    capture_fd = fds[0];
    const uint8_t transport_key[32] = {0};
    enc_opus = vau_encoder_new();
    assert(enc_opus && prefs_get("mic_gain") == 5);
    assert(prefs_set("mic_agc", 0) == 0); // these checks follow exact samples through
    vau_attach(fds[0], transport_key, 42, "self", 0);
    vau_set_flags(0, 0);

    // Ring wrap keeps the latest subthreshold frames, oldest first.
    for (int i = 1; i <= VAU_PREROLL_FRAMES + 2; i++)
        onset_frame(i);
    assert(pre_count == VAU_PREROLL_FRAMES && !pending_count && !encoded_count);
    seq = UINT16_MAX - 2;
    ts = UINT32_MAX - 2 * VAU_FRAME;
    onset_frame(1000);
    uint64_t ticket = take_start();
    onset_frame(2000);
    onset_frame(3000); // Frames arriving during the websocket send are held too.
    int expected = VAU_PREROLL_FRAMES + 3;
    assert(pending_count == expected && !encoded_count && !packet_count);
    uint16_t first_seq = seq;
    uint32_t first_ts = ts;
    // Simulate 140 ms in flight: this must not advance RTP over the queued audio.
    speech_trip_ms -= 140;
    rtp_next_ms -= 140;
    vau_dave_state(NULL, 0, 0, 0);
    assert(dave_dirty);
    vau_speaking_sent(ticket);
    assert(!dave_dirty);
    assert(audio_ok && !pending_count && encoded_count == expected && packet_count == expected);
    for (int i = 0; i < VAU_PREROLL_FRAMES; i++)
        assert_encoded(i, i + 3);
    for (int i = 0; i < 3; i++)
        assert_encoded(VAU_PREROLL_FRAMES + i, (i + 1) * 1000);
    onset_frame(4000);
    assert_encoded(expected, 4000);
    assert(packet_count == expected + 1);
    for (int i = 0; i < packet_count; i++) {
        assert(sent_rtp[i].seq == (uint16_t)(first_seq + i));
        assert(sent_rtp[i].ts == first_ts + (uint32_t)i * VAU_FRAME);
    }
    assert(!onset_log); // Timing log emitted once, on the first successful audio send.

    // Natural close: nothing that went out, as sound or as silence, is kept for the next onset.
    vad.hang = 1;
    for (int i = 1; i <= 5; i++) { // five silence frames, one per tick
        assert(vad_on);
        onset_frame(10);
        assert(!pre_count && !pending_count && packet_count == expected + 1 + i);
    }
    assert(!vad_on && !audio_ok);
    vau_attach(fds[0], transport_key, 42, "self", 0);
    assert(!pre_count && !vad.hang);
    encoded_count = packet_count = 0;

    // Speech that comes back at any moment after the gate closed is in time, not behind the silence.
    fake_level_clock = 1; fake_level_ms = 10000;
    onset_frame(1000); vau_speaking_sent(take_start());
    const uint32_t zero = ts - VAU_FRAME;
    const int64_t zero_ms = fake_level_ms;
    for (int gap = 1; gap <= 25; gap++) {
        encoded_count = packet_count = 0;
        vad.hang = 1;
        for (int i = 0; i < gap; i++) { fake_level_ms += 20; onset_frame(10); }
        fake_level_ms += 20; onset_frame(1000);
        if (!audio_ok) {
            int on; uint32_t ssrc; uint64_t stop;
            assert(gap >= 5 && vau_take_speaking(&on, &ssrc, &stop) && !on);
            vau_speaking_sent(take_start());
        }
        assert(vad_on && audio_ok && !pending_count && encoded_count);
        assert_encoded(encoded_count - 1, 1000);
        assert(sent_rtp[packet_count - 1].ts == zero + (uint32_t)((fake_level_ms - zero_ms) / 20) * VAU_FRAME);
        for (int i = 1; i < packet_count; i++)
            assert((int32_t)(sent_rtp[i].ts - sent_rtp[i - 1].ts) > 0 && sent_rtp[i].seq == (uint16_t)(sent_rtp[i - 1].seq + 1));
        assert(encoded_count == 1 + (gap <= 5 ? 0 : gap < 15 ? gap - 5 : 10));
    }
    // The green ring ends 800 ms after the last loud frame.
    for (int i = 1; i <= 40; i++) { // sound, then five frames of silence
        encoded_count = packet_count = 0;
        assert(vad_on && !vau_speaking_pending());
        fake_level_ms += 20; onset_frame(10);
        assert(packet_count == 1 && encoded_count == (i <= 35));
    }
    int off; uint32_t off_ssrc; uint64_t off_ticket;
    assert(!vad_on && !audio_ok && vau_take_speaking(&off, &off_ssrc, &off_ticket) && !off);
    fake_level_clock = 0;
    vau_attach(fds[0], transport_key, 42, "self", 0);
    encoded_count = packet_count = 0;

    // R6-16: a timely send stays valid when lock acquisition is delayed past deadline.
    fake_level_clock = 1;fake_level_ms = 10000;
    onset_frame(1000);ticket = take_start();
    fake_level_ms += VAU_SPEAK_WAIT_MS - 1;fake_clock_advance = 2000;
    vau_speaking_sent(ticket);assert(audio_ok && !start_ticket);
    fake_clock_advance = 0;fake_level_clock = 0;
    vau_attach(fds[0], transport_key, 42, "self", 0);
    encoded_count = packet_count = 0;

    // No pre-roll yet: preserve the first VAU_PENDING_FRAMES pending frames; overflow stays bounded.
    for (int i = 0; i < VAU_PENDING_FRAMES + 4; i++) {
        onset_frame(1000 + i);
        assert(pending_count <= VAU_PENDING_FRAMES);
    }
    assert(pending_count == VAU_PENDING_FRAMES && !encoded_count);
    ticket = take_start();
    vau_speaking_sent(ticket);
    assert(encoded_count == VAU_PENDING_FRAMES && packet_count == VAU_PENDING_FRAMES);
    for (int i = 0; i < VAU_PENDING_FRAMES; i++)
        assert_encoded(i, 1000 + i);

    // A stopped/disconnected sender discards PCM, VAD hang and requests. Even a new
    // attachment with the same SSRC must not accept the old in-flight confirmation.
    vau_attach(fds[0], transport_key, 42, "self", 0);
    encoded_count = packet_count = 0;
    onset_frame(1000);
    ticket = take_start();
    onset_frame(2000);
    vau_detach();
    assert(!pending_count && !pre_count && !vad.hang && !vau_speaking_pending());
    vau_speaking_sent(ticket);
    assert(!audio_ok && !packet_count);
    vau_attach(fds[0], transport_key, 42, "self", 0);
    onset_frame(3000);
    uint64_t fresh_ticket = take_start();
    vau_speaking_sent(ticket);
    assert(!audio_ok && pending_count == 1 && !packet_count);
    vau_speaking_sent(fresh_ticket);
    assert(packet_count == 1 && encoded_count == 1);
    assert_encoded(0, 3000);

    // A hung websocket send expires without fresh mic data or repeated VAD trips.
    vau_attach(fds[0], transport_key, 42, "self", 0);
    encoded_count = packet_count = 0;
    onset_frame(1000);
    ticket = take_start();
    speech_trip_ms -= VAU_SPEAK_WAIT_MS;
    tx();
    assert(!pending_count && onset_abandoned && !audio_ok);
    vau_speaking_sent(ticket);
    onset_frame(2000);
    assert(!pending_count && !encoded_count && !packet_count && !vad_on);
    vad.hang = 1;
    mic_last_ms = now_ms() - MIC_GAP_MS - 1;
    tx(); // Missing mic input still ages out the abandoned utterance's hang time.
    assert(!onset_abandoned && pre_count == 1);

    // Mute also discards a queued onset before its confirmation arrives.
    onset_frame(1000);
    // Skip the expired utterance's queued stop request first.
    int speaking;
    uint32_t ssrc;
    uint64_t discarded;
    assert(vau_take_speaking(&speaking, &ssrc, &discarded) && speaking == 0);
    ticket = take_start();
    vau_set_flags(1, 0);
    vau_speaking_sent(ticket);
    assert(!pending_count && !pre_count && !packet_count && !audio_ok);
    vau_detach();
    opus_encoder_destroy(enc_opus);
    enc_opus = NULL;
    capture_fd = -1;
    close(fds[0]);
    close(fds[1]);
}

static void speaking_wakeup(void)
{
    int fd = vau_speaking_fd();
    assert(fd >= 0);
    assert((fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0);
    assert((fcntl(wake_pipe[1], F_GETFL, 0) & O_NONBLOCK) != 0);
    mic_state_reset();
    struct pollfd wake = {.fd = fd, .events = POLLIN};
    assert(poll(&wake, 1, 0) == 0);
    req_push(1);
    assert(vau_speaking_pending() && poll(&wake, 1, 0) == 1);

    // The actual websocket wait sees the queued request without its 1 s timeout,
    // even though the network socket has received nothing.
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    ws_conn ws = {0};
    mbedtls_ssl_init(&ws.tls.ssl);
    ws.tls.net.fd = fds[0];
    int64_t began = now_ms();
    assert(ws_recv_wake(&ws, 1000, fd) == 0);
    assert(now_ms() - began < 500);
    vau_speaking_drain();
    assert(poll(&wake, 1, 0) == 0 && vau_speaking_pending());
    (void)take_start(); // Draining wakes must not consume the SPEAKING request.

    // A full pipe must never block req_push. One drain removes every wake byte.
    char bytes[1024] = {0};
    ssize_t n;
    do {
        n = write(wake_pipe[1], bytes, sizeof bytes);
    } while (n > 0 || (n < 0 && errno == EINTR));
    assert(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    req_push(0);
    assert(vau_speaking_pending());
    vau_speaking_drain();
    assert(poll(&wake, 1, 0) == 0);
    mic_state_reset();
    mbedtls_ssl_free(&ws.tls.ssl);
    close(fds[0]);
    close(fds[1]);
}

static void peer_receive_timeout(int fd)
{
    const struct timeval timeout = {.tv_sec = 1};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0);
    struct timeval actual = {0};socklen_t size = sizeof actual;
    assert(getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &actual, &size) == 0);
    assert(actual.tv_sec == 1 && actual.tv_usec == 0);
}

static int accept_pair(int usb)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    peer_receive_timeout(fds[1]);
    assert(pending_slots[0].fd == -1);
    pending_slots[0].fd = fds[0];
    pending_slots[0].at = now_ms(); // Framed hello needs a second read; start its deadline.
    int framed = usb == 3;
    pending_slots[0].role = framed ? 0 : usb;
    char key[CORE_KEY_LEN + 2];
    memset(key, '0', sizeof key);
    size_t prefix = usb == 1 ? 0 : 2;
    if (prefix) { key[0] = framed || usb == 2 ? '@' : '#'; key[1] = VOICE_RELAY_VERSION; }
    size_t key_len = CORE_KEY_LEN + prefix;
    assert(send(fds[1], key, key_len, 0) == (ssize_t)key_len);
    check_pending();
    if (framed) check_pending();
    assert(pending_slots[0].fd == -1);
    if (framed) assert(app_framed && audio_clients.app.fd == fds[0]);
    if (framed || (usb && (usb != 2 || relay_client.fd == fds[0]))) {
        char ack[2];
        assert(test_recv_deadline(fds[1], ack, sizeof ack, MSG_WAITALL) == 2 && memcmp(ack, "OK", 2) == 0);
    }
    return fds[1];
}

static void external_routes(void)
{
    assert(prefs_set("controller_audio", 1) == 0);
    assert(!strcmp(vau_effective_owner(), "app"));
    int app = accept_pair(0);
    const int16_t mono[] = {1000, 2000, 3000, 4000};
    assert(vau_ext_acquire(VAU_EXT_BT));
    assert(!strcmp(vau_effective_owner(), "bluetooth"));
    vau_ext_mic(VAU_EXT_BT, mono, 4);
    // Failed/other-user Remote Play exit neither releases BT nor clears its ring.
    vau_ext_release(VAU_EXT_REMOTE_PLAY);
    assert(vau_ext_get() && ext_mic_count == 4);
    assert(send(app, mono, sizeof mono, 0) == sizeof mono);
    read_mic();
    assert(mic_count == 0); // App mic is suppressed while BT owns the route.

    int usb = accept_pair(1);
    assert(!strcmp(vau_effective_owner(), "controller"));
    assert(!vau_ext_acquire(VAU_EXT_BT)); // BT yields selection, remains available.
    vau_ext_mic(VAU_EXT_BT, mono, 4);
    assert(ext_mic_count == 0); // A cached BT callback cannot feed USB's mic.
    assert(send(usb, mono, sizeof mono, 0) == sizeof mono);
    read_mic();
    assert(mic_count == 4); // USB PCM still outranks the registered external route.
    vau_ext_release(VAU_EXT_BT); // Headset disconnects while USB is selected.
    vau_usb_release();
    assert(!vau_ext_get() && !vau_usb_connected() && vau_app_connected());
    assert(send(app, mono, sizeof mono, 0) == sizeof mono);
    read_mic();
    assert(mic_count == 4);
    for (int i = 0; i < 4; ++i)
        assert(mic[(mic_head + i) % MIC_CAP] == mono[i]); // App mic is live again.
    close(usb);

    assert(vau_ext_acquire(VAU_EXT_BT));
    usb = accept_pair(1);
    assert(!vau_ext_acquire(VAU_EXT_BT));
    vau_usb_release(); // Connected BT resumes without waiting for another tick.
    assert(vau_ext_acquire(VAU_EXT_BT));
    close(usb);

    // Without controller audio opted in a connected headset keeps the Output.
    assert(prefs_set("controller_audio", 0) == 0);
    assert(!vau_ext_acquire(VAU_EXT_REMOTE_PLAY) && !strcmp(vau_effective_owner(), "bluetooth"));
    vau_ext_release(VAU_EXT_REMOTE_PLAY);
    assert(prefs_set("controller_audio", 1) == 0);
    assert(vau_ext_acquire(VAU_EXT_REMOTE_PLAY));
    assert(!strcmp(vau_effective_owner(), "remote_play"));
    // BT release between RP acquire and setting holding cannot clear RP's route.
    vau_ext_release(VAU_EXT_BT);
    assert(vau_ext_get() && output_owner == VAU_EXT_REMOTE_PLAY);
    assert(!vau_ext_acquire(VAU_EXT_BT));
    vau_ext_mic(VAU_EXT_BT, mono, 4);
    assert(ext_mic_count == 0);
    vau_ext_mic(VAU_EXT_REMOTE_PLAY, mono, 4);
    assert(ext_mic_count == 4);
    int16_t stereo[2 * DS5_PCM_PREFILL];
    for (size_t i = 0; i < sizeof stereo / sizeof stereo[0]; ++i)
        stereo[i] = 1234;
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    assert(vau_ext_playback(VAU_EXT_BT, stereo, 1) == 0);
    assert(ext_out.count == DS5_PCM_PREFILL);
    assert(vau_ext_playback(VAU_EXT_REMOTE_PLAY, stereo, 1) == 1 && stereo[0] == 1234);
    vau_ext_release(VAU_EXT_REMOTE_PLAY);
    assert(output_owner == VAU_EXT_BT && ext_mic_count == 0 && ext_out.count == 0);
    vau_ext_release(VAU_EXT_BT);
    assert(!vau_ext_get());
    // USB headsets precede BT; Remote Play keeps its existing precedence.
    assert(vau_ext_acquire(VAU_EXT_BT));
    assert(vau_ext_acquire(VAU_EXT_USB));
    assert(vau_ext_selected(VAU_EXT_USB) && !vau_ext_selected(VAU_EXT_BT));
    assert(!strcmp(vau_effective_owner(), "usb_headset"));
    vau_ext_mic(VAU_EXT_USB, mono, 4);
    assert(ext_mic_count == 4);
    vau_ext_release(VAU_EXT_BT); // Only BT's acquisition goes away.
    assert(vau_ext_selected(VAU_EXT_USB) && ext_mic_count == 4);
    assert(!vau_ext_acquire(VAU_EXT_BT));
    vau_ext_app_mic(VAU_EXT_USB, 1); // Playback-only DAC uses app mic.
    assert(ext_mic_count == 0);
    vau_ext_mic(VAU_EXT_USB, mono, 4);
    assert(ext_mic_count == 0);
    assert(send(app, mono, sizeof mono, 0) == sizeof mono);
    read_mic();
    assert(mic_count == 4);
    vau_ext_app_mic(VAU_EXT_USB, 0);
    assert(mic_count == 0);
    vau_ext_mic(VAU_EXT_BT, mono, 4);
    assert(ext_mic_count == 0);
    vau_ext_mic(VAU_EXT_USB, mono, 4);
    assert(ext_mic_count == 4);
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    assert(vau_ext_playback(VAU_EXT_BT, stereo, 1) == 0);
    assert(vau_ext_playback(VAU_EXT_USB, stereo, 1) == 1);
    usb = accept_pair(1);
    assert(!vau_ext_selected(VAU_EXT_USB) && !strcmp(vau_effective_owner(), "controller"));
    vau_ext_mic(VAU_EXT_USB, mono, 4);
    assert(ext_mic_count == 0);
    vau_usb_release();
    close(usb);
    assert(vau_ext_selected(VAU_EXT_USB)); // Resumes without a worker tick.
    assert(vau_ext_acquire(VAU_EXT_REMOTE_PLAY));
    assert(!vau_ext_selected(VAU_EXT_USB));
    vau_ext_release(VAU_EXT_USB); // Cannot release RP's acquisition.
    assert(vau_ext_selected(VAU_EXT_REMOTE_PLAY));
    assert(!vau_ext_acquire(VAU_EXT_USB));
    vau_ext_release(VAU_EXT_REMOTE_PLAY);
    assert(vau_ext_selected(VAU_EXT_USB));
    vau_ext_release(VAU_EXT_USB);
    assert(vau_ext_selected(VAU_EXT_BT));
    vau_ext_release(VAU_EXT_BT);
    assert(!vau_ext_get());
    client_drop();
    close(app);
    assert(prefs_set("controller_audio", 0) == 0);
}

// Characterize the legacy coupled route with controller Automatic opted in.
// In particular a playback-only USB headset uses app input, even with BT present.
static void automatic_routes(void)
{
    assert(prefs_set("controller_audio", 1) == 0);
    const vau_ext_owner owners[] = {VAU_EXT_BT, VAU_EXT_REMOTE_PLAY, VAU_EXT_USB};
    for (unsigned available = 0; available < 8; ++available)
        for (int controller = 0; controller < (cv_usb_audio_enabled() ? 2 : 1); ++controller)
            for (int playback_only = 0; playback_only < 2; ++playback_only) {
                int app = accept_pair(0), usb = controller ? accept_pair(1) : -1;
                for (unsigned i = 0; i < 3; ++i)
                    if (available & (1u << i))
                        (void)vau_ext_acquire(owners[i]);
                if (playback_only)
                    vau_ext_app_mic(VAU_EXT_USB, 1);
                vau_ext_owner external = cv_usb_audio_enabled() && (available & 2) ? VAU_EXT_REMOTE_PLAY
                                         : available & 4 ? VAU_EXT_USB
                                         : available & 1 ? VAU_EXT_BT : VAU_EXT_NONE;
                const char *output = controller ? "controller"
                                     : external == VAU_EXT_REMOTE_PLAY ? "remote_play"
                                     : external == VAU_EXT_USB ? "usb_headset"
                                     : external == VAU_EXT_BT ? "bluetooth" : "app";
                assert(!strcmp(vau_effective_owner(), output));
                const int16_t app_pcm[] = {11, 12}, usb_pcm[] = {21, 22};
                const int16_t ext_pcm[] = {31, 32};
                assert(send(app, app_pcm, sizeof app_pcm, 0) == sizeof app_pcm);
                if (controller)
                    assert(send(usb, usb_pcm, sizeof usb_pcm, 0) == sizeof usb_pcm);
                for (unsigned i = 0; i < 3; ++i)
                    vau_ext_mic(owners[i], ext_pcm, 2);
                read_mic();
                read_ext_mic();
                int app_mic = !external || (external == VAU_EXT_USB && playback_only);
                const int16_t *expected = controller ? usb_pcm : app_mic ? app_pcm : ext_pcm;
                assert(mic_count == 2);
                assert(mic[mic_head] == expected[0] && mic[(mic_head + 1) % MIC_CAP] == expected[1]);

                int16_t stereo[2 * DS5_PCM_PREFILL] = {0};
                ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
                for (unsigned i = 0; i < 3; ++i)
                    if (controller || owners[i] != external) {
                        assert(!vau_ext_playback(owners[i], stereo, 1));
                        assert(ext_out.count == DS5_PCM_PREFILL);
                    }
                if (!controller && external)
                    assert(vau_ext_playback(external, stereo, 1) == 1);
                for (unsigned i = 0; i < 3; ++i)
                    vau_ext_release(owners[i]);
                if (controller) {
                    vau_usb_release();
                    close(usb);
                }
                client_drop();
                close(app);
                client_buffers_reset();
                external_buffers_reset();
            }
    assert(prefs_set("controller_audio", 0) == 0);
}

static void route_picks(int speaker, int microphone)
{
    assert(prefs_set("speaker", speaker) == 0);
    assert(prefs_set("microphone", microphone) == 0);
    external_select();
}

static void route_status(int speaker, const char *output, int output_fallback,
                         int microphone, const char *input, int input_fallback)
{
    vau_route_status out, in;
    vau_routes(&out, &in);
    assert(out.choice == (speaker == 2 ? 1 : speaker) && !strcmp(out.effective, output) && out.fallback == output_fallback);
    assert(in.choice == (microphone == 2 ? 1 : microphone) && !strcmp(in.effective, input) && in.fallback == input_fallback);
    assert(!strcmp(vau_effective_owner(), output));
}

static void retained_controller_routes(void)
{
    int app = accept_pair(0);
    assert(prefs_set("controller_audio", 0) == 0);
    (void)vau_ext_acquire(VAU_EXT_USB);
    vau_ext_app_mic(VAU_EXT_USB, 1); // Playback-only DAC.
    route_picks(0, 2); // Explicit controller input launches its retained worker.
    int controller = accept_pair(1);
    route_status(0, "usb_headset", 0, 2, "controller", 0);
    route_picks(2, 0); // Explicit output still works without Automatic opt-in.
    route_status(2, "controller", 0, 0, "app", 0);
    route_picks(0, 1); // Switching away leaves the controller socket connected.
    route_status(0, "usb_headset", 0, 1, "app", 0);
    assert(vau_usb_connected());
    route_picks(0, 0);
    route_status(0, "usb_headset", 0, 0, "app", 0);
    assert(prefs_set("controller_audio", 1) == 0);
    route_status(0, "controller", 0, 0, "controller", 0);
    route_picks(0, 2);
    route_status(0, "controller", 0, 2, "controller", 0);
    assert(prefs_set("controller_audio", 0) == 0);
    route_status(0, "usb_headset", 0, 2, "controller", 0);
    vau_usb_release();
    close(controller);
    vau_ext_release(VAU_EXT_USB);
    route_picks(0, 0);
    client_drop();
    close(app);
}

static void split_routes(void)
{
    const struct {
        const char *name;
        int choice, owner, sample;
    } routes[] = {{"app", 1, ROUTE_APP, 11}, {"controller", 2, ROUTE_CONTROLLER, 22},
                  {"bluetooth", 3, VAU_EXT_BT, 33}, {"usb_headset", 4, VAU_EXT_USB, 44},
                  {"remote_play", 2, VAU_EXT_REMOTE_PLAY, 55}};
    const vau_ext_owner owners[] = {VAU_EXT_BT, VAU_EXT_USB, VAU_EXT_REMOTE_PLAY};
    const int samples[] = {33, 44, 55};
    for (unsigned out = 0; out < 5; ++out)
        for (unsigned in = 0; in < 5; ++in) {
            // parked: retain old controller pairs for re-enabling USB controller audio.
            if (!cv_usb_audio_enabled() && (out == 1 || out == 4 || in == 1 || in == 4)) continue;
            // Both controller transports cannot own the same physical controller together.
            if ((out == 1 && in == 4) || (out == 4 && in == 1))
                continue;
            int app = accept_pair(0);
            int usb = !cv_usb_audio_enabled() || out == 4 || in == 4 ? -1 : accept_pair(1);
            for (unsigned i = 0; i < 3; ++i)
                (void)vau_ext_acquire(owners[i]);
            route_picks(routes[out].choice, routes[in].choice);
            route_status(routes[out].choice, routes[out].name, 0,
                         routes[in].choice, routes[in].name, 0);
            for (unsigned i = 0; i < 3; ++i) {
                assert(vau_ext_selected_out(owners[i]) == (routes[out].owner == (int)owners[i]));
                assert(vau_ext_selected_in(owners[i]) == (routes[in].owner == (int)owners[i]));
                assert(vau_ext_selected(owners[i]) == (routes[out].owner == (int)owners[i]
                                                      || routes[in].owner == (int)owners[i]));
                int16_t pcm[] = {(int16_t)samples[i], (int16_t)samples[i]};
                vau_ext_mic(owners[i], pcm, 2);
            }
            const int16_t app_pcm[] = {11, 11}, usb_pcm[] = {22, 22};
            assert(send(app, app_pcm, sizeof app_pcm, 0) == sizeof app_pcm);
            if (usb >= 0)
                assert(send(usb, usb_pcm, sizeof usb_pcm, 0) == sizeof usb_pcm);
            read_mic();
            read_ext_mic();
            assert(mic_count == 2 && mic[mic_head] == routes[in].sample
                   && mic[(mic_head + 1) % MIC_CAP] == routes[in].sample);

            // Exercise the real call mixer, not only owner-checked ring entry points.
            int16_t frame[2 * VAU_FRAME];
            for (unsigned i = 0; i < sizeof frame / sizeof frame[0]; ++i)
                frame[i] = 1000;
            peers[0].used = 1;
            hear(&peers[0], frame);
            hear(&peers[0], frame);
            play();
            peer_free(&peers[0]);
            int16_t received[2 * VAU_FRAME];
            if (routes[out].owner == ROUTE_APP || routes[out].owner == ROUTE_CONTROLLER) {
                int fd = routes[out].owner == ROUTE_APP ? app : usb;
                assert(test_recv_deadline(fd, received, sizeof received, MSG_WAITALL) == sizeof received);
                assert(received[2 * VAU_FRAME - 1] > 0 && !ext_out.count);
            } else
                assert(ext_out.count == VAU_FRAME);
            char byte;
            if (routes[out].owner != ROUTE_APP)
                assert(test_recv_deadline(app, &byte, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);
            if (usb >= 0 && routes[out].owner != ROUTE_CONTROLLER)
                assert(test_recv_deadline(usb, &byte, 1, MSG_DONTWAIT) < 0 && errno == EAGAIN);

            int16_t stereo[2 * DS5_PCM_PREFILL] = {0};
            memset(&ext_out, 0, sizeof ext_out);
            ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
            for (unsigned i = 0; i < 3; ++i)
                if (routes[out].owner != (int)owners[i]) {
                    assert(vau_ext_playback(owners[i], stereo, 1) == 0);
                    assert(ext_out.count == DS5_PCM_PREFILL);
                }
            if (routes[out].owner & 7)
                assert(vau_ext_playback((vau_ext_owner)routes[out].owner, stereo, 1) == 1);
            // A read from the external input ring must not consume it for a socket input.
            if (!(routes[in].owner & 7)) {
                ext_mic_count = 2;
                read_ext_mic();
                assert(ext_mic_count == 2);
                ext_mic_count = 0;
            }
            route_picks(0, 0);
            for (unsigned i = 0; i < 3; ++i)
                vau_ext_release(owners[i]);
            if (usb >= 0) {
                vau_usb_release();
                close(usb);
            }
            client_drop();
            close(app);
        }
}

static void route_fallbacks(void)
{
    for (int choice = 1; choice <= 4; ++choice) {
        route_picks(choice, choice);
        route_status(choice, "app", choice != 1 && choice != 2, choice, "app", 1);
    }
    (void)vau_ext_acquire(VAU_EXT_BT);
    route_picks(1, 3); // Explicit app is unavailable, but the BT mic stays explicit.
    route_status(1, "app", 0, 3, "bluetooth", 0);
    int app = accept_pair(0);
    route_status(1, "app", 0, 3, "bluetooth", 0);
    (void)vau_ext_acquire(VAU_EXT_USB);
    route_picks(3, 4);
    route_status(3, "bluetooth", 0, 4, "usb_headset", 0);
    const int16_t pcm[] = {123, 456};
    int16_t stereo[2 * DS5_PCM_PREFILL] = {0};
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    vau_ext_release(VAU_EXT_USB);
    route_status(3, "bluetooth", 0, 4, "bluetooth", 1);
    assert(ext_out.count == DS5_PCM_PREFILL); // Input fallback never clears output.
    vau_ext_mic(VAU_EXT_USB, pcm, 2);
    assert(!ext_mic_count);
    vau_ext_mic(VAU_EXT_BT, pcm, 2);
    assert(ext_mic_count == 2);
    (void)vau_ext_acquire(VAU_EXT_USB);
    route_status(3, "bluetooth", 0, 4, "usb_headset", 0);
    assert(!ext_mic_count && ext_out.count == DS5_PCM_PREFILL);
    vau_ext_app_mic(VAU_EXT_USB, 1);
    route_status(3, "bluetooth", 0, 4, "app", 1); // Legacy Automatic mic, not BT.
    vau_ext_app_mic(VAU_EXT_USB, 0);
    route_status(3, "bluetooth", 0, 4, "usb_headset", 0);
    // A capture-only USB device supplies the mic without stealing any speaker.
    vau_ext_app_speaker(VAU_EXT_USB, 1);
    route_picks(0, 0);
    route_status(0, "bluetooth", 0, 0, "usb_headset", 0);
    route_picks(4, 4);
    route_status(4, "bluetooth", 1, 4, "usb_headset", 0);
    vau_ext_release(VAU_EXT_BT);
    route_status(4, "app", 1, 4, "usb_headset", 0);
    vau_ext_mic(VAU_EXT_USB, pcm, 2);
    assert(ext_mic_count == 2);
    vau_ext_release(VAU_EXT_USB);
    route_status(4, "app", 1, 4, "app", 1);
    assert(!ext_no_speaker);
    (void)vau_ext_acquire(VAU_EXT_BT);
    vau_ext_app_speaker(VAU_EXT_USB, 0);
    (void)vau_ext_acquire(VAU_EXT_USB);

    route_picks(4, 3);
    vau_ext_mic(VAU_EXT_BT, pcm, 2);
    vau_ext_release(VAU_EXT_USB);
    route_status(4, "bluetooth", 1, 3, "bluetooth", 0);
    assert(ext_mic_count == 2); // Output fallback cannot clear input.
    (void)vau_ext_acquire(VAU_EXT_USB);
    route_status(4, "usb_headset", 0, 3, "bluetooth", 0);
    assert(ext_mic_count == 2);
    route_picks(3, 2);
    route_status(3, "bluetooth", 0, 2, "app", 0);
    (void)vau_ext_acquire(VAU_EXT_REMOTE_PLAY);
    route_status(3, "bluetooth", 0, 2, "app", 0);
    vau_ext_release(VAU_EXT_REMOTE_PLAY);
    route_status(3, "bluetooth", 0, 2, "app", 0);

    route_picks(3, 3);
    // No prefs callback: the next engine tick resolves the saved pick itself.
    assert(prefs_set("speaker", 1) == 0 && output_owner == VAU_EXT_BT);
    tick();
    route_status(1, "app", 0, 3, "bluetooth", 0);
    close(app);
    read_mic();
    route_status(1, "app", 0, 3, "bluetooth", 0);
    vau_ext_release(VAU_EXT_USB);
    vau_ext_release(VAU_EXT_BT);
    route_picks(0, 0);
}

static void directional_resets(void)
{
    int app = accept_pair(0);
    (void)vau_ext_acquire(VAU_EXT_BT);
    (void)vau_ext_acquire(VAU_EXT_USB);
    route_picks(3, 3);
    const int16_t pcm[] = {123, 456};
    vau_ext_mic(VAU_EXT_BT, pcm, 2);
    mic_push((const uint8_t *)pcm, sizeof pcm);
    pre_count = pending_count = 1;
    vad.hang = 5;
    vad_on = audio_ok = 1;
    start_ticket = ++req_ticket;
    req_push(1);
    uint64_t stale_ticket = start_ticket;
    int16_t stereo[2 * DS5_PCM_PREFILL] = {0};
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    route_picks(4, 3);
    assert(!ext_out.count && ext_mic_count == 2 && mic_count == 2);
    assert(pre_count == 1 && pending_count == 1 && vad.hang == 5 && vad_on && audio_ok);
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    mute = deaf = 1;
    route_picks(4, 1);
    assert(ext_out.count == DS5_PCM_PREFILL && !ext_mic_count && !mic_count);
    assert(!pre_count && !pending_count && !vad.hang && !vad_on && !audio_ok && !start_ticket);
    assert(mute && deaf);
    vau_speaking_sent(stale_ticket);
    assert(!audio_ok); // In-flight confirmation from the old mic cannot reopen audio.
    route_picks(4, 3); // Rapid input changes must retain the queued SPEAKING stop.
    int speaking;
    uint32_t ssrc;
    uint64_t ticket;
    assert(vau_take_speaking(&speaking, &ssrc, &ticket) && speaking == 0);
    assert(!vau_speaking_pending());
    vau_ext_release(VAU_EXT_USB);
    vau_ext_release(VAU_EXT_BT);
    route_picks(0, 0);
    client_drop();
    close(app);
}

static void controller_picks(void)
{
    for (int available = 0; available < 3; ++available) {
        int app = -1;
        if (available) {
            app = accept_pair(0);
            (void)vau_ext_acquire(VAU_EXT_BT);
            (void)vau_ext_acquire(VAU_EXT_USB);
            vau_ext_app_mic(VAU_EXT_USB, available == 2);
        }
        for (int automatic = 0; automatic < 2; ++automatic) {
            assert(prefs_set("controller_audio", automatic) == 0);
            for (int speaker = 0; speaker <= 4; ++speaker)
                for (int microphone = 0; microphone <= 4; ++microphone) {
                    route_picks(speaker, microphone);
                    assert(!vau_controller_wanted());
                }
        }
        if (available) {
            vau_ext_release(VAU_EXT_USB);
            vau_ext_release(VAU_EXT_BT);
            client_drop();
            close(app);
        }
    }
    assert(prefs_set("controller_audio", 0) == 0);
    route_picks(0, 0);
}

static void socket_input_recovery(void)
{
    int app = accept_pair(0), usb = accept_pair(1);
    (void)vau_ext_acquire(VAU_EXT_BT);
    route_picks(3, 2);
    route_status(3, "bluetooth", 0, 2, "controller", 0);
    // Unselected app and selected controller both stop halfway through a sample.
    const uint8_t low = 0x34;
    assert(send(app, &low, 1, 0) == 1 && send(usb, &low, 1, 0) == 1);
    read_mic();
    assert(mic_carry == low && audio_clients.app.mic_phase == 1);
    int16_t stereo[2 * DS5_PCM_PREFILL] = {0};
    ds5_pcm_receive(&ext_out, (const uint8_t *)stereo, sizeof stereo);
    close(usb);
    read_mic();
    route_status(3, "bluetooth", 0, 2, "bluetooth", 1);
    assert(mic_carry == -1 && !mic_count && ext_out.count == DS5_PCM_PREFILL);
    usb = accept_pair(1);
    route_status(3, "bluetooth", 0, 2, "controller", 0);
    const int16_t pcm = 0x1234;
    assert(send(usb, &pcm, sizeof pcm, 0) == sizeof pcm);
    read_mic();
    assert(mic_count == 1 && mic[mic_head] == pcm);
    assert(ext_out.count == DS5_PCM_PREFILL);

    route_picks(2, 1);
    assert(mic_skip == 1 && !mic_count);
    const uint8_t resumed[] = {0x77, 0x56, 0x34}; // stale high byte, then a fresh S16 sample
    assert(send(app, resumed, sizeof resumed, 0) == sizeof resumed);
    read_mic();
    assert(mic_count == 1 && mic[mic_head] == 0x3456 && mic_carry == -1);
    close(app);
    read_mic();
    route_status(2, "controller", 0, 1, "bluetooth", 1);
    app = accept_pair(0);
    route_status(2, "controller", 0, 1, "app", 0);
    route_picks(2, 2);
    assert(send(usb, &pcm, sizeof pcm, 0) == sizeof pcm);
    read_mic();
    assert(mic_count == 1);
    int replacement = accept_pair(0); // Replacing an unselected app must reset neither direction.
    assert(mic_count == 1 && mic[mic_head] == pcm);
    char byte;
    assert(test_recv_deadline(app, &byte, 1, MSG_DONTWAIT) == 0);
    close(app);
    vau_ext_release(VAU_EXT_BT);
    route_picks(0, 0);
    vau_usb_release();
    close(usb);
    client_drop();
    close(replacement);
}

static void split_playback_alignment(void)
{
    for (size_t app_partial = 1; app_partial < 4; ++app_partial)
        for (size_t usb_partial = 1; usb_partial < 4; ++usb_partial) {
            int app = accept_pair(0), usb = accept_pair(1);
            (void)vau_ext_acquire(VAU_EXT_BT);
            route_picks(1, 3);
            int16_t frame[2 * VAU_FRAME];
            memset(frame, 0x5a, sizeof frame);
            out_push(frame);
            partial_fd = audio_clients.app.fd;
            partial_left = app_partial;
            out_flush();
            partial_fd = -1;
            uint8_t received[4 + sizeof frame];
            assert(test_recv_deadline(app, received, app_partial, MSG_WAITALL) == (ssize_t)app_partial);
            route_picks(2, 3);
            memset(frame, 0x6b, sizeof frame);
            out_push(frame);
            partial_fd = audio_clients.controller.fd;
            partial_left = usb_partial;
            out_flush();
            partial_fd = -1;
            assert(test_recv_deadline(usb, received, usb_partial, MSG_WAITALL) == (ssize_t)usb_partial);
            const int16_t pcm[] = {12, 34};
            vau_ext_mic(VAU_EXT_BT, pcm, 2);
            for (int role = 0; role < 2; ++role) {
                size_t partial = role ? usb_partial : app_partial;
                int fd = role ? usb : app;
                route_picks(role + 1, 3);
                assert(out_len == 4 - partial && ext_mic_count == 2);
                memset(frame, 0x37, sizeof frame);
                out_push(frame);
                out_flush();
                size_t remaining = 4 - partial + sizeof frame;
                assert(test_recv_deadline(fd, received, remaining, MSG_WAITALL) == (ssize_t)remaining);
                for (size_t i = 0; i < 4 - partial; ++i)
                    assert(received[i] == 0);
                assert(memcmp(received + 4 - partial, frame, sizeof frame) == 0);
                assert(pcm_clients_socket(&audio_clients, role)->playback_phase == 0);
            }
            route_picks(0, 0);
            vau_ext_release(VAU_EXT_BT);
            vau_usb_release();
            close(usb);
            client_drop();
            close(app);
        }
}

static void refused_usb(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    assert(pending_slots[0].fd == -1);
    pending_slots[0].fd = fds[0];
    pending_slots[0].role = 1;
    char key[CORE_KEY_LEN];
    memset(key, '0', sizeof key);
    assert(send(fds[1], key, sizeof key, 0) == sizeof key);
    check_pending();
    assert(pending_slots[0].fd == -1 && !vau_usb_connected());
    char ack[2];
    assert(test_recv_deadline(fds[1], ack, sizeof ack, MSG_DONTWAIT) == 0); // No OK/admission.
    close(fds[1]);
}

struct stuck_usb {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int exit_allowed, started, exited;
};

static void *stuck_usb_thread(void *arg)
{
    struct stuck_usb *usb = arg;
    pthread_mutex_lock(&usb->mutex);
    usb->started = 1;
    pthread_cond_broadcast(&usb->condition);
    while (!usb->exit_allowed)
        pthread_cond_wait(&usb->condition, &usb->mutex);
    usb->exited = 1;
    pthread_cond_broadcast(&usb->condition);
    pthread_mutex_unlock(&usb->mutex);
    return NULL;
}

static void remote_play_reservation(void)
{
    int app = accept_pair(0);
    int usb = accept_pair(1);
    int late[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, late) == 0);
    pending_slots[0].fd = late[0];
    pending_slots[0].role = 1;
    pending_slots[0].at = now_ms();
    char key[CORE_KEY_LEN];
    memset(key, '0', sizeof key);
    assert(send(late[1], key, sizeof key / 2, 0) == sizeof key / 2);
    check_pending();
    assert(pending_slots[0].fd == late[0]); // Authentication began before the reservation.
    assert(vau_remote_play_reserve());
    assert(vau_remote_play_reserved() && vau_usb_blocked());
    assert(!vau_usb_connected() && vau_app_connected());
    assert(!vau_remote_play_reserve()); // Another session cannot steal this lifetime.
    assert(send(late[1], key + sizeof key / 2, sizeof key / 2, 0) == sizeof key / 2);
    check_pending();
    assert(pending_slots[0].fd == -1 && !vau_usb_connected());
    char ack[2];
    assert(test_recv_deadline(late[1], ack, sizeof ack, MSG_DONTWAIT) == 0);
    close(late[1]);
    refused_usb(); // Late launch after reservation, before any RP route/holding flag.
    struct stuck_usb stuck = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, stuck_usb_thread, &stuck) == 0);
    pthread_mutex_lock(&stuck.mutex);
    while (!stuck.started)
        pthread_cond_wait(&stuck.condition, &stuck.mutex);
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_nsec += 10000000; // A short host equivalent of the bounded stop wait.
    if (deadline.tv_nsec >= 1000000000) {
        ++deadline.tv_sec;
        deadline.tv_nsec -= 1000000000;
    }
    int waited = 0;
    while (!stuck.exited && !waited)
        waited = pthread_cond_timedwait(&stuck.condition, &stuck.mutex, &deadline);
    assert(waited == ETIMEDOUT && !stuck.exited);
    pthread_mutex_unlock(&stuck.mutex);
    vau_remote_play_release(0); // Real blocked owner outlived the stop deadline.
    assert(vau_remote_play_reserved() && vau_usb_blocked());
    refused_usb();
    pthread_mutex_lock(&stuck.mutex);
    stuck.exit_allowed = 1;
    pthread_cond_broadcast(&stuck.condition);
    pthread_mutex_unlock(&stuck.mutex);
    assert(pthread_join(thread, NULL) == 0 && stuck.exited);
    assert(pthread_cond_destroy(&stuck.condition) == 0);
    assert(pthread_mutex_destroy(&stuck.mutex) == 0);
    vau_remote_play_release(1); // Only the eventual join permits worker admission again.
    assert(!vau_remote_play_reserved() && !vau_usb_blocked());
    close(usb);
    usb = accept_pair(1);
    vau_usb_pause(1);
    assert(vau_usb_blocked() && !vau_usb_connected());
    refused_usb(); // Explicit pause also blocks an already-launched worker.
    vau_usb_pause(0);
    close(usb);
    usb = accept_pair(1);
    vau_usb_release();
    close(usb);
    client_drop();
    close(app);
}

static void partial_playback(void)
{
    assert(prefs_set("controller_audio", 1) == 0);
    for (size_t partial = 1; partial < 4; ++partial) {
        int app = accept_pair(0);
        int16_t frame[2 * VAU_FRAME];
        memset(frame, 0x5a, sizeof frame);
        out_push(frame);
        partial_fd = audio_clients.app.fd;
        partial_left = partial;
        out_flush(); // Real socket write, then forced EAGAIN mid-stereo-frame.
        partial_fd = -1;
        uint8_t received[4 + sizeof frame];
        assert(test_recv_deadline(app, received, partial, MSG_WAITALL) == (ssize_t)partial);
        assert(out_len == sizeof frame - partial);
        (void)vau_ext_acquire(VAU_EXT_BT); // Headset handover replaces the parked controller path.
        assert(out_len == 0);
        vau_ext_release(VAU_EXT_BT);
        assert(out_len == 4 - partial);
        memset(frame, 0x37, sizeof frame);
        out_push(frame);
        out_flush();
        size_t remaining = 4 - partial + sizeof frame;
        assert(test_recv_deadline(app, received + partial, remaining, MSG_WAITALL) == (ssize_t)remaining);
        for (size_t i = 0; i < partial; ++i)
            assert(received[i] == 0x5a);
        for (size_t i = partial; i < 4; ++i)
            assert(received[i] == 0);
        assert(memcmp(received + 4, frame, sizeof frame) == 0);
        assert(audio_clients.app.playback_phase == 0);
        client_drop();
        close(app);
    }
    assert(prefs_set("controller_audio", 0) == 0);
}

static int connect_role(int port, int valid)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(fd, (struct sockaddr *)&address, sizeof address) == 0);
    char key[66];
    memset(key, valid ? '0' : 'x',
           sizeof key); // Fixture key: 32 zero bytes, no user key.
    key[0] = '#'; key[1] = VOICE_RELAY_VERSION;
    assert(send(fd, key, sizeof key, MSG_NOSIGNAL) == sizeof key);
    return fd;
}

static void wait_flag(int usb, int wanted)
{
    for (int i = 0; i < 200; ++i) {
        if ((usb ? vau_usb_connected() : vau_app_connected()) == wanted)
            return;
        usleep(10000);
    }
    assert(!"engine ownership flag timed out");
}

static void closed(int fd)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    assert(poll(&p, 1, 2000) > 0);
    char byte;
    assert(test_recv_deadline(fd, &byte, 1, 0) == 0);
    close(fd);
}

static void alive(int fd)
{
    char byte;
    assert(test_recv_deadline(fd, &byte, 1, MSG_DONTWAIT) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

// R14-5: exercise real control sockets and framing, not just the pure policy.
static void relay_transports(void)
{
    console_mic = (mic_owner){0}; app_control = -1; app_tx_len = 0;
    attached = 1; mute = deaf = system_mute = 0;
    route_picks(0, 0);
    int16_t pcm[2 * VAU_FRAME];
    for (unsigned i = 0; i < 2 * VAU_FRAME; ++i) pcm[i] = (int16_t)i;
    int app = accept_pair(3);
    app_controls();
    uint8_t command[16];
    assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && command[0] == 'C' && (command[1] & 2) == 2);
    assert(command[2] == 12 && mic_owner_unpack(command + 8) == 0);
    assert(mic_owner_unpack(command + 12) == console_identity_generation());
    // Automatic must clear both staged and wholly unsent framed app playback.
    out_push(pcm);
    assert(app_queue('P', 0, pcm, sizeof pcm) && app_tx_len == sizeof pcm + 4);
    int relay = accept_pair(2);
    assert(!out_len && !app_tx_len && input_owner == ROUTE_APP && output_owner == ROUTE_APP);
    uint8_t wire[4096];
    assert(input_fd == relay_client.fd && output_fd == relay_client.fd);
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[0] == 'C' && wire[1] == 1);
    assert(!mic_owner_granted(&console_mic, MIC_RELAY));
    int extra = accept_pair(2);
    assert(test_recv_deadline(extra, wire, sizeof wire, MSG_DONTWAIT) == 0); close(extra);
    app_controls();
    assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && command[0] == 'C' && (command[1] & 2) == 0);
    const uint32_t generation = console_mic.generation;
    // App stays connected but suspended. Repeated ticks cannot create overlap.
    for (int i = 0; i < 100; ++i) { app_controls(); relay_controls(); }
    assert(console_mic.waiting == MIC_APP && console_mic.generation == generation);
    assert(!(relay_control & 2));
    uint8_t app_ack[8] = {'A',0,4,0};
    mic_owner_pack(app_ack + 4, generation - 1);
    assert(send(app, app_ack, 8, 0) == 8); read_mic(); app_controls();
    assert(console_mic.waiting == MIC_APP);
    mic_owner_pack(app_ack + 4, generation);
    assert(send(app, app_ack, 3, 0) == 3); read_mic();
    assert(console_mic.waiting == MIC_APP);
    assert(send(app, app_ack + 3, 5, 0) == 5); read_mic(); app_controls();
    relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[0] == 'C' && wire[1] == 3);
    assert(mic_owner_granted(&console_mic, MIC_RELAY));

    // Chat audio: a pref change during the call sends one new C frame, on the same socket.
    assert(prefs_get("voice_chat_audio") == 0 && prefs_set("voice_chat_audio", 1) == 0);
    relay_controls(); relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[0] == 'C' && wire[1] == 7);
    assert(test_recv_deadline(relay, wire, sizeof wire, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    assert(prefs_set("voice_chat_audio", 0) == 0);
    relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 3);

    // Deafen revokes both directions; undeafen must complete the close barrier.
    assert(prefs_set("voice_chat_audio", 1) == 0); // never sent without playback
    deaf = 1; external_select(); relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 0);
    assert(prefs_set("voice_chat_audio", 0) == 0);
    uint8_t closed[8] = {'A',0,4,0};
    mic_owner_pack(closed + 4, console_mic.generation);
    assert(send(relay, closed, 8, 0) == 8); relay_read();
    deaf = 0; external_select(); relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 3);

    // BT->relay selection drains a partial old M frame, including its remainder.
    route_picks(1, 3); // Unavailable BT falls back to relay.
    (void)vau_ext_acquire(VAU_EXT_BT);
    assert(input_owner == VAU_EXT_BT && console_mic.waiting == MIC_RELAY);
    const int16_t bt_mic[] = {51,52}; mic_count = 0;
    vau_ext_mic(VAU_EXT_BT, bt_mic, 2); read_ext_mic();
    assert(mic_count == 2 && mic[mic_head] == 51 && console_mic.waiting == MIC_RELAY);
    relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 1);
    const uint8_t stale_mic[] = {'M',0,4,0,9,0,9,0};
    assert(send(relay, stale_mic, 5, 0) == 5);
    route_picks(1, 1);
    assert(input_fd == relay_client.fd && !mic_count);
    assert(send(relay, stale_mic + 5, 3, 0) == 3); relay_read(); assert(!mic_count);
    mic_owner_pack(closed + 4, console_mic.generation);
    assert(send(relay, closed, 8, 0) == 8); relay_read();
    relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 3);
    vau_ext_release(VAU_EXT_BT);

    partial_fd = relay_client.fd; partial_left = 3;
    out_push(pcm); out_flush();
    assert(relay_tx_len == 1 + sizeof pcm);
    partial_left = 4096; relay_flush(); partial_fd = -1;
    assert(test_recv_deadline(relay, wire, 4 + sizeof pcm, MSG_WAITALL) == 4 + sizeof pcm);
    assert(wire[0] == 'P' && !memcmp(wire + 4, pcm, sizeof pcm));
    assert(test_recv_deadline(app, command, sizeof command, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    // Output switch preserves a partial P frame before the larger C frame.
    partial_fd = relay_client.fd; partial_left = 3;
    out_push(pcm); out_flush(); out_push(pcm); out_flush();
    (void)vau_ext_acquire(VAU_EXT_BT); route_picks(3, 1);
    assert(relay_tx_len == 1 + sizeof pcm);
    partial_left = 8192; relay_controls(); relay_flush(); partial_fd = -1;
    assert(test_recv_deadline(relay, wire, 20 + sizeof pcm, MSG_WAITALL) == 20 + sizeof pcm);
    assert(wire[0] == 'P' && wire[4 + sizeof pcm] == 'C' && wire[5 + sizeof pcm] == 2);
    route_picks(1, 1); vau_ext_release(VAU_EXT_BT); relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 3);

    // Fragmented mic plus unknown type stays aligned under exclusive ownership.
    mic_count = 0;
    const uint8_t mic_wire[] = {'?',0,1,0,99,'M',0,4,0,1,0,2,0};
    assert(send(relay, mic_wire, 7, 0) == 7); relay_read(); assert(!mic_count);
    assert(send(relay, mic_wire + 7, sizeof mic_wire - 7, 0) == sizeof mic_wire - 7);
    relay_read(); assert(mic_count == 2);
    // Old app PCM must not steal capture back from the persistent relay.
    uint8_t app_mic[12] = {'M',0,8,0}; memcpy(app_mic + 4, pcm, 8);
    assert(send(app, app_mic, 12, 0) == 12); read_mic(); external_select();
    assert(input_fd == relay_client.fd && mic_owner_granted(&console_mic, MIC_RELAY));

    // Relay failure falls back only after its generation-tagged close ACK.
    const uint8_t unavailable[] = {'S',5,0,0};
    assert(send(relay, unavailable, 4, 0) == 4); relay_read(); external_select();
    app_controls(); relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 1);
    assert(console_mic.waiting == MIC_RELAY && !mic_owner_granted(&console_mic, MIC_APP));
    uint8_t ack[8] = {'A',0,4,0};
    mic_owner_pack(ack + 4, console_mic.generation - 1);
    assert(send(relay, ack, sizeof ack, 0) == sizeof ack); relay_read();
    assert(console_mic.waiting == MIC_RELAY);
    mic_owner_pack(ack + 4, console_mic.generation);
    assert(send(relay, ack, 3, 0) == 3); relay_read();
    assert(console_mic.waiting == MIC_RELAY);
    assert(send(relay, ack + 3, 5, 0) == 5); relay_read(); app_controls();
    // Drain any revoke generation update before the grant.
    do { assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && command[0] == 'C'); } while (!(command[1] & 2));
    assert(mic_owner_granted(&console_mic, MIC_APP));
    // Confirmed peer exit, unlike suspension, cannot strand the barrier.
    close(app); read_mic();
    assert(console_mic.owner != MIC_APP && console_mic.waiting != MIC_APP);
    assert(input_fd == -1); // No app plus S(5): no console capture transport.
    const uint8_t healthy[] = {'S',3,0,0};
    assert(send(relay, healthy, 4, 0) == 4); relay_read(); external_select();
    relay_controls(); relay_flush();
    assert(test_recv_deadline(relay, wire, 16, MSG_WAITALL) == 16 && wire[1] == 3);
    app = accept_pair(3); app_controls();
    assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && (command[1] & 2) == 0);
    close(relay); relay_read(); app_controls();
    assert(relay_client.fd == -1 && input_fd == audio_clients.app.fd && output_fd == audio_clients.app.fd);
    assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && (command[1] & 2) == 2);
    unsigned before = st_out_bytes;
    out_push(pcm); out_flush();
    assert(st_out_bytes == before + sizeof pcm);
    assert(test_recv_deadline(app, wire, 4 + sizeof pcm, MSG_WAITALL) == 4 + sizeof pcm);
    assert(wire[0] == 'P' && !memcmp(wire + 4, pcm, sizeof pcm));
    mic_count = 0;
    assert(send(app, app_mic, sizeof app_mic, 0) == sizeof app_mic); read_mic();
    assert(mic_count == 4 && mic[mic_head + 1] == pcm[1]);
    close(app); read_mic();
    attached = 0; external_select();
}

// Identity handoff uses the same close/ACK barrier even when producer stays selected.
static void console_identity_handoff(void)
{
    console_user_test_name(99, CONSOLE_DUMMY_NAME, 1);
    console_user_test_name(1, "second-real", 1);
    assert(prefs_set("voice_chat_audio", 1) == 0);
    for (unsigned role = MIC_APP; role <= MIC_RELAY; ++role) {
        console_user_test_foreground(0); console_user_poll();
        attached = 1; mute = deaf = system_mute = 0; route_picks(0, 0);
        int peer = accept_pair(role == MIC_APP ? 3 : 2);
        if (role == MIC_APP) app_controls();
        uint8_t control[16];
        assert(test_recv_deadline(peer, control, sizeof control, MSG_WAITALL) == sizeof control);
        assert(control[1] & 2);
        assert(!!(control[1] & 4) == (role == MIC_RELAY)); // chat audio: the relay only
        const uint32_t grant = mic_owner_unpack(control + 4);
        const uint8_t old_pcm[] = {'M',0,4,0,61,0,62,0};
        mic_count = 0;
        console_user_test_foreground(99); console_user_poll();
        assert(send(peer, old_pcm, sizeof old_pcm, 0) == sizeof old_pcm);
        if (role == MIC_APP) read_mic(); else relay_read();
        assert(mic_count == 2 && !console_mic.waiting && console_mic.generation == grant);
        if (role == MIC_APP) app_controls(); else { relay_controls(); relay_flush(); }
        alive(peer); // A -> dummy leaves uid, generation, grant and session untouched.

        // A partial old frame completes after B becomes effective: discard it.
        assert(send(peer, old_pcm, 5, 0) == 5);
        if (role == MIC_APP) read_mic(); else relay_read();
        console_user_test_foreground(1); console_user_poll();
        assert(send(peer, old_pcm + 5, sizeof old_pcm - 5, 0) == sizeof old_pcm - 5);
        if (role == MIC_APP) read_mic(); else relay_read();
        assert(!mic_count && console_mic.waiting == role && console_mic.generation == grant + 1);
        if (role == MIC_APP) app_controls(); else { relay_controls(); relay_flush(); }
        assert(test_recv_deadline(peer, control, sizeof control, MSG_WAITALL) == sizeof control);
        // A's call must not reach B's headset as chat audio, now or once the mic is granted.
        assert(!(control[1] & 6) && mic_owner_unpack(control + 8) == 1);
        // Old queued PCM before the close ACK cannot cross into B's encoder.
        assert(send(peer, old_pcm, sizeof old_pcm, 0) == sizeof old_pcm);
        if (role == MIC_APP) read_mic(); else relay_read();
        assert(!mic_count && console_mic.waiting == role);
        uint8_t ack[] = {'A',0,4,0,0,0,0,0};
        mic_owner_pack(ack + 4, console_mic.generation);
        assert(send(peer, ack, sizeof ack, 0) == sizeof ack);
        if (role == MIC_APP) read_mic(); else relay_read();
        if (role == MIC_APP) app_controls(); else { relay_controls(); relay_flush(); }
        assert(test_recv_deadline(peer, control, sizeof control, MSG_WAITALL) == sizeof control);
        assert((control[1] & 6) == 2 && mic_owner_granted(&console_mic, role));
        assert(send(peer, old_pcm, sizeof old_pcm, 0) == sizeof old_pcm);
        if (role == MIC_APP) read_mic(); else relay_read();
        assert(mic_count == 2);
        close(peer);
        if (role == MIC_APP) read_mic(); else relay_read();
        if (role == MIC_RELAY) {
            // The voice connection comes back, first with nobody on screen, then with B.
            peer = accept_pair(2);
            for (int user = -1; user <= 1; user += 2) {
                console_user_test_foreground(user); console_user_poll();
                attached = 0; relay_controls(); attached = 1; relay_controls();
                assert((relay_control & 5) == 1);
            }
            console_user_test_foreground(0); console_user_poll(); relay_controls();
            assert((relay_control & 5) == 5); // back to A
            close(peer); relay_read();
        }
        attached = 0; external_select();
    }
    assert(prefs_set("voice_chat_audio", 0) == 0);
    console_user_test_foreground(0); console_user_poll();
    console_mic_select();
    input_owner = ROUTE_APP;
    req_head = req_count = 0;
    vad_on = audio_ok = 0;
    req_push(0); // A stop queued just before foreground identity becomes unknown.
    console_user_test_foreground(-1); console_user_poll();
    console_mic_select();
    assert(req_count == 1 && !reqs[req_head].speaking);
    console_user_test_foreground(0); console_user_poll();
    console_mic_select();
    assert(req_count == 1 && !reqs[req_head].speaking);
    mic_state_reset();
}

static unsigned pressure_controls, pressure_audio;
static int pressure_frame(void *context, uint8_t type, uint8_t flags, const uint8_t *data, unsigned n)
{
    (void)context; (void)flags;
    if (type == 'C') { assert(n == 12); ++pressure_controls; }
    else {
        assert(type == 'P' && n == 512); ++pressure_audio;
        for (unsigned i = 0; i < n; ++i) assert(data[i] == 0x5a);
    }
    return 1;
}

static void transport_backpressure(void)
{
    for (unsigned role = MIC_APP; role <= MIC_RELAY; ++role) {
        assert(audio_clients.app.fd < 0 && relay_client.fd < 0);
        attached = 1; mute = deaf = system_mute = 0; route_picks(0, 0);
        int peer = accept_pair(role == MIC_APP ? 3 : 2);
        if (role == MIC_APP) app_controls();
        uint8_t control[16];
        assert(test_recv_deadline(peer, control, 16, MSG_WAITALL) == 16 && (control[1] & 2));
        int fd = role == MIC_APP ? audio_clients.app.fd : relay_client.fd;
        uint8_t pcm[512]; memset(pcm, 0x5a, sizeof pcm);
        assert(role == MIC_APP ? app_queue('P', 0, pcm, sizeof pcm) : relay_queue('P', 0, pcm, sizeof pcm));
        partial_fd = fd; partial_left = 3;
        if (role == MIC_APP) app_flush(); else relay_flush();
        uint8_t prefix[3]; assert(test_recv_deadline(peer, prefix, 3, MSG_WAITALL) == 3);
        // Queue far more than 32 KiB without reading or allowing another write.
        // Overflow must discard whole playback frames, never the control socket.
        uint8_t generation[12]; int32_t user; uint32_t identity;
        console_identity_control(generation, &user, &identity);
        for (unsigned i = 0; i < 160; ++i) {
            assert(role == MIC_APP ? app_queue('P', 0, pcm, sizeof pcm) : relay_queue('P', 0, pcm, sizeof pcm));
            if (i == 20) assert(role == MIC_APP ? app_queue('C', 2, generation, 12) : relay_queue('C', 3, generation, 12));
            assert((role == MIC_APP ? audio_clients.app.fd : relay_client.fd) == fd);
            assert(mic_owner_granted(&console_mic, role));
        }
        size_t remaining = role == MIC_APP ? app_tx_len : relay_tx_len;
        assert(remaining < 32768 && remaining > sizeof pcm);
        partial_fd = -1;
        if (role == MIC_APP) app_flush(); else relay_flush();
        uint8_t wire[32768];
        assert(test_recv_deadline(peer, wire, remaining, MSG_WAITALL) == (ssize_t)remaining);
        voice_relay_parser parser = {0}; pressure_controls = pressure_audio = 0;
        assert(voice_relay_feed(&parser, prefix, 3, pressure_frame, NULL));
        assert(voice_relay_feed(&parser, wire, remaining, pressure_frame, NULL));
        assert(!parser.used && pressure_controls == 1 && pressure_audio > 0);
        // The retained socket still observes exit while a close ACK is pending.
        mute = 1; external_select();
        assert(console_mic.waiting == role);
        close(peer);
        if (role == MIC_APP) read_mic(); else relay_read();
        assert(console_mic.owner != role && console_mic.waiting != role);

        for (int protocol_error = 0; protocol_error < 2; ++protocol_error) {
            mute = 0; external_select();
            peer = accept_pair(role == MIC_APP ? 3 : 2);
            if (role == MIC_APP) app_controls();
            assert(test_recv_deadline(peer, control, 16, MSG_WAITALL) == 16 && (control[1] & 2));
            fd = role == MIC_APP ? audio_clients.app.fd : relay_client.fd;
            if (protocol_error) {
                const uint8_t invalid[] = {'M',0,1,16}; // Length 4097.
                assert(send(peer, invalid, sizeof invalid, 0) == sizeof invalid);
                if (role == MIC_APP) read_mic(); else relay_read();
            } else {
                assert(role == MIC_APP ? app_queue('P', 0, pcm, sizeof pcm) : relay_queue('P', 0, pcm, sizeof pcm));
                failed_fd = fd;
                if (role == MIC_APP) app_flush(); else relay_flush();
                failed_fd = -1;
            }
            assert((role == MIC_APP ? audio_clients.app.fd : relay_client.fd) == -1);
            assert(console_mic.owner != role && console_mic.waiting != role);
            close(peer);
        }
        attached = 0; external_select();
    }
}

static void external_mic_handoff(void)
{
    for (unsigned choice = 3; choice <= 4; ++choice) {
        vau_ext_owner owner = choice == 3 ? VAU_EXT_BT : VAU_EXT_USB;
        attached = 1; mute = deaf = system_mute = 0; route_picks(1, 1);
        int app = accept_pair(3); app_controls();
        uint8_t command[16];
        assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && (command[1] & 2) == 2);
        (void)vau_ext_acquire(owner); route_picks(1, (int)choice);
        assert(input_owner == (int)owner && console_mic.waiting == MIC_APP);
        int relay = accept_pair(2);
        assert(test_recv_deadline(relay, command, 16, MSG_WAITALL) == 16 && !(command[1] & 2));
        app_controls();
        assert(test_recv_deadline(app, command, 16, MSG_WAITALL) == 16 && !(command[1] & 2));
        assert(!mic_owner_granted(&console_mic, MIC_APP) && !mic_owner_granted(&console_mic, MIC_RELAY));
        const int16_t samples[] = {61,62}; mic_count = 0;
        vau_ext_mic(owner, samples, 2); read_ext_mic();
        assert(console_mic.waiting == MIC_APP); // No ACK, yet external input already flows.
        assert(mic_count == 2 && mic[mic_head] == 61 && mic[(mic_head + 1) % MIC_CAP] == 62);
        uint8_t ack[] = {'A',0,4,0,0,0,0,0}; mic_owner_pack(ack + 4, console_mic.generation);
        assert(send(app, ack, 8, 0) == 8); read_mic(); app_controls(); relay_controls();
        assert(console_mic.owner == MIC_NONE && !console_mic.waiting);
        assert(!(app_control & 2) && !(relay_control & 2));
        close(app); read_mic(); close(relay); relay_read();
        vau_ext_release(owner); attached = 0; route_picks(0, 0);
    }
}

static void relay_picks(void)
{
    assert(prefs_set("overlay", 0) == 0);
    route_picks(3, 4);
    reload_result = 0; test_overlay_state = "reloading";
    assert(vau_relay_pick(1) == 0 && reload_calls == 1 && prefs_get("overlay") == 1);
    assert(vau_relay_pick(0) == -1 && reload_calls == 1);
    relay_pick_service();
    vau_relay_status status; vau_relay_snapshot(&status);
    assert(status.seq == 1 && status.input && !strcmp(status.result, "pending"));
    int relay = accept_pair(2);
    relay_pick_service();
    vau_relay_snapshot(&status);
    assert(status.connected && !strcmp(status.result, "ok") && prefs_get("microphone") == 1);
    assert(prefs_get("speaker") == 3);
    close(relay); relay_read();
    assert(prefs_set("overlay", 0) == 0);
    assert(vau_relay_pick(0) == 0);
    relay_pick.deadline = now_ms() - 1; relay_tick(); relay_pick_service();
    vau_relay_snapshot(&status);
    assert(status.seq == 2 && !strcmp(status.result, "failed"));
    assert(prefs_get("overlay") == 0 && prefs_get("speaker") == 3 && prefs_get("microphone") == 1);
    reload_result = -1;
    assert(vau_relay_pick(0) == 0 && !strcmp(relay_pick.result, "failed") && prefs_get("overlay") == 0);
    reload_result = 0;
    assert(vau_relay_pick(0) == 0);
    test_overlay_state = "stopped"; relay_tick(); // a slow start is not a failure
    assert(!strcmp(relay_pick.result, "pending") && prefs_get("overlay") == 1);
    relay_pick.deadline = now_ms() - 1; relay_tick(); relay_pick_service();
    assert(!strcmp(relay_pick.result, "failed") && prefs_get("overlay") == 0);
    // The off observation predates the new pick created inside overlay_state().
    test_overlay_state = "off";
    pick_during_overlay_read = 1;
    unsigned old_seq = relay_pick.seq;
    relay_service_check();
    assert(relay_pick.seq == old_seq + 1 && relay_pick.pending);
    assert(!strcmp(relay_pick.result, "pending"));
    // Same pick, but the read began before reload activation was published.
    activation_during_overlay_read = relay_pick.preference_token;
    relay_pick.preference_token = 0;
    relay_service_check();
    assert(relay_pick.pending && !strcmp(relay_pick.result, "pending"));
    relay_service_check(); // A sample begun after activation still cancels it.
    assert(!relay_pick.pending && !strcmp(relay_pick.result, "failed"));
    relay_pick_service();
    // Reuse leaves an old token: both pre-preview and reload observations stay unarmed.
    assert(relay_pick.preference_token != 0);
    check_unarmed_preview = check_unarmed_reload = 1;
    assert(vau_relay_pick(0) == 0);
    assert(!check_unarmed_preview && !check_unarmed_reload && relay_pick.pending);
    assert(relay_pick.preference_token != 0);
    relay_service_check();
    assert(!relay_pick.pending && !strcmp(relay_pick.result, "failed"));
    relay_pick_service();
    test_overlay_state = "reloading";
    route_picks(0, 0);
}

// Release retries use virtual time: exercise backoff without sleeping or threads.
static _Atomic int64_t mute_test_ms;
static _Atomic int mute_clock_live;
int64_t voice_mute_test_now(void) { return mute_clock_live ? now_ms() : mute_test_ms; }
void voice_mute_test_finish(void);
static void mute_retry_tick(void)
{
    mute_test_ms += 1000; // at least the maximum retry delay
    voice_tick();
    if (pump_mute) voice_mute_test_drain();
}

static int system_set_result, system_set_calls, system_set_muted;
static int engine_system_mute_set(int muted)
{
    // The platform call must run without the audio or voice mutex held.
    assert(pthread_mutex_trylock(&mu) == 0);
    pthread_mutex_unlock(&mu);
    (void)voice_request_pending();
    system_set_calls++;
    system_set_muted = muted;
    return system_set_result;
}

static int r6_race_mode, r6_gap_checked;
static _Atomic int32_t sim_fg_user;
static _Atomic int sim_user_muted[2], sim_user_switches[2], sim_user_fail_mask;
static _Atomic int sim_user_failures[2];
static int sim_readback_fail_once, sim_get_fail_once;
static int32_t sim_foreground_after_get;

static void assert_mic_blocked_in_gap(void)
{
    // Runs after stale unmute (or poll seeing unmuted console) and before corrective remute IPC.
    pthread_mutex_lock(&mu);
    assert(!system_mute && mute && !mic_wanted);
    int16_t loud[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++)
        loud[i] = 10000;
    mic_push((const uint8_t *)loud, sizeof loud);
    unsigned sent_before = st_sent;
    tx();
    relay_controls();
    assert(!mic_count && !vad_on && !req_count && st_sent == sent_before && !(relay_control & 2));
    pthread_mutex_unlock(&mu);
    r6_gap_checked++;
}

static void r6_before_hook(int32_t user, int muted)
{
    (void)user;
    if (r6_race_mode == 1 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_join(NULL, "r6-rejoin");
        r6_race_mode = 7;
        system_mute_before_hook = r6_before_hook;
    } else if (r6_race_mode == 7 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        assert_mic_blocked_in_gap();
    } else if (r6_race_mode == 3 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_join(NULL, "r6-rejoin-fail");
        r6_race_mode = 6;
        system_mute_before_hook = r6_before_hook;
    } else if (r6_race_mode == 6 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        assert_mic_blocked_in_gap();
        system_set_result = -1;
    } else if (r6_race_mode == 2 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_leave_deferred(); // quit queues release while the mute write is in flight
    } else if (r6_race_mode == 4 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_leave();
        r6_race_mode = 5;
        system_mute_before_hook = r6_before_hook;
    } else if (r6_race_mode == 5 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        system_set_result = -1;
    } else if (r6_race_mode == 8 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_join(NULL, "r6-rb-rejoin");
        sim_readback_fail_once = 1; // switch-to-unmuted succeeds, subsequent readback fails
        r6_race_mode = 9;
        system_mute_before_hook = r6_before_hook;
    } else if (r6_race_mode == 9 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        assert(sim_user_muted[0] == 0); // switch-to-unmuted took effect before readback failed
        system_mute_update(0);          // simulate poll seeing the unmuted console in the gap
        assert_mic_blocked_in_gap();
    } else if (r6_race_mode == 10 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        voice_join(NULL, "r6-rb-rejoin-fail");
        sim_readback_fail_once = 1;
        r6_race_mode = 11;
        system_mute_before_hook = r6_before_hook;
    } else if (r6_race_mode == 11 && muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        assert(sim_user_muted[0] == 0);
        system_mute_update(0);
        assert_mic_blocked_in_gap();
        sim_user_fail_mask = 1; // corrective remute also fails
    } else if (r6_race_mode == 12 && !muted) {
        r6_race_mode = 0;
        system_mute_before_hook = NULL;
        assert(voice_set_flags(1, -1) == 0);
        sim_readback_fail_once = 1;
        r6_race_mode = 9;
        system_mute_before_hook = r6_before_hook;
    }
}

static int sim_user_index(int32_t user)
{
    return user == 0x10000001 ? 0 : user == 0x10000002 ? 1 : -1;
}
static int sim_fg(int32_t *user) { *user = sim_fg_user; return 0; }
static int sim_get_user(int32_t user, int *muted)
{
    int idx = sim_user_index(user);
    if (idx < 0) return -1;
    if (sim_get_fail_once) {
        sim_get_fail_once = 0;
        return -1;
    }
    *muted = sim_user_muted[idx];
    if (sim_foreground_after_get) {
        sim_fg_user = sim_foreground_after_get;
        sim_foreground_after_get = 0;
    }
    return 0;
}
static int sim_switch_user(int32_t user, int muted)
{
    int idx = sim_user_index(user);
    if (idx < 0) return -1;
    if (sim_user_fail_mask & (1 << idx)) {
        ++sim_user_failures[idx]; // failure is decided before the test enables recovery
        return -1;
    }
    sim_user_muted[idx] = !!muted;
    sim_user_switches[idx]++;
    if (sim_readback_fail_once) {
        sim_readback_fail_once = 0;
        sim_get_fail_once = 1;
    }
    return 0;
}

// Exercise the real engine and voice state together, without a PS5 SDK or thread.
static void universal_mute(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    peer_receive_timeout(fds[1]);
    relay_client.fd = fds[0];
    relay_control = -1;
    input_owner = output_owner = ROUTE_APP;
    input_fd = output_fd = relay_client.fd;
    attached = 1;
    voice_op4 request;
    // A Rooms join of a DM call that is over by the time it is sent is never sent; any other join is.
    voice_join_live(NULL, "umm-test");
    assert(voice_set_flags(0, 0) == 0); // still the same waiting join
    voice_check_live_join(call_over);
    assert(voice_take_request(&request) && !request.channel[0] && !voice_wanted());
    voice_join_live(NULL, "umm-test");
    cJSON *fresh = cJSON_Parse("{\"session_id\":\"fresh\"}");
    voice_on_ready(fresh); // a new session queues it again, and it is still checked
    cJSON_Delete(fresh);
    voice_check_live_join(call_over);
    assert(voice_take_request(&request) && !request.channel[0] && !voice_wanted());
    cJSON *none = cJSON_Parse("{}");
    voice_on_ready(none); // forget the session: later tests' voice states carry others
    cJSON_Delete(none);
    voice_join_live(NULL, "umm-test");
    voice_check_live_join(call_on);
    assert(voice_take_request(&request) && !strcmp(request.channel, "umm-test"));
    voice_check_live_join(call_over); // sent already: Discord answers
    assert(!voice_take_request(&request) && voice_wanted());
    voice_leave();
    voice_take_request(&request);
    voice_join_live("7", "umm-test"); // a server room needs no call
    voice_check_live_join(call_over);
    assert(voice_take_request(&request) && !strcmp(request.channel, "umm-test"));
    voice_leave();
    voice_take_request(&request);
    voice_join(NULL, "umm-test"); // starting a call is allowed
    voice_check_live_join(call_over);
    assert(voice_wanted());
    assert(voice_set_flags(0, 0) == 0);
    assert(voice_take_request(&request) && !request.mute && !request.system_mute);
    assert(mic_wanted);

    for (int user_mute = 0; user_mute <= 1; user_mute++) {
        assert(voice_set_flags(user_mute, 0) == 0);
        assert(voice_take_request(&request));
        mic_count = 1;
        system_mute_update(1);
        assert(!mic_count);
        assert(system_mute && !mic_wanted && mute == user_mute);
        assert(voice_take_request(&request) && request.system_mute);
        assert(request.mute == user_mute && (request.mute || request.system_mute));
        char *text = voice_state_json();
        cJSON *state = cJSON_Parse(text);
        free(text);
        assert(state && cJSON_IsTrue(cJSON_GetObjectItem(state, "system_mute")));
        assert(cJSON_IsTrue(cJSON_GetObjectItem(state, "mute")) == user_mute);
        cJSON_Delete(state);
        relay_controls(); relay_flush();
        uint8_t wire[16];
        assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_WAITALL) == 16);
        assert(wire[0] == 'C' && wire[1] == 1); // Speaker stays on, mic off.
        assert(relay_frame(NULL, 'A', 0, wire + 4, 4));
        system_mute_update(1);
        assert(!voice_request_pending()); // No repeated voice update for an unchanged UMM.

        system_mute_update(0);
        assert(!system_mute && mic_wanted == !user_mute && mute == user_mute);
        assert(voice_take_request(&request) && !request.system_mute);
        assert((request.mute || request.system_mute) == user_mute);
        relay_controls(); relay_flush();
        if (!user_mute) {
            assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_WAITALL) == 16);
            assert(wire[0] == 'C' && wire[1] == 3);
        } else {
            assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_DONTWAIT) == -1);
            assert(errno == EAGAIN || errno == EWOULDBLOCK);
        }
    }

    system_mute_set_hook = engine_system_mute_set;
    for (int fail = 0; fail <= 1; fail++) {
        system_set_result = fail ? -1 : 0;
        for (int requested = 1; requested >= 0; requested--) {
            int calls = system_set_calls;
            assert(voice_set_flags(requested, -1) == 0);
            // Already at the target (a failed mute left the console unmuted): no switch call.
            assert(system_set_calls == calls + !(fail && !requested));
            assert(system_set_calls == calls || system_set_muted == requested);
            assert(voice_take_request(&request));
            assert(request.mute == (fail ? requested : 0));
            assert(request.system_mute == (fail ? 0 : requested));
            assert((request.mute || request.system_mute) == requested);
            assert(mute == request.mute && system_mute == request.system_mute);
            assert(mic_wanted == !requested);
        }
    }
    // A failed system set leaves a user mute; successful unmute must clear it.
    assert(voice_set_flags(1, -1) == 0);
    assert(voice_take_request(&request) && request.mute && !request.system_mute);
    system_set_result = 0;
    assert(voice_set_flags(0, -1) == 0);
    assert(voice_take_request(&request) && !request.mute && !request.system_mute);
    assert(!mute && !system_mute && mic_wanted);
    assert(voice_set_flags(1, -1) == 0);
    assert(voice_take_request(&request) && !request.mute && request.system_mute);
    system_mute_update(0); // Controller unmute fully unmutes after a successful app mute.
    assert(voice_take_request(&request) && !request.mute && !request.system_mute);
    assert(!mute && !system_mute && mic_wanted);
    // Deafen-only requests leave system mute alone.
    int calls = system_set_calls;
    assert(voice_set_flags(-1, 1) == 0);
    assert(system_set_calls == calls && !mic_wanted);
    assert(voice_take_request(&request) && request.deaf);
    assert(voice_set_flags(-1, 0) == 0 && mic_wanted);
    assert(voice_take_request(&request) && !request.deaf);
    // Mute twice: the second request finds the console muted and does not switch it again.
    calls = system_set_calls;
    assert(voice_set_flags(1, -1) == 0 && system_set_calls == calls + 1);
    voice_take_request(&request);
    assert(voice_set_flags(1, -1) == 0 && system_set_calls == calls + 1 && system_mute && !mute);
    voice_take_request(&request);
    // Leaving a call while muted gives the console its mic back.
    voice_leave();
    assert(system_set_calls == calls + 2 && system_set_muted == 0 && !system_mute);
    voice_take_request(&request);
    // No call: leaving never touches a console mute that is not ours.
    system_mute_update(1);
    calls = system_set_calls;
    voice_leave();
    assert(system_set_calls == calls && system_mute);
    system_mute_update(0);
    voice_take_request(&request);
    // A new call starts muted on the console's mute (the controller light shows it).
    voice_join(NULL, "umm-test");
    assert(system_set_calls == calls + 1 && system_set_muted == 1 && system_mute && !mute && !mic_wanted);
    assert(voice_take_request(&request) && !request.mute && request.system_mute);
    voice_leave(); // and ending it unmutes the console
    assert(system_set_calls == calls + 2 && system_set_muted == 0 && !system_mute);
    voice_take_request(&request);
    // The switch "works" but the console reads back unmuted: the start mute stays Discord-only.
    system_mute_readback = 0;
    voice_join(NULL, "umm-test");
    assert(system_set_calls == calls + 3 && mute && !system_mute && !mic_wanted);
    assert(voice_take_request(&request) && request.mute && !request.system_mute);
    system_mute_readback = -1;
    voice_leave();
    voice_take_request(&request);
    // A failed unmute at the end of a call stays due and is retried by the tick.
    voice_join(NULL, "umm-test");
    voice_take_request(&request);
    assert(system_mute);
    system_set_result = -1;
    voice_leave();
    assert(system_mute);
    system_set_result = 0;
    calls = system_set_calls;
    voice_tick(); // failed release must not spin before its first 50 ms deadline
    assert(system_set_calls == calls && system_mute);
    mute_test_ms += 49;
    voice_tick();
    assert(system_set_calls == calls && system_mute);
    ++mute_test_ms;
    voice_tick();
    assert(!system_mute && system_set_calls == calls + 1);
    calls = system_set_calls;
    mute_retry_tick(); // released: nothing more to do
    assert(system_set_calls == calls);
    voice_take_request(&request);

    // Backoff progresses through every delay, then stays capped at one second.
    voice_join(NULL, "backoff");
    system_set_result = -1;
    voice_leave();
    const int delays[] = {50, 100, 200, 400, 800, 1000, 1000};
    for (unsigned i = 0; i < sizeof delays / sizeof *delays; ++i) {
        calls = system_set_calls;
        mute_test_ms += delays[i] - 1;
        voice_tick();
        assert(system_set_calls == calls);
        ++mute_test_ms;
        voice_tick();
        assert(system_set_calls == calls + 1 && system_mute);
    }
    system_set_result = 0;
    mute_retry_tick();
    assert(!system_mute);

    // A new owner cancels an older backed-off job before its own mute IPC.
    voice_join(NULL, "dedupe-first");
    system_set_result = -1;
    voice_leave();
    system_set_result = 0;
    r6_race_mode = 2; // retire the second owner while its mute IPC is in flight
    system_mute_before_hook = r6_before_hook;
    voice_join(NULL, "dedupe-second");
    assert(!r6_race_mode && !system_mute);
    system_mute_update(1); // manual mute after the newer release succeeded
    calls = system_set_calls;
    mute_retry_tick();
    assert(system_set_calls == calls && system_mute);
    system_mute_update(0);
    voice_take_request(&request);

    // R6-1: a new call starting in release_try's unlocked gap must not transmit before remute.
    r6_gap_checked = 0;
    voice_join(NULL, "r6-first");
    voice_take_request(&request);
    assert(system_mute && !mute && !mic_wanted);
    system_set_result = -1;
    voice_leave();
    assert(system_mute);
    system_set_result = 0;
    r6_race_mode = 1;
    system_mute_before_hook = r6_before_hook;
    mute_retry_tick();
    assert(r6_race_mode == 0 && r6_gap_checked == 1 && system_mute && !mute && !mic_wanted);
    voice_take_request(&request);
    voice_leave();
    assert(!system_mute);
    voice_take_request(&request);

    // R6-1: if re-muting fails after a raced unmute, stay blocked across the gap and fall back.
    voice_join(NULL, "r6-first-fail");
    voice_take_request(&request);
    system_set_result = -1;
    voice_leave();
    system_set_result = 0;
    r6_race_mode = 3;
    system_mute_before_hook = r6_before_hook;
    mute_retry_tick();
    assert(r6_race_mode == 0 && r6_gap_checked == 2 && !system_mute && mute && !mic_wanted);
    system_set_result = 0;
    voice_take_request(&request);
    voice_leave();
    assert(!system_mute);
    voice_take_request(&request);

    // R6-1: voice_set_flags(1) racing voice_leave must arm release and undo the late mute.
    voice_join(NULL, "r6-flags");
    assert(voice_set_flags(0, -1) == 0 && !system_mute && !mute);
    voice_take_request(&request);
    r6_race_mode = 2;
    system_mute_before_hook = r6_before_hook;
    assert(voice_set_flags(1, -1) == 0); // Accepted before the controller observes leave.
    assert(r6_race_mode == 0 && !system_mute);
    voice_take_request(&request);

    // R6-1: if the immediate undo after a late mute fails, voice_tick retries and clears it.
    voice_join(NULL, "r6-flags-retry");
    assert(voice_set_flags(0, -1) == 0 && !system_mute);
    voice_take_request(&request);
    r6_race_mode = 4;
    system_mute_before_hook = r6_before_hook;
    assert(voice_set_flags(1, -1) == 0); // Accepted before the controller observes leave.
    assert(r6_race_mode == 0 && system_mute);
    system_set_result = 0;
    mute_retry_tick();
    assert(!system_mute);
    voice_take_request(&request);

    // R14-1: a console user switch mid-call releases user A's mute without touching user B.
    system_mute_fg_hook = sim_fg;
    system_mute_get_user_hook = sim_get_user;
    system_mute_switch_user_hook = sim_switch_user;
    // A manual mute predating the call creates a target, but no release obligation.
    sim_fg_user = 0x10000001;
    sim_user_muted[0] = 1;
    sim_user_muted[1] = 0;
    sim_user_fail_mask = 0;
    calls = sim_user_switches[0];
    voice_join(NULL, "review-manual-mute");
    voice_leave();
    assert(sim_user_muted[0] == 1 && sim_user_switches[0] == calls);
    voice_take_request(&request);

    // Bind A at acceptance while the drain is blocked; B must never become its target.
    sim_user_muted[0] = 0;
    assert(vau_system_mute_begin(1));
    voice_join(NULL, "review-bound-user");
    sim_fg_user = 0x10000002;
    vau_system_mute_end();
    voice_tick();
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0 && mute && !mic_wanted);
    voice_leave();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);
    voice_take_request(&request);

    // Missing identity at acceptance must not be resolved later by the drain.
    sim_fg_user = -1;
    assert(vau_system_mute_begin(1));
    voice_join(NULL, "review-no-user");
    sim_fg_user = 0x10000001;
    vau_system_mute_end();
    voice_tick();
    assert(sim_user_muted[0] == 0 && mute && !mic_wanted);
    voice_leave();
    voice_take_request(&request);

    // A successful unmute with failed readback must not erase a newer manual mute.
    voice_join(NULL, "review-uncertain-release");
    assert(sim_user_muted[0] == 1);
    sim_readback_fail_once = 1;
    voice_leave();
    assert(sim_user_muted[0] == 0 && !sim_get_fail_once);
    sim_user_muted[0] = 1; // manual mute before any poll observes the unmuted state
    calls = sim_user_switches[0];
    mute_retry_tick();
    assert(sim_user_muted[0] == 1 && sim_user_switches[0] == calls);
    voice_take_request(&request);

    // Poll reads unmuted A, then foreground changes to muted B before publication.
    sim_user_muted[0] = 0;
    sim_user_muted[1] = 1;
    voice_join(NULL, "review-stale-poll");
    assert(voice_set_flags(0, 0) == 0);
    system_mute_update(1);
    sim_foreground_after_get = 0x10000002;
    vau_system_mute_poll();
    assert(!sim_foreground_after_get && system_mute && !mic_wanted);
    voice_leave();
    voice_take_request(&request);

    sim_fg_user = 0x10000001;
    sim_user_muted[0] = 0;
    sim_user_muted[1] = 1;
    sim_user_switches[0] = sim_user_switches[1] = 0;
    sim_user_fail_mask = 0;
    voice_join(NULL, "r14-switch");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    assert(sim_user_switches[0] == 1 && sim_user_switches[1] == 0);
    sim_fg_user = 0x10000002; // console switched to user B mid-call
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1);
    assert(sim_user_switches[0] == 2 && sim_user_switches[1] == 0);

    // R14-1: mid-call flag changes and failed-release retries also target user A, not user B.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-retry");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    sim_fg_user = 0x10000002;
    assert(voice_set_flags(0, -1) == 0 && sim_user_muted[0] == 0 && sim_user_muted[1] == 1);
    voice_take_request(&request);
    assert(voice_set_flags(1, -1) == 0 && sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    voice_take_request(&request);
    sim_user_fail_mask = 3;
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    sim_user_fail_mask = 0;
    mute_retry_tick();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1 && sim_user_switches[1] == 0);

    // R14-1: muting after switching foreground to unmuted user B keeps Discord mute asserted.
    sim_fg_user = 0x10000001;
    sim_user_muted[0] = 0;
    sim_user_muted[1] = 0;
    sim_user_switches[0] = sim_user_switches[1] = 0;
    voice_join(NULL, "r14-unmuted-b");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0 && system_mute && !mute && !mic_wanted);
    sim_fg_user = 0x10000002;
    system_mute_update(0); // poll sees foreground user B is unmuted
    assert(!system_mute && !mute && mic_wanted);
    voice_take_request(&request);
    assert(voice_set_flags(1, -1) == 0);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0 && sim_user_switches[1] == 0);
    assert(mute && !system_mute && !mic_wanted);
    assert(voice_take_request(&request) && request.mute && !request.system_mute);
    assert(voice_set_flags(0, -1) == 0);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0 && sim_user_switches[1] == 0);
    assert(!mute && !system_mute && mic_wanted);
    voice_take_request(&request);
    assert(voice_set_flags(1, -1) == 0 && mute && !mic_wanted);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0 && sim_user_switches[1] == 0);
    voice_take_request(&request);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0 && sim_user_switches[1] == 0);

    // R14-1: channel switch after foreground switch releases user A instead of orphaning A.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-ch-x");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0 && system_mute && !mute && !mic_wanted);
    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-ch-y"); // switch without leaving
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1 && system_mute && !mute && !mic_wanted);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);

    // R14-1: channel switch retains user A's pending release across failed IPC until a tick succeeds.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-ch-x2");
    voice_take_request(&request);
    sim_fg_user = 0x10000002;
    sim_user_fail_mask = 1; // A's unmute fails while B's mute succeeds
    voice_join(NULL, "r14-ch-y2");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1 && system_mute && !mute && !mic_wanted);
    sim_user_fail_mask = 0;
    mute_retry_tick();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);

    // R14-1: joining as B while A's release fails keeps retrying A across ticks and B's leave.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-fail-a");
    voice_take_request(&request);
    sim_user_fail_mask = 1;
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1);
    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-join-b");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1 && system_mute && !mute && !mic_wanted);
    mute_retry_tick();
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    voice_leave(); // B releases even while A's IPC still fails
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0);
    sim_user_fail_mask = 0;
    mute_retry_tick(); // A finally releases
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);

    // R14-1: pending release of A also succeeds on a tick during B's call once A's IPC recovers.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-fail-a2");
    voice_take_request(&request);
    sim_user_fail_mask = 1;
    voice_leave();
    voice_take_request(&request);
    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-join-b2");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1);
    sim_user_fail_mask = 0;
    mute_retry_tick();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);

    // R6-1 (uncertain readback): suspended old release switches to unmuted, then status readback
    // fails after a new call joined as the same user. Reconcile before dropping software mute so
    // the next poll seeing the unmuted console never enables audio.
    sim_fg_user = 0x10000001;
    sim_user_muted[0] = sim_user_muted[1] = 0;
    sim_user_fail_mask = 0;
    sim_readback_fail_once = sim_get_fail_once = 0;
    voice_join(NULL, "r6-rb-first");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && system_mute && !mute && !mic_wanted);
    sim_user_fail_mask = 1;
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1);
    sim_user_fail_mask = 0;
    r6_gap_checked = 0;
    r6_race_mode = 8;
    system_mute_before_hook = r6_before_hook;
    mute_retry_tick();
    assert(r6_race_mode == 0 && r6_gap_checked == 1 && !sim_readback_fail_once && !sim_get_fail_once);
    assert(sim_user_muted[0] == 1);
    system_mute_update(sim_user_muted[0]); // next successful poll confirms console is muted again
    assert(system_mute && !mute && !mic_wanted);
    voice_take_request(&request);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0);

    // R6-1 (uncertain readback + failed remute): if corrective remute also fails after a
    // switch-succeeded/readback-failed release, Discord mute stays asserted even when the next
    // poll observes the unmuted console.
    voice_join(NULL, "r6-rb-first-fail");
    voice_take_request(&request);
    sim_user_fail_mask = 1;
    voice_leave();
    voice_take_request(&request);
    sim_user_fail_mask = 0;
    r6_gap_checked = 0;
    r6_race_mode = 10;
    system_mute_before_hook = r6_before_hook;
    mute_retry_tick();
    assert(r6_race_mode == 0 && r6_gap_checked == 1 && !sim_readback_fail_once && !sim_get_fail_once);
    assert(sim_user_muted[0] == 0);
    system_mute_update(sim_user_muted[0]); // next successful poll sees unmuted console
    assert(!system_mute && mute && !mic_wanted);
    assert_mic_blocked_in_gap();
    sim_user_fail_mask = 0;
    voice_take_request(&request);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0);

    // R6-1 (uncertain readback on voice_set_flags(0) racing voice_set_flags(1)): same reconciliation.
    voice_join(NULL, "r6-rb-flags");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && system_mute && !mute && !mic_wanted);
    r6_gap_checked = 0;
    r6_race_mode = 12;
    system_mute_before_hook = r6_before_hook;
    assert(voice_set_flags(0, -1) == 0);
    assert(r6_race_mode == 0 && r6_gap_checked == 1 && !sim_readback_fail_once && !sim_get_fail_once);
    assert(sim_user_muted[0] == 1);
    system_mute_update(sim_user_muted[0]);
    assert(system_mute && !mute && !mic_wanted);
    voice_take_request(&request);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0);

    // R14-1 (async end + immediate rejoin): Discord ends A's call (setting V_IDLE) and foreground
    // B joins before voice_tick() runs. A must be queued and released instead of orphaned.
    voice_set_self("r14-self");
    sim_fg_user = 0x10000001;
    sim_user_muted[0] = sim_user_muted[1] = 0;
    sim_user_fail_mask = 0;
    voice_join(NULL, "r14-async-a");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0);
    cJSON *srv_move = cJSON_Parse("{\"token\":\"t\",\"endpoint\":null}");
    cJSON *vs_end = cJSON_Parse("{\"user_id\":\"r14-self\",\"channel_id\":null}");
    assert(srv_move && vs_end);
    voice_on_server(srv_move); // leave V_JOINING (V_CONNECTING) so server-side end sets V_IDLE
    voice_on_state(vs_end);    // Discord ends A's call without voice_leave() or voice_tick()
    char *js = voice_state_json();
    cJSON *st = cJSON_Parse(js);
    free(js);
    assert(st && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(st, "state")), "idle"));
    cJSON_Delete(st);
    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-async-b"); // B joins before voice_tick()
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1 && system_mute && !mute && !mic_wanted);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);

    // Same async end + immediate rejoin when A's release IPC fails first and succeeds on a tick.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "r14-async-a2");
    voice_take_request(&request);
    voice_on_server(srv_move);
    sim_user_fail_mask = 1; // immediate async-end release of A must fail too
    voice_on_state(vs_end);
    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-async-b2");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 1 && system_mute && !mute && !mic_wanted);
    sim_user_fail_mask = 0;
    mute_retry_tick();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 1);
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);
    cJSON_Delete(srv_move);
    cJSON_Delete(vs_end);

    // Regression: unrelated release retries for user A must never interrupt active speech for
    // explicitly unmuted user B (no mute_update, no dropped PCM, no SPEAKING stop/restart).
    int udp_fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, udp_fds) == 0);
    const uint8_t speech_key[32] = {0};
    enc_opus = vau_encoder_new();
    assert(enc_opus);
    int prev_agc = prefs_get("mic_agc");
    assert(prefs_set("mic_agc", 0) == 0);
    capture_fd = udp_fds[0];
    encoded_count = packet_count = 0;
    vau_attach(udp_fds[0], speech_key, 77, "self", 0);

    sim_fg_user = 0x10000001;
    sim_user_muted[0] = sim_user_muted[1] = 0;
    sim_user_fail_mask = 0;
    voice_join(NULL, "r14-speech-a");
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1);
    sim_user_fail_mask = 1; // A's release keeps failing
    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 1);

    sim_fg_user = 0x10000002;
    voice_join(NULL, "r14-speech-b");
    voice_take_request(&request);
    assert(voice_set_flags(0, -1) == 0); // explicitly unmute B
    voice_take_request(&request);
    assert(!mute && !system_mute && mic_wanted && sim_user_muted[0] == 1 && sim_user_muted[1] == 0);

    int16_t speech_frame[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++)
        speech_frame[i] = (int16_t)(i % 2 ? 2000 : -2000);
    onset_frame(2000);
    uint64_t speak_ticket = take_start();
    vau_speaking_sent(speak_ticket);
    assert(vad_on && audio_ok && !vau_speaking_pending() && packet_count == 1);
    uint16_t base_seq = sent_rtp[0].seq;
    uint32_t base_ts = sent_rtp[0].ts;

    // Repeated failing retries of A during continuous speech on B.
    for (int r = 1; r <= 3; r++) {
        mic_push((const uint8_t *)speech_frame, sizeof speech_frame);
        assert(mic_count == VAU_FRAME);
        mute_retry_tick(); // retries A (still failing)
        assert(sim_user_muted[0] == 1 && sim_user_muted[1] == 0);
        assert(mic_wanted && vad_on && audio_ok && mic_count == VAU_FRAME && !vau_speaking_pending());
        tx();
        assert(packet_count == 1 + r && vad_on && audio_ok && !vau_speaking_pending());
        assert(sent_rtp[r].seq == (uint16_t)(base_seq + r));
        assert(sent_rtp[r].ts == base_ts + (uint32_t)r * VAU_FRAME);
    }
    // Recovery of A's release on a tick also must not disturb B's ongoing speech.
    mic_push((const uint8_t *)speech_frame, sizeof speech_frame);
    assert(mic_count == VAU_FRAME);
    sim_user_fail_mask = 0;
    mute_retry_tick();
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);
    assert(mic_wanted && vad_on && audio_ok && mic_count == VAU_FRAME && !vau_speaking_pending());
    tx();
    assert(packet_count == 5 && sent_rtp[4].seq == (uint16_t)(base_seq + 4) &&
           sent_rtp[4].ts == base_ts + 4u * VAU_FRAME);

    voice_leave();
    voice_take_request(&request);
    assert(sim_user_muted[0] == 0 && sim_user_muted[1] == 0);
    vau_detach();
    opus_encoder_destroy(enc_opus);
    enc_opus = NULL;
    capture_fd = -1;
    encoded_count = packet_count = 0;
    assert(prefs_set("mic_agc", prev_agc) == 0);
    close(udp_fds[0]);
    close(udp_fds[1]);

    // finish(V_ERROR) releases directly, without a gateway tick or controller worker.
    sim_fg_user = 0x10000001;
    voice_join(NULL, "finish-error");
    assert(sim_user_muted[0] == 1);
    voice_mute_test_finish();
    voice_mute_test_drain();
    assert(!voice_wanted() && sim_user_muted[0] == 0);

    system_mute_fg_hook = NULL;
    system_mute_get_user_hook = NULL;
    system_mute_switch_user_hook = NULL;
    system_mute_update(0);
    voice_take_request(&request);

    system_mute_set_hook = NULL;
    voice_leave();
    voice_take_request(&request);
    attached = 0;
    relay_drop();
    close(fds[1]);
    input_fd = output_fd = -1;
}

// Real controller/audio threads. Gates suspend poll IPC and the drain's final
// unlock gap; all waits are bounded so a lost wakeup fails rather than hanging.
static pthread_mutex_t mute_gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mute_gate_changed = PTHREAD_COND_INITIALIZER;
static int poll_block, poll_entered, gap_block, gap_entered, leave_done;

static void mute_gate_wait(int *ready)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 3;
    pthread_mutex_lock(&mute_gate);
    while (!*ready)
        assert(pthread_cond_timedwait(&mute_gate_changed, &mute_gate, &until) == 0);
    pthread_mutex_unlock(&mute_gate);
}

static int gated_foreground(int32_t *user)
{
    pthread_mutex_lock(&mute_gate);
    if (poll_block) {
        poll_entered = 1;
        pthread_cond_broadcast(&mute_gate_changed);
        while (poll_block) pthread_cond_wait(&mute_gate_changed, &mute_gate);
    }
    pthread_mutex_unlock(&mute_gate);
    return sim_fg(user);
}

static void gated_mute_end(void)
{
    pthread_mutex_lock(&mute_gate);
    if (gap_block) {
        gap_entered = 1;
        pthread_cond_broadcast(&mute_gate_changed);
        while (gap_block) pthread_cond_wait(&mute_gate_changed, &mute_gate);
    }
    pthread_mutex_unlock(&mute_gate);
}

static void *end_call_thread(void *quitting)
{
    if (quitting == (void *)2) voice_leave_deferred();
    else if (quitting) voice_mute_shutdown();
    else voice_leave();
    pthread_mutex_lock(&mute_gate);
    leave_done = 1;
    pthread_cond_broadcast(&mute_gate_changed);
    pthread_mutex_unlock(&mute_gate);
    return NULL;
}

static void wait_console_mute(int wanted)
{
    for (int i = 0; i < 3000 && sim_user_muted[0] != wanted; ++i) usleep(1000);
    assert(sim_user_muted[0] == wanted);
}

#undef voice_join
#undef voice_set_flags
#undef voice_tick
static void threaded_mute(void)
{
    mute_clock_live = 1;
    sim_fg_user = 0x10000001;
    sim_user_muted[0] = sim_user_muted[1] = sim_user_fail_mask = 0;
    system_mute_fg_hook = sim_fg;
    system_mute_get_user_hook = sim_get_user;
    system_mute_switch_user_hook = sim_switch_user;
    voice_join(NULL, "threaded-poll");
    assert(sim_user_muted[0] == 0); // Caller queues intent even with sys_mu free.
    voice_mute_test_drain();
    assert(sim_user_muted[0] == 1);
    assert(voice_set_flags(0, -1) == 0 && sim_user_muted[0] == 1);
    voice_mute_test_drain();
    assert(sim_user_muted[0] == 0);
    assert(voice_set_flags(1, -1) == 0 && sim_user_muted[0] == 0);
    voice_mute_test_drain();
    assert(sim_user_muted[0] == 1);
    system_mute_fg_hook = gated_foreground;
    system_mute_end_hook = gated_mute_end;
    poll_block = 1;
    pump_mute = 0;
    voice_mute_start();
    mute_gate_wait(&poll_entered);

    // Poll IPC is stalled, yet engine_main still accepts/authenticates audio clients.
    assert(vau_start_error() == NULL);
    vau_init();
    assert(vau_start_error() != NULL && !*vau_start_error());
    int app = connect_role(VAU_PORT, 1);
    wait_flag(0, 1);
    alive(app);
    close(app);
    wait_flag(0, 0);
    pthread_t leaving;
    // Quit's call-end step must finish while poll IPC still owns sys_mu.
    // Replacing deferred leave with the old synchronous leave times out here.
    assert(pthread_create(&leaving, NULL, end_call_thread, (void *)2) == 0);
    mute_gate_wait(&leave_done);
    assert(pthread_join(leaving, NULL) == 0);
    assert(!voice_wanted() && sim_user_muted[0] == 1);
    voice_op4 request;
    assert(voice_take_request(&request) && !request.channel[0]);
    pthread_mutex_lock(&mute_gate);
    leave_done = 0;
    pthread_mutex_unlock(&mute_gate);
    assert(pthread_create(&leaving, NULL, end_call_thread, NULL) == 0);
    for (int i = 0; i < 3000 && voice_wanted(); ++i) usleep(1000);
    assert(!voice_wanted());
    pthread_mutex_lock(&mute_gate);
    assert(!leave_done); // synchronous leave waits for the polling holder
    poll_block = 0;
    pthread_cond_broadcast(&mute_gate_changed);
    pthread_mutex_unlock(&mute_gate);
    mute_gate_wait(&leave_done);
    assert(pthread_join(leaving, NULL) == 0 && sim_user_muted[0] == 0);

    // Force the final unlock gap, then queue a join which loses trylock.
    pthread_mutex_lock(&mute_gate);
    gap_block = 1;
    pthread_mutex_unlock(&mute_gate);
    mute_gate_wait(&gap_entered);
    voice_join(NULL, "threaded-gap");
    assert(sim_user_muted[0] == 0);
    pthread_mutex_lock(&mute_gate);
    gap_block = 0;
    pthread_cond_broadcast(&mute_gate_changed);
    pthread_mutex_unlock(&mute_gate);
    wait_console_mute(1); // controller drains queued join without voice_tick

    sim_user_fail_mask = 1;
    voice_leave();
    assert(sim_user_muted[0] == 1);
    sim_user_fail_mask = 0;
    wait_console_mute(0); // failed leave retries with no gateway/sign-in/ticks

    voice_join(NULL, "threaded-shutdown");
    wait_console_mute(1);
    sim_user_fail_mask = 1;
    int failures = sim_user_failures[0];
    pthread_mutex_lock(&mute_gate);
    leave_done = 0;
    pthread_mutex_unlock(&mute_gate);
    assert(pthread_create(&leaving, NULL, end_call_thread, (void *)1) == 0);
    for (int i = 0; i < 3000 && sim_user_failures[0] == failures; ++i) usleep(1000);
    assert(sim_user_failures[0] > failures);
    // Failed releases must survive the old three-second shutdown cutoff.
    usleep(3500000);
    pthread_mutex_lock(&mute_gate);
    assert(!leave_done); // quit barrier cannot return after failed release
    pthread_mutex_unlock(&mute_gate);
    sim_user_fail_mask = 0;
    mute_gate_wait(&leave_done);
    assert(pthread_join(leaving, NULL) == 0 && sim_user_muted[0] == 0);
    system_mute_fg_hook = NULL;
    system_mute_get_user_hook = NULL;
    system_mute_switch_user_hook = NULL;
    system_mute_end_hook = NULL;
}

#define voice_join test_voice_join
#define voice_set_flags test_voice_set_flags
#define voice_tick test_voice_tick
static void parked_controller_routes(void)
{
    refused_usb();
    assert(prefs_set("controller_audio", 1) == 0);
    int app = accept_pair(0);
    route_picks(0, 0);
    route_status(0, "app", 0, 0, "app", 0);
    assert(!vau_controller_wanted());
    assert(!vau_ext_acquire(VAU_EXT_REMOTE_PLAY));
    assert(!(ext_available & VAU_EXT_REMOTE_PLAY));
    (void)vau_ext_acquire(VAU_EXT_BT);
    route_picks(2, 2);
    route_status(1, "app", 0, 1, "app", 0); // Legacy choice 2 exactly matches choice 1.
    assert(!vau_controller_wanted());
    route_picks(0, 0);
    route_status(0, "bluetooth", 0, 0, "bluetooth", 0); // Saved opt-in cannot steal Automatic.
    vau_ext_release(VAU_EXT_BT);
    client_drop(); close(app);
    assert(prefs_set("controller_audio", 0) == 0);
}

// Publish intent explicitly; virtual service times below do not advance the host clock.
static void relay_test_call(unsigned call, int64_t start)
{
    vau_call_intent(call);
    if (call) relay_call_deadline = start + RELAY_GRACE_MS;
}

static void relay_call_notices(void)
{
    const int64_t start = now_ms();
    relay_test_call(0, start);route_picks(1, 1);
    int before = call_audio_notices;
    relay_test_call(1, start);
    relay_notice_tick(1, start, "running");
    relay_notice_tick(1, start + 9000, "running");
    assert(call_audio_notices == before);
    relay_notice_tick(1, start + 10000, "running");
    relay_notice_tick(1, start + 100000, "running");
    assert(call_audio_notices == before + 1);
    relay_test_call(2, start + 100002); // Direct replacement, no idle service poll.
    relay_notice_tick(2, start + 100002, "off");
    relay_notice_tick(2, start + 200000, "off");
    assert(call_audio_notices == before + 2);

    int app = accept_pair(0);(void)vau_ext_acquire(VAU_EXT_BT);
    for (const char **state = (const char *[]){"failed", "error", "off", NULL}; *state; ++state) {
        relay_test_call(0, start);route_picks(3, 3);
        relay_test_call(1, start);before = call_audio_notices;
        relay_notice_tick(1, start, *state);
        assert(call_audio_notices == before); // Neither direction uses the console.
        route_picks(3, 1); // An available console mic keeps its own warning.
        relay_notice_tick(1, start + 1000, *state);
        relay_notice_tick(1, start + 2000, *state);
        assert(call_audio_notices == before + 1);
    }
    relay_test_call(0, start);vau_ext_release(VAU_EXT_BT);route_picks(1, 1);
    // A relay seen earlier does not suppress fallback evaluation after it drops.
    int relay = accept_pair(2);relay_test_call(1, start);before = call_audio_notices;
    relay_notice_tick(1, start, "running");
    close(relay);relay_read();
    relay_notice_tick(1, relay_call_deadline, "running");
    assert(call_audio_notices == before + 1);
    relay_test_call(0, start);close(app);read_mic();route_picks(0, 0);
}

static void relay_output_fallbacks(void)
{
    const int64_t start = now_ms();
    relay_test_call(0, start);route_picks(1, 1);
    (void)vau_ext_acquire(VAU_EXT_BT);(void)vau_ext_acquire(VAU_EXT_USB);
    // Output's idle display stays explicit; input still falls back without a socket.
    route_status(1, "app", 0, 1, "usb_headset", 1);
    int before = call_audio_notices;
    relay_test_call(1, start);
    relay_notice_tick(1, start, "running");
    relay_notice_tick(1, start + 9000, "running");
    assert(call_audio_notices == before);
    route_status(1, "app", 0, 1, "usb_headset", 1);
    relay_notice_tick(1, start + 10000, "running");
    assert(call_audio_notices == before + 1 && strstr(last_call_audio_notice, "switched"));
    assert(prefs_get("speaker") == 1 && prefs_get("microphone") == 1);
    route_status(1, "usb_headset", 1, 1, "usb_headset", 1);
    vau_ext_app_speaker(VAU_EXT_USB, 1);
    route_status(1, "bluetooth", 1, 1, "usb_headset", 1); // Output-only change.
    vau_ext_release(VAU_EXT_USB);

    int relay = accept_pair(2);
    route_status(1, "app", 0, 1, "app", 0);
    assert(output_fd == relay_client.fd);
    close(relay);relay_read();
    // Relay died after the first notice: reselect BT after fresh grace, without another notice.
    relay_notice_tick(1, relay_call_deadline, "running");
    route_status(1, "bluetooth", 1, 1, "bluetooth", 1);
    assert(call_audio_notices == before + 1);

    relay_test_call(0, start + 92000);
    route_status(1, "app", 0, 1, "bluetooth", 1);
    before = call_audio_notices;
    relay_test_call(2, start + 93000);relay_notice_tick(2, start + 93000, "off");
    assert(call_audio_notices == before + 1 && strstr(last_call_audio_notice, "switched"));
    assert(prefs_get("speaker") == 1);
    route_status(1, "bluetooth", 1, 1, "bluetooth", 1);
    relay_test_call(0, start + 94000);vau_ext_release(VAU_EXT_BT);

    (void)vau_ext_acquire(VAU_EXT_USB);vau_ext_app_speaker(VAU_EXT_USB, 1);
    before = call_audio_notices;
    relay_test_call(3, start + 95000);relay_notice_tick(3, start + 95000, "off");
    assert(call_audio_notices == before + 1 && strstr(last_call_audio_notice, "Load it"));
    assert(prefs_get("speaker") == 1);
    route_status(1, "app", 0, 1, "usb_headset", 1);
    (void)vau_ext_acquire(VAU_EXT_BT);
    route_status(1, "bluetooth", 1, 1, "usb_headset", 1);
    relay_notice_tick(3, start + 97000, "off");
    assert(call_audio_notices == before + 1);
    relay_test_call(0, start + 98000);
    route_status(1, "app", 0, 1, "usb_headset", 1);

    route_picks(3, 3);before = call_audio_notices;
    relay_test_call(5, start + 98500);relay_notice_tick(5, start + 98500, "off");
    assert(!relay_output_fallback && call_audio_notices == before);
    route_picks(1, 3);route_status(1, "app", 0, 3, "bluetooth", 0);
    assert(!relay_output_fallback); // No inherited headset-only failure flag.
    relay_test_call(0, start + 98500);

    int app = accept_pair(0);route_picks(3, 1);before = call_audio_notices;
    relay_test_call(4, start + 99000);relay_notice_tick(4, start + 99000, "off");
    assert(call_audio_notices == before + 1 && strstr(last_call_audio_notice, "console mic"));
    assert(!relay_output_fallback); // Mic-only console route cannot arm output fallback.
    relay_test_call(0, start + 100000);close(app);read_mic();
    vau_ext_release(VAU_EXT_BT);vau_ext_release(VAU_EXT_USB);route_picks(0, 0);
    console_mic = (mic_owner){0};
}

static void relay_reconnect_grace(void)
{
    assert(!fake_level_clock);fake_level_clock = 1;
    (void)vau_ext_acquire(VAU_EXT_BT);route_picks(1, 3);
    const char *states[] = {"starting", "reloading", "running", "stopped", "outdated"};
    for (unsigned i = 0; i < 5; ++i) {
        fake_level_ms = 1000000 + i * 1000000;
        relay_test_call(10 + i, fake_level_ms);
        int relay = accept_pair(2);
        int before = call_audio_notices;
        relay_notice_tick(10 + i, fake_level_ms, states[i]);
        assert(call_audio_notices == before && !relay_output_fallback);
        fake_level_ms += 200000;
        close(relay);relay_read();
        int64_t deadline = relay_call_deadline;
        assert(deadline == fake_level_ms + 10000);
        relay_notice_tick(10 + i, fake_level_ms, states[i]);
        if (i < 2) {
            // Loading rearms grace, including the last tick before running.
            fake_level_ms += 90000;
            relay_notice_tick(10 + i, fake_level_ms, states[i]);
            deadline = fake_level_ms + RELAY_GRACE_MS;
            assert(relay_call_deadline == deadline);
            relay_notice_tick(10 + i, fake_level_ms, "running");
        }
        const char *state = i < 2 ? "running" : states[i];
        relay_notice_tick(10 + i, deadline - 500, state);
        assert(!relay_output_fallback && call_audio_notices == before);
        // Ordinary states keep the one-second check throttle across the deadline.
        relay_notice_tick(10 + i, deadline, state);
        assert(!relay_output_fallback && call_audio_notices == before);
        relay_notice_tick(10 + i, deadline + 500, state);
        assert(relay_output_fallback && call_audio_notices == before + 1);
        route_status(1, "bluetooth", 1, 3, "bluetooth", 0);
        relay_test_call(0, fake_level_ms);
    }
    const char *terminal[] = {"failed", "error", "off"};
    for (unsigned i = 0; i < 3; ++i) {
        fake_level_ms = 7000000 + i * 1000000;
        relay_test_call(20 + i, fake_level_ms);
        int relay = accept_pair(2);
        int before = call_audio_notices;
        relay_notice_tick(20 + i, fake_level_ms, terminal[i]);
        assert(call_audio_notices == before && !relay_output_fallback);
        route_status(1, "app", 0, 3, "bluetooth", 0);
        fake_level_ms += 200000;
        close(relay);relay_read();
        relay_notice_tick(20 + i, fake_level_ms, "running");
        assert(!relay_output_fallback && call_audio_notices == before);
        // Terminal states bypass fresh grace and the ordinary check throttle.
        relay_notice_tick(20 + i, fake_level_ms, terminal[i]);
        assert(relay_output_fallback && call_audio_notices == before + 1);
        relay_test_call(0, fake_level_ms);
    }
    vau_ext_release(VAU_EXT_BT);route_picks(0, 0);fake_level_clock = 0;
}

static void relay_call_lifecycle(void)
{
    // Real voice_join owns console mute obligations too. Keep a working user
    // model installed until they are released; otherwise default user 0 leaks
    // failed-release retries into threaded_mute's two-user model and shutdown.
    int (*saved_fg)(int32_t *) = system_mute_fg_hook;
    int (*saved_get)(int32_t, int *) = system_mute_get_user_hook;
    int (*saved_switch)(int32_t, int) = system_mute_switch_user_hook;
    int32_t saved_user = sim_fg_user;
    assert(!voice_wanted() && !sim_user_muted[0] && !sim_user_fail_mask);
    sim_fg_user = 0x10000001;
    system_mute_fg_hook = sim_fg;
    system_mute_get_user_hook = sim_get_user;
    system_mute_switch_user_hook = sim_switch_user;
    int switches = sim_user_switches[0];
    (void)vau_ext_acquire(VAU_EXT_BT);route_picks(1, 3);
    voice_join(NULL, "fallback-first");
    assert(sim_user_muted[0] && sim_user_switches[0] == switches + 1);
    unsigned first = voice_call_id();assert(first && relay_call_active == first);
    relay_notice_tick(first, now_ms(), "off");
    assert(relay_output_fallback && speaker_fallback && output_owner == VAU_EXT_BT);
    int before = call_audio_notices;
    int64_t deadline = relay_call_deadline;
    // Transport churn within this call must not clear fallback or its notice budget.
    vau_detach();assert(relay_call_active == first && relay_output_fallback);
    const uint8_t transport_key[32] = {0};
    vau_attach(-1, transport_key, 42, "self", 0);
    assert(relay_call_active == first && relay_output_fallback && relay_call_deadline == deadline);
    vau_detach();

    voice_leave_deferred(); // No service poll between leave and join.
    assert(!relay_call_active && !relay_output_fallback);
    route_status(1, "app", 0, 3, "bluetooth", 0);
    relay_notice_tick(first, now_ms() + 100000, "off"); // Old sample after leave.
    assert(call_audio_notices == before && !relay_output_fallback);
    voice_join(NULL, "fallback-second");
    unsigned second = voice_call_id();assert(second && second != first);
    assert(relay_call_active == second && !relay_output_fallback && !relay_call_notified);
    relay_notice_tick(first, now_ms() + 100000, "off"); // Old sample after rejoin.
    relay_notice_tick(second, now_ms(), "running");
    assert(call_audio_notices == before && !relay_output_fallback);
    route_status(1, "app", 0, 3, "bluetooth", 0);

    relay_notice_tick(second, relay_call_deadline, "running");
    assert(relay_output_fallback && call_audio_notices == before + 1);
    voice_join(NULL, "fallback-replacement"); // Replacement without leave also clears it.
    unsigned replacement = voice_call_id();assert(replacement != second);
    assert(relay_call_active == replacement && !relay_output_fallback);
    before = call_audio_notices;
    relay_notice_tick(second, now_ms() + 200000, "off");
    assert(call_audio_notices == before && !relay_output_fallback);
    relay_notice_tick(replacement, now_ms(), "off");assert(relay_output_fallback);
    voice_set_self("r14-self");
    cJSON *moved = cJSON_Parse("{\"user_id\":\"r14-self\",\"channel_id\":\"fallback-moved\",\"session_id\":\"move-session\"}");
    assert(moved);voice_on_state(moved);cJSON_Delete(moved);
    unsigned moved_call = voice_call_id();
    assert(moved_call != replacement && relay_call_active == moved_call && !relay_output_fallback);
    before = call_audio_notices;
    relay_notice_tick(replacement, now_ms() + 200000, "off");
    assert(call_audio_notices == before && !relay_output_fallback);
    relay_notice_tick(moved_call, now_ms(), "off");assert(relay_output_fallback);
    voice_account_reset();assert(!relay_call_active && !relay_output_fallback);
    before = call_audio_notices;
    relay_notice_tick(replacement, now_ms() + 200000, "off");
    assert(call_audio_notices == before && !relay_output_fallback);
    voice_join("guild", "thread-fail");
    cJSON *joining = cJSON_Parse("{\"user_id\":\"r14-self\",\"guild_id\":\"guild\",\"channel_id\":\"thread-fail\",\"session_id\":\"fail-session\"}");
    assert(joining);voice_on_state(joining);cJSON_Delete(joining);
    unsigned failed_call = voice_call_id();assert(failed_call && relay_call_active == failed_call);
    fail_voice_thread_create = 1;int failures = voice_thread_create_failures;
    cJSON *server = cJSON_Parse("{\"token\":\"test\",\"endpoint\":\"never-connect.invalid\"}");
    assert(server);voice_on_server(server);cJSON_Delete(server);
    fail_voice_thread_create = 0;
    assert(voice_thread_create_failures == failures + 1);
    assert(!voice_wanted() && !relay_call_active && !relay_output_fallback);
    char *json = voice_state_json();cJSON *state = cJSON_Parse(json);free(json);
    assert(state && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(state, "state")), "error"));
    cJSON_Delete(state);
    // A late state event may fill desired IDs while V_ERROR stays terminal.
    cJSON *late = cJSON_Parse("{\"user_id\":\"r14-self\",\"channel_id\":\"late-channel\",\"session_id\":\"late-session\"}");
    assert(late);voice_on_state(late);cJSON_Delete(late);
    assert(voice_call_id() && !relay_call_active);
    json = voice_state_json();state = cJSON_Parse(json);free(json);
    assert(state && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(state, "state")), "error"));
    cJSON_Delete(state);before = call_audio_notices;
    relay_notice_tick(failed_call, now_ms() + 200000, "off");
    assert(!relay_output_fallback && call_audio_notices == before);
    // Keep the no-poll deferred-leave cases above, but finish this fixture with
    // a confirmed release before restoring its console hooks or changing users.
    voice_leave();
    assert(!voice_wanted() && !sim_user_muted[0] && sim_user_switches[0] == switches + 2);
    system_mute_fg_hook = saved_fg;
    system_mute_get_user_hook = saved_get;
    system_mute_switch_user_hook = saved_switch;
    sim_fg_user = saved_user;
    vau_ext_release(VAU_EXT_BT);route_picks(0, 0);
    voice_op4 request;(void)voice_take_request(&request);
}

static void person_playback(void)
{
    assert(vau_ext_acquire(VAU_EXT_BT));
    int16_t pcm[2 * VAU_FRAME];
    for (int i = 0; i < 2 * VAU_FRAME; i++)
        pcm[i] = i % 2 ? 1000 : -1000;
    assert(voice_people_set("11", 200, 1, NULL) == 0);
    assert(voice_people_set("22", 50, 0, NULL) == 0);
    for (int i = 0; i < 2; i++) {
        peers[i].used = 1;
        strcpy(peers[i].user, i ? "22" : "11");
        hear(&peers[i], pcm);
        hear(&peers[i], pcm);
    }
    play();
    assert(ext_out.count == VAU_FRAME && ext_out.rx[0][0] == -500 && ext_out.rx[0][1] == 500);
    assert(voice_people_set("22", -1, 1, NULL) == 0);
    voice_limiter.gain = 0.5f;
    play();
    assert(!peers[0].jitter->have && !peers[1].jitter->have);
    assert(ext_out.count == 2 * VAU_FRAME && voice_limiter.gain > 0.5f);
    for (int i = VAU_FRAME; i < 2 * VAU_FRAME; i++)
        assert(!ext_out.rx[i][0] && !ext_out.rx[i][1]);
    voice_limiter.gain = 0;
    peers_clear();
    vau_ext_release(VAU_EXT_BT);
    assert(voice_people_set("11", 100, 0, NULL) == 0);
    assert(voice_people_set("22", 100, 0, NULL) == 0);
}

// Wave 3: real engine paths, with no running engine thread or device access.
static void wave3_audio_lifetime(void)
{
    console_mic = (mic_owner){0};
    route_picks(1, 1);
    (void)vau_ext_acquire(VAU_EXT_BT);
    route_status(1, "app", 0, 1, "bluetooth", 1); // R6-3: input availability is unchanged.
    vau_ext_release(VAU_EXT_BT);
    int fds[2];assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    peer_receive_timeout(fds[1]);
    relay_client.fd = fds[0];external_select();
    attached = 1;mute = 1;deaf = 0;
    int16_t pcm[2 * VAU_FRAME];memset(pcm, 0x11, sizeof pcm);
    peers[0].used = 1;hear(&peers[0], pcm);
    play();
    uint8_t wire[4 + sizeof pcm];
    assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_WAITALL) == sizeof wire && wire[0] == 'P');
    for (int gap = 0; gap < 20; ++gap) {
        play(); // R17-1: every 20 ms gap sends exactly one silent frame.
        assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_DONTWAIT) == sizeof wire);
        assert(wire[0] == 'P');
        for (size_t i = 4; i < sizeof wire; ++i) assert(wire[i] == 0);
    }
    hear(&peers[0], pcm);play();
    assert(test_recv_deadline(fds[1], wire, sizeof wire, MSG_WAITALL) == sizeof wire);
    assert(wire[4] || wire[5]); // Next onset has no new priming gate in the core.
    const uint8_t telemetry[12] = {1,0,0,0,2,0,0,0,3,0,0,0};
    assert(relay_frame(NULL, 'T', 0, telemetry, 12));
    assert(!relay_frame(NULL, 'T', 0, telemetry, 11));
    // R6-4: deafen clears queued output and peer PCM without losing SSRC mapping.
    partial_fd = fds[0];partial_left = 0;
    out_push(pcm);out_flush();out_push(pcm);
    peers[0].ssrc = 42;hear(&peers[0], pcm);
    ext_out.count = 10;
    vau_set_flags(1, 1);
    assert(!out_len && !ext_out.count && !peers[0].jitter->have);
    assert(peers[0].used && peers[0].ssrc == 42);
    assert(relay_tx_len == 16 && relay_tx[0] == 'C' && !(relay_tx[1] & 1));
    vau_set_flags(1, 0);
    const uint8_t key_bytes[32] = {};
    ext_mic_count = 5;ext_mic_head = 7;
    vau_attach(-1, key_bytes, 42, "self", 0); // R6-15: same-route attach drops old external PCM.
    assert(!ext_mic_count && !ext_mic_head);
    out_push(pcm);ext_out.count = 10;
    vau_detach();assert(!out_len && !ext_out.count);
    partial_fd = -1;close(fds[1]);relay_drop();
    console_mic = (mic_owner){0};route_picks(0, 0);
}

static void socket_fcntl_fallback(void)
{
    fail_socket_fcntl = 1;
    listen_fd = listen_loopback(0);
    assert(listen_fd >= 0);
    accept_client(); // Readiness poll prevents blocking accept on an empty listener.
    struct sockaddr_in address; socklen_t size = sizeof address;
    assert(getsockname(listen_fd, (struct sockaddr *)&address, &size) == 0);
    int peer = socket(AF_INET, SOCK_STREAM, 0); assert(peer >= 0);
    assert(connect(peer, (struct sockaddr *)&address, sizeof address) == 0);
    accept_client();
    assert(pending_slots[0].fd >= 0);
    uint8_t hello[66]; memset(hello, '0', sizeof hello);
    hello[0] = '#'; hello[1] = VOICE_RELAY_VERSION;
    assert(send(peer, hello, 1, 0) == 1); check_pending();
    assert(pending_slots[0].len == 1 && audio_clients.app.fd < 0);
    assert(send(peer, hello + 1, 64, 0) == 64); check_pending();
    assert(pending_slots[0].len == 65 && audio_clients.app.fd < 0);
    assert(send(peer, hello + 65, 1, 0) == 1); check_pending();
    assert(pending_slots[0].fd < 0 && audio_clients.app.fd >= 0);
    client_drop(); close(peer); close(listen_fd); listen_fd = -1;
    fail_socket_fcntl = 0;
}

static void producer_versions(void)
{
    for (int role = 0; role <= 2; role += 2) {
        for (int legacy = 0; legacy < 3; ++legacy) {
            int fds[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
            uint8_t hello[66]; memset(hello, '0', sizeof hello);
            size_t n = legacy == 0 ? 64 : legacy == 1 ? 65 : 66;
            if (legacy) hello[0] = '@';
            if (legacy == 2) hello[1] = VOICE_RELAY_VERSION - 1;
            audio_pending p = {.fd=fds[0], .role=role, .at=now_ms()};
            assert(send(fds[1], hello, n, 0) == (ssize_t)n);
            check_pending_one(&p);
            if (p.fd >= 0) { p.at = now_ms() - 2001; check_pending_one(&p); }
            assert(p.fd < 0 && audio_clients.app.fd < 0 && relay_client.fd < 0);
            close(fds[1]);
        }
    }
    // A v2 app/overlay arriving mid-call cannot replace v3's socket, revoke its
    // grant, or change either route before its incompatible hello is rejected.
    attached = 1; mute = deaf = system_mute = 0; route_picks(0, 0);
    const int app = accept_pair(3);
    app_controls();
    const int app_fd = audio_clients.app.fd, input = input_fd, output = output_fd;
    const mic_owner owner = console_mic;
    for (int role = 0; role <= 2; role += 2) {
        int fds[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
        uint8_t hello[66]; memset(hello, '0', sizeof hello);
        hello[0] = '@'; hello[1] = 2;
        audio_pending p = {.fd=fds[0], .role=role, .at=now_ms()};
        assert(send(fds[1], hello, sizeof hello, 0) == sizeof hello);
        check_pending_one(&p);
        assert(p.fd < 0 && audio_clients.app.fd == app_fd && relay_client.fd < 0);
        assert(input_fd == input && output_fd == output);
        assert(!memcmp(&owner, &console_mic, sizeof owner));
        close(fds[1]);
    }
    close(app); read_mic(); attached = 0; external_select();
}

static void wave3_admission(void)
{
    int stalled[2], relay[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, stalled) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, relay) == 0);
    pending_slots[0] = (audio_pending){.fd=stalled[0], .at=now_ms()};
    pending_slots[2] = (audio_pending){.fd=relay[0], .role=2, .at=now_ms()};
    char key_bytes[CORE_KEY_LEN + 2];memset(key_bytes, '0', sizeof key_bytes);
    key_bytes[0] = '@';key_bytes[1] = VOICE_RELAY_VERSION;
    assert(send(relay[1], key_bytes, sizeof key_bytes, 0) == sizeof key_bytes);
    check_pending();
    assert(pending_slots[0].fd == stalled[0] && relay_client.fd == relay[0]);
    // Absolute deadline applies even if a complete key arrives after expiry.
    pending_slots[0].at = now_ms() - 2001;
    assert(send(stalled[1], key_bytes, sizeof key_bytes, 0) == sizeof key_bytes);
    check_pending();assert(pending_slots[0].fd == -1 && audio_clients.app.fd == -1);
    close(stalled[1]);close(relay[1]);relay_drop();console_mic = (mic_owner){0};
}

// Normal app exit during relay takeover must not strand the revoke barrier.
static void app_exit_handoff(void)
{
    attached = 1;mute = deaf = system_mute = 0;route_picks(1, 1);
    int app = accept_pair(3);app_controls();
    assert(mic_owner_granted(&console_mic, MIC_APP));
    int relay = accept_pair(2);
    assert(console_mic.waiting == MIC_APP && !mic_owner_granted(&console_mic, MIC_RELAY));
    close(app);read_mic();relay_controls();
    assert(!console_mic.waiting && mic_owner_granted(&console_mic, MIC_RELAY));
    assert(relay_control & 2);
    close(relay);relay_read();attached = 0;route_picks(0, 0);
}

// The app on screen gets silence in pauses too: its buffer would run dry and start 60 ms late.
static void app_pause_clock(void)
{
    attached = 1;mute = 1;deaf = system_mute = 0;route_picks(1, 1);
    int app = accept_pair(3);app_controls();
    uint8_t wire[4 + OUT_FRAME_BYTES];
    while (recv(app, wire, sizeof wire, MSG_DONTWAIT) > 0) {}
    for (int gap = 0; gap < 5; ++gap) {
        play();
        assert(test_recv_deadline(app, wire, sizeof wire, MSG_WAITALL) == sizeof wire && wire[0] == 'P');
        for (size_t i = 4; i < sizeof wire; ++i) assert(wire[i] == 0);
    }
    close(app);read_mic();attached = 0;route_picks(0, 0);
}

// Authenticated RTP through the real receive path; no elapsed wall time or engine thread.
static void missing_key_packet(int fd, uint32_t ssrc)
{
    uint8_t packet[VAU_MAX_PKT];
    const uint8_t audio[] = {0x12, 0x34};
    size_t n = vau_build_packet(NULL, key, ssrc, 1, 1, ++counter, audio, sizeof audio, packet, sizeof packet);
    assert(n && send(fd, packet, n, 0) == (ssize_t)n);
    pthread_mutex_lock(&mu);
    rx();
    pthread_mutex_unlock(&mu);
}

// As Discord seals RTCP: the first 8 bytes stay clear.
static size_t rtcp_seal(const uint8_t k[32], uint8_t number, const uint8_t *report, size_t n, uint8_t *out)
{
    const uint8_t nonce[12] = {0, 0, 0, number};
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    memcpy(out, report, 8);
    assert(mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, k, 256) == 0 &&
           mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n - 8, nonce, sizeof nonce, report, 8, report + 8,
                                     out + 8, 16, out + n) == 0);
    mbedtls_gcm_free(&g);
    memcpy(out + n + 16, nonce, 4);
    return n + 20;
}

// The network counters, by hand: each step is one packet through the real receive path.
static void network_counters(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    const uint8_t transport_key[32] = {5};
    uint8_t packet[VAU_MAX_PKT], opus[VAU_MAX_PKT];
    const uint8_t silence[3] = {0xf8, 0xff, 0xfe};
    int16_t tone[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++)
        tone[i] = i / 48 % 2 ? 4000 : -4000;
    OpusEncoder *e = vau_encoder_new();
    assert(e);
    const int n = opus_encode(e, tone, VAU_FRAME, opus, sizeof opus);
    opus_encoder_destroy(e);
    assert(n > 0);
    fake_level_clock = 1;
    fake_level_ms = 50000;
    vau_attach(fds[0], transport_key, 42, "self", 0);
    vau_set_flags(1, 0);
    vau_map_ssrc(99, "123");
    memset(&st_net, 0, sizeof st_net);
    const unsigned strangers = st_nopeer;
    #define ARRIVES(number, stamp, data, len) do { \
        size_t size = vau_build_packet(NULL, key, 99, (uint16_t)(number), (stamp) * VAU_FRAME, ++counter, data, \
                                       (size_t)(len), packet, sizeof packet); \
        assert(size && send(fds[1], packet, size, 0) == (ssize_t)size); \
        rx(); } while (0)
    pthread_mutex_lock(&mu);
    ARRIVES(65534, 10u, opus, n);
    ARRIVES(65535, 11u, opus, n);
    ARRIVES(1, 13u, opus, n); // 0 is missing, across the wrap
    ARRIVES(1, 13u, opus, n);
    assert(st_net.voices.queue_max == 4 && st_net.voices.twice == 1);
    for (int i = 0; i < 12; i++) play(); // four packets, 100 ms of invented sound, silence
    assert(st_net.voices.lost == 1 && st_net.voices.repaired + st_net.voices.concealed == 6 && !st_net.voices.holes);
    ARRIVES(0, 12u, opus, n);
    assert(st_net.voices.late == 1);
    ARRIVES(2, 14u, opus, n);
    assert(st_net.voices.holes == 1); // the word goes on: that was a hole
    ARRIVES(3, 15u, silence, 3);
    for (int i = 0; i < 12; i++) play();
    ARRIVES(4, 20u, opus, n);
    assert(st_net.voices.holes == 1 && st_net.voices.repaired + st_net.voices.concealed == 6); // a pause is no hole
    ARRIVES(5000, 9u, opus, n); // the friend's app started again
    assert(st_net.voices.lost == 1 && st_net.voices.late == 1 && peers[0].jitter->waiting == 1);
    // The first one comes back with another ssrc (a rejoin): nothing old is played, nothing is lost.
    pthread_mutex_unlock(&mu);
    vau_map_ssrc(100, "123");
    pthread_mutex_lock(&mu);
    assert(!peers[0].jitter->waiting && !peers[0].jitter->started);
    ARRIVES(5001, 10u, opus, n); // the old ssrc belongs to nobody now
    assert(!peers[0].jitter->waiting);
    // A receiver report about our voice: 25 of 256 lost, jitter 480 samples.
    uint8_t report[32] = {0x81, 201, 0, 7, 0, 0, 0, 1, 0, 0, 0, 42, 25};
    report[22] = 480 >> 8, report[23] = 480 & 0xff;
    size_t size = rtcp_seal(transport_key, 77, report, sizeof report, packet);
    assert(send(fds[1], packet, size, 0) == (ssize_t)size);
    rx();
    assert(st_net.ours.reports == 1 && st_net.ours.max_fraction == 25 && st_net.ours.max_jitter == 480);
    packet[size - 5] ^= 1;
    assert(send(fds[1], packet, size, 0) == (ssize_t)size);
    rx();
    assert(st_net.ours.reports == 1 && st_net.reports_bad == 1 && st_nopeer == strangers + 1);
    pthread_mutex_unlock(&mu);
    #undef ARRIVES
    vau_forget_user("123");
    assert(!peers[0].used && !peers[0].jitter && !peers[0].dec);
    vau_detach();
    close(fds[0]);
    close(fds[1]);
    fake_level_clock = 0;
}

// One tick of the mix as the app hears it: the mean square of a sample.
static double heard_by_app(int app)
{
    uint8_t wire[4 + OUT_FRAME_BYTES];
    double sum = 0;
    pthread_mutex_lock(&mu);
    play();
    pthread_mutex_unlock(&mu);
    assert(test_recv_deadline(app, wire, sizeof wire, MSG_WAITALL) == sizeof wire && wire[0] == 'P');
    for (size_t i = 4; i < sizeof wire; i += 2) {
        const double v = (int16_t)(wire[i] | wire[i + 1] << 8);
        sum += v * v;
    }
    return sum / (OUT_FRAME_BYTES / 2);
}

// The watched stream's sound waits for its picture. Frame i is i all through, or a piece of one long tone.
static int late_frame(int i, int tone, int16_t *f)
{
    for (int k = 0; k < VAU_FRAME; k++)
        f[2 * k] = f[2 * k + 1] = tone ? (int16_t)(8000 * sin((i * (double)VAU_FRAME + k) * 6.283185307 * 443 / 48000)) : (int16_t)(100 + i);
    return show_late(f, 1);
}

static void stream_sound_waits(void)
{
    int16_t f[2 * VAU_FRAME];
    int i;
    for (int steps = 0; steps <= 40; steps += 8) { // nothing held, 8, 16, 24 and more than there may be
        const int most = steps > VAU_SHOW_STEPS ? VAU_SHOW_STEPS : steps;
        vau_show_begin(5);
        for (i = 0; i < 20; i++)
            assert(!late_frame(i, 0, f)); // the app has not said yet
        vau_show_delay(steps);
        for (; i < 20 + VAU_SHOW_STEPS; i++)
            assert(late_frame(i, 0, f) ? f[0] == 100 + i - most && f[2 * VAU_FRAME - 1] == f[0] : i < most);
        for (; i < 300; i++)
            assert(late_frame(i, 0, f) && f[0] == 100 + i - most);
    }
    vau_show_begin(5); // never told: heard after 2 s, without waiting
    for (i = 0; i < 99; i++)
        assert(!late_frame(i, 0, f));
    assert(late_frame(i, 0, f) && f[0] == 199);

    // Changes while it sounds: slowly, no click, and right in the end.
    vau_show_begin(5);
    vau_show_delay(8);
    int before = 0, steepest = 0, heard = 0;
    for (i = 0; i < 1400; i++) {
        if (i == 100 || i == 800) vau_show_delay(i == 100 ? 20 : 0);
        if (!late_frame(i, 1, f))
            continue;
        for (int k = 0; k < VAU_FRAME; k++, before = f[2 * k - 2])
            if ((heard || k) && abs(f[2 * k] - before) > steepest)
                steepest = abs(f[2 * k] - before);
        heard++;
        if (i == 112) assert(show_wait.n == 9);
        if (i == 799) assert(show_wait.n == 20);
    }
    assert(heard == 1392 && show_wait.n == 0 && steepest > 400 && steepest < 500); // the tone itself: 464

    // Pauses keep their length; a new line or deafening forgets what waits, not how long; the end forgets both.
    vau_show_begin(5);
    vau_show_delay(3);
    for (i = 0; i < 10; i++) {
        memset(f, 1, sizeof f);
        assert(show_late(f, i != 5) == (i >= 3 && i != 8));
    }
    vau_call_intent(0);
    vau_call_intent(5);
    assert(!show_wait.n && show_wait.steps == 3);
    vau_show_end();
    vau_show_delay(9);
    vau_show_begin(5);
    assert(!show_wait.told && !show_wait.steps);
    vau_show_end();
}

// The watched stream's sound: in the mix at its own volume, silent when deafened, when it is over and without a call.
static void stream_sound(void)
{
    attached = 1; mute = 1; deaf = system_mute = 0; route_picks(1, 1);
    int app = accept_pair(3); app_controls();
    uint8_t wire[4 + OUT_FRAME_BYTES], packet[VAU_MAX_PKT];
    while (recv(app, wire, sizeof wire, MSG_DONTWAIT) > 0) {}
    OpusEncoder *e = vau_encoder_new();
    assert(e);
    int16_t tone[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++)
        tone[i] = (int16_t)(8000 * sin(i * 6.283185307 * 20 / VAU_FRAME)); // 1 kHz, mean square 32 million
    #define SHOWN(number) ({ vau_rtp_header(packet, (uint16_t)(number), (uint32_t)(number) * VAU_FRAME, 7); \
        const int n = opus_encode(e, tone, VAU_FRAME, packet + 12, (int)sizeof packet - 12); assert(n > 0); \
        vau_show_packet(NULL, packet, 12 + (size_t)n); })
    double last = 0;
    vau_call_intent(5);
    assert(!SHOWN(65519)); // nothing is watched
    stream_sound_waits();
    vau_show_begin(5);
    vau_show_delay(0);
    for (int i = 0; i < 40; i++) {
        assert(SHOWN(65520 + i) == 1); // across the wrap of the numbers
        last = heard_by_app(app);
    }
    assert(last > 32e6 * 0.36 * 0.8 && last < 32e6 * 0.36 * 1.2);
    packet[1] = 101;
    assert(!vau_show_packet(NULL, packet, 60) && !vau_show_packet(NULL, packet, 5)); // not sound, too short
    vau_set_flags(1, 1);
    while (recv(app, wire, sizeof wire, MSG_DONTWAIT) > 0) {}
    assert(!SHOWN(65560) && heard_by_app(app) == 0);
    vau_set_flags(1, 0);
    while (recv(app, wire, sizeof wire, MSG_DONTWAIT) > 0) {}
    for (int i = 0; i < 10; i++) {
        assert(SHOWN(65561 + i));
        last = heard_by_app(app);
    }
    assert(last > 32e6 * 0.36 * 0.8);
    vau_call_intent(6); // another call: neither what waits nor what still arrives is heard there
    assert(!show.jitter && !SHOWN(65571));
    vau_call_intent(0);
    vau_call_intent(5); // the line of the same call was lost and is back
    assert(SHOWN(65572) && show.jitter);
    vau_show_end();
    assert(!show.jitter && !show.dec && !SHOWN(65573));
    for (int i = 0; i < 5; i++) last = heard_by_app(app);
    assert(last < 100);
    vau_show_begin(5);
    attached = 0;
    assert(!SHOWN(65574) && !show.jitter);
    vau_show_end();
    vau_call_intent(0);
    #undef SHOWN
    opus_encoder_destroy(e);
    close(app); read_mic(); route_picks(0, 0);
}

// A packet carries a copy of the one before: never from another call or key group.
static void no_copy_across_calls(void)
{
    const uint8_t transport_key[32] = {5};
    int16_t tone[VAU_FRAME];
    uint8_t opus[VAU_MAX_PKT];
    OpusEncoder *saved = enc_opus;
    enc_opus = vau_encoder_new();
    assert(enc_opus);
    for (int way = 0; way < 3; way++) {
        vau_attach(-1, transport_key, 42, "self", 0);
        dave_dirty = 0;
        for (int f = 0; f < 12; f++) {
            for (int i = 0; i < VAU_FRAME; i++)
                tone[i] = (int16_t)(8000 * sin(2 * M_PI * 200 * (f * VAU_FRAME + i) / 48000));
            const int n = opus_encode(enc_opus, tone, VAU_FRAME, opus, sizeof opus);
            assert(n > 0 && (f < 5 || opus_packet_has_lbrr(opus, n) == 1));
        }
        if (way == 0) {
            vau_detach();
        } else if (way == 1) {
            vau_attach(-1, transport_key, 43, "self", 0);
        } else {
            pthread_mutex_lock(&mu);
            refresh_keys(); // somebody joined or left
            pthread_mutex_unlock(&mu);
        }
        const int n = opus_encode(enc_opus, tone, VAU_FRAME, opus, sizeof opus);
        assert(n > 0 && opus_packet_has_lbrr(opus, n) == 0);
    }
    vau_detach();
    opus_encoder_destroy(enc_opus);
    enc_opus = saved;
}

static void missing_key_recovery(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    uint8_t transport_key[32] = {0};
    char user[VAU_ID];
    uint32_t ssrc;
    fake_level_clock = key_test = 1;
    fake_level_ms = 10000;
    for (int mapped = 0; mapped <= 1; mapped++) {
        key_available = 0;
        vau_attach(fds[0], transport_key, 42, "self", 1);
        vau_set_flags(1, 0);
        vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 1);
        vau_expect_user("123");
        if (mapped) vau_map_ssrc(99, "123");
        // Even continuous packets during the group grace period cannot request recovery.
        for (int i = 0; i < KEY_GRACE_MS / 20; i++) {
            missing_key_packet(fds[1], 99);
            assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
            fake_level_ms += 20;
        }
        // One miss followed by a gap is not sustained traffic.
        missing_key_packet(fds[1], 99);
        fake_level_ms += KEY_MISSING_MS + 1;
        missing_key_packet(fds[1], 99);
        assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
        // A key arriving after the flag was set cancels the queued request.
        for (int i = 0; i < 60; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], 99);
        }
        assert(key_recovery_peer >= 0);
        key_available = 1;
        assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
        assert(peers[0].keyed && !key_recoveries && !peers[0].missing_packets);

        // A new epoch has no key: sustained traffic requests three spaced re-adds, then stops.
        key_available = 0;
        vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 2);
        pthread_mutex_lock(&mu);
        refresh_keys();
        pthread_mutex_unlock(&mu);
        int attempts = 0;
        for (int i = 0; i < 900; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], mapped ? 99 : (i & 1 ? 100 : 99));
            if (vau_take_key_recovery(dave_epoch, user, &ssrc)) {
                assert(!strcmp(user, "123") && (ssrc == 99 || ssrc == 100));
                attempts++;
            }
        }
        assert(attempts == 3 && key_recoveries == 3);
        // Repeated publication of the same epoch must not renew the budget.
        vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 2);
        assert(key_recoveries == 3);
        // A re-add makes a new epoch: the budget is per call, so a key that never comes
        // cannot re-add us forever.
        vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 3);
        assert(key_recoveries == 3 && key_recovery_peer < 0);
        for (int i = 0; i < 220; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], 99);
        }
        assert(key_recovery_peer < 0 && !vau_take_key_recovery(dave_epoch, user, &ssrc));
        key_recoveries = 0; // as after the key arrived: the rest checks a fresh budget
        fake_level_ms += KEY_GRACE_MS;
        for (int i = 0; i < 220; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], 99);
        }
        assert(vau_take_key_recovery(dave_epoch, user, &ssrc) && key_recoveries == 1);
        fake_level_ms += KEY_GRACE_MS;
        for (int i = 0; i < 60; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], 99);
        }
        assert(key_recovery_peer >= 0);
        // A commit accepted before EXECUTE_TRANSITION must not send an old-epoch request.
        assert(!vau_take_key_recovery(dave_epoch + 1, user, &ssrc));
        missing_key_packet(fds[1], 99);
        assert(key_recovery_peer >= 0);
        vau_forget_user("123");
        assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
        vau_expect_user("123");
        if (mapped) vau_map_ssrc(99, "123");
        for (int i = 0; i < 60; i++) {
            fake_level_ms += 20;
            missing_key_packet(fds[1], 99);
        }
        assert(key_recovery_peer >= 0);
        vau_detach();
        assert(!key_recoveries && key_recovery_peer < 0 && !key_epoch_ms);
        assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
    }
    key_test = fake_level_clock = 0;
    close(fds[0]);close(fds[1]);
}

// Silence opens with anyone's key: it must not tie a stranger's sound to the first person listed.
static void silence_names_nobody(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    const uint8_t transport_key[32] = {0}, silence[3] = {0xf8, 0xff, 0xfe};
    uint8_t packet[VAU_MAX_PKT];
    fake_level_clock = key_test = key_available = 1;
    fake_level_ms = 10000;
    vau_attach(fds[0], transport_key, 42, "self", 1);
    vau_set_flags(1, 0);
    vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 1);
    vau_expect_user("123");
    vau_expect_user("456");
    size_t size = vau_build_packet(NULL, transport_key, 99, 1, VAU_FRAME, 1, silence, 3, packet, sizeof packet);
    assert(size && send(fds[1], packet, size, 0) == (ssize_t)size);
    pthread_mutex_lock(&mu);
    rx();
    assert(peers[0].used && peers[1].used && !peers[0].ssrc && !peers[1].ssrc);
    pthread_mutex_unlock(&mu);
    // Discord's own word about an ssrc replaces an earlier match.
    vau_map_ssrc(99, "123");
    vau_map_ssrc(99, "456");
    assert(!peers[0].ssrc && peers[1].ssrc == 99);
    vau_detach();
    key_test = key_available = fake_level_clock = 0;
    close(fds[0]);
    close(fds[1]);
}

// ---- cameras on the call's own connection -------------------------------------------

static void arrives(int pt, uint32_t ssrc, uint16_t number, uint32_t stamp, const uint8_t *data, size_t n)
{
    uint8_t plain[VAU_MAX_PKT];
    static uint32_t seal = 1000000;
    assert(wire_by_hand.n < 2048 && 12 + n <= sizeof plain);
    vau_rtp_header(plain, number, stamp, ssrc);
    plain[0] |= pt >> 8 & 0x10; // 0x1000: `data` begins with a header extension
    plain[1] = (uint8_t)pt;
    memcpy(plain + 12, data, n);
    const size_t m = voice_gcm_seal(key, seal++, plain, 12 + n, wire_by_hand.in[wire_by_hand.n].b, VAU_MAX_PKT);
    assert(m);
    wire_by_hand.in[wire_by_hand.n++].n = (uint16_t)m;
}

static void one_tick(void)
{
    pthread_mutex_lock(&mu);
    rx();
    pthread_mutex_unlock(&mu);
    if (wire_by_hand.at == wire_by_hand.n) wire_by_hand.at = wire_by_hand.n = 0;
}

static unsigned taken;
static unsigned taken_voices;
static int64_t taken_at;
static void take_count(const uint8_t *p, size_t n, int64_t at, unsigned line) { assert(n > 12 && line == line_number); (p[1] & 0x7f) == VAU_RTP_PT ? taken_voices++ : taken++; taken_at = at; }

static struct { unsigned pictures, keys, ends; int turn; size_t last_n; uint8_t last[8]; } seen_cameras[CAMERAS];
#define seen_camera seen_cameras[0]
static int close_after; // a sink that has seen enough
static int camera_seen(int slot, const uint8_t *p, size_t n, uint32_t ts, int key_picture, int turn)
{
    (void)ts;
    assert(slot >= 0 && slot < CAMERAS);
    if (!p) { assert(!key_picture && !turn); __atomic_add_fetch(&seen_cameras[slot].ends, 1, __ATOMIC_SEQ_CST); return 0; }
    assert(!seen_cameras[slot].ends && n >= 8);
    seen_cameras[slot].keys += (unsigned)key_picture, seen_cameras[slot].last_n = n;
    memcpy(seen_cameras[slot].last, p, 8);
    seen_cameras[slot].turn = turn;
    return __atomic_add_fetch(&seen_cameras[slot].pictures, 1, __ATOMIC_SEQ_CST) != (unsigned)close_after; // last: the test reads the rest after it
}

static int slot_within(int slot, int ms, unsigned pictures, unsigned ends)
{
    for (; ms > 0; ms -= 5, usleep(5000)) {
        one_tick();
        if (__atomic_load_n(&seen_cameras[slot].pictures, __ATOMIC_SEQ_CST) >= pictures &&
            __atomic_load_n(&seen_cameras[slot].ends, __ATOMIC_SEQ_CST) >= ends)
            return 1;
    }
    return 0;
}
static int camera_within(int ms, unsigned pictures, unsigned ends) { return slot_within(0, ms, pictures, ends); }

static void cameras(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    const uint8_t transport_key[32] = {5}, video[1100] = {0x41, 0x9a, 1};
    uint8_t opus[VAU_MAX_PKT];
    int16_t tone[VAU_FRAME];
    for (int i = 0; i < VAU_FRAME; i++) tone[i] = i / 48 % 2 ? 4000 : -4000;
    OpusEncoder *e = vau_encoder_new();
    const int n = opus_encode(e, tone, VAU_FRAME, opus, sizeof opus);
    opus_encoder_destroy(e);
    assert(n > 0);
    wire_by_hand.fd = fds[0];

    // Speech with 2% loss and a hole of 100 ms: without pictures, with pictures nobody takes, and with a camera whose whole
    // picture comes as a burst in front of the sound. Every voice counter is the same.
    vau_jitter_counts voices[3];
    for (int round = 0; round < 3; round++) {
        fake_level_clock = 1, fake_level_ms = 50000;
        vau_attach(fds[0], transport_key, 42, "self", 0);
        vau_set_flags(1, 0);
        vau_map_ssrc(99, "123");
        vau_video(round == 2 ? take_count : NULL);
        memset(&st_net, 0, sizeof st_net);
        const unsigned strangers = st_nopeer, failed = st_open_fail;
        taken = taken_voices = 0;
        unsigned sent = 0;
        for (unsigned i = 0; i < 300; i++) {
            const unsigned burst = !round ? 0 : i % 50 ? 20 : 700;
            for (unsigned k = 0; k < burst; k++, sent++)
                arrives(k % 9 ? 101 : 102 | 0x80, k % 9 ? 555 : 556, (uint16_t)sent, i * 3000, video, sizeof video);
            if (i % 50 != 13 && !(i > 200 && i < 206))
                arrives(VAU_RTP_PT, 99, (uint16_t)i, i * VAU_FRAME, opus, (size_t)n);
            one_tick();
            assert(!wire_by_hand.n); // nothing waits for the next tick
            fake_level_ms += TICK_MS;
            pthread_mutex_lock(&mu);
            play();
            pthread_mutex_unlock(&mu);
        }
        voices[round] = st_net.voices;
        assert(voices[round].lost && st_nopeer == strangers && st_open_fail == failed);
        assert(taken_voices == (round == 2 ? 300 - 6 - 5 : 0));
        assert(taken == (round == 2 ? sent : 0) && !memcmp(&voices[round], &voices[0], sizeof voices[0]));
    }
    // More than a tick takes: the rest waits, the sound is not forgotten.
    for (int i = 0; i < RX_VIDEOS + 10; i++) arrives(101, 555, (uint16_t)i, 1, video, sizeof video);
    arrives(VAU_RTP_PT, 99, 301, 301 * VAU_FRAME, opus, (size_t)n);
    one_tick();
    assert(wire_by_hand.n && wire_by_hand.n - wire_by_hand.at == 11);
    one_tick();
    assert(!wire_by_hand.n);
    // Deafened: no voice is opened, the camera goes on.
    vau_set_flags(1, 1);
    taken = 0;
    const unsigned before = st_rx;
    arrives(101, 555, 1, 1, video, sizeof video);
    arrives(VAU_RTP_PT, 99, 302, 302 * VAU_FRAME, opus, (size_t)n);
    one_tick();
    assert(taken == 1 && st_rx == before);
    // When it came, not when it was read; without word from the system no time at all.
    for (int waited = -1; waited <= 17000; waited += waited < 0 ? 1 : 8500) {
        struct timespec t;
        const unsigned timed = video_timed, untimed = video_untimed;
        wire_waited_us = waited;
        arrives(101, 555, 1, 1, video, sizeof video);
        one_tick();
        engine_clock_gettime(CLOCK_MONOTONIC, &t);
        const int64_t late = (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000 - taken_at - waited;
        assert((waited < 0 ? !taken_at : late > -1000 && late < 5000) && video_timed == timed + (waited >= 0) && video_untimed == untimed + (waited < 0));
    }
    wire_waited_us = -1;
    vau_set_flags(1, 0);
    vau_video(NULL);

    // Requests are sealed with the engine's own counter: no number twice, and none on a connection that is gone.
    vau_line line;
    vau_line_now(&line);
    const uint8_t pli[12] = {0x81, 206, 0, 2, 0, 0, 0, 42, 0, 0, 2, 43};
    wire_by_hand.out = 0;
    pthread_mutex_lock(&mu);
    assert(send_opus(opus, (size_t)n));
    pthread_mutex_unlock(&mu);
    assert(line.number && line.ssrc == 42 && !memcmp(line.key, transport_key, 32) && vau_send_rtcp(line.number, pli, sizeof pli));
    pthread_mutex_lock(&mu);
    assert(send_opus(opus, (size_t)n));
    pthread_mutex_unlock(&mu);
    assert(wire_by_hand.out == 3 && wire_by_hand.numbers[1] == wire_by_hand.numbers[0] + 1 && wire_by_hand.numbers[2] == wire_by_hand.numbers[0] + 2);
    assert(wire_by_hand.reports == 1 && wire_by_hand.report_n == sizeof pli && !memcmp(wire_by_hand.report, pli, sizeof pli));
    vau_attach(fds[0], transport_key, 42, "self", 0);
    assert(!vau_send_rtcp(line.number, pli, sizeof pli));
    vau_detach();
    vau_line_now(&line);
    assert(!line.number && !vau_send_rtcp(0, pli, sizeof pli));

    // Pictures of an unknown number are no missing voice: Discord is not asked to add us again.
    char user[VAU_ID];
    uint32_t ssrc;
    key_test = 1, key_available = 0;
    vau_attach(fds[0], transport_key, 42, "self", 1);
    vau_dave_state((DAVESessionHandle)&session_token, 1, 1, 1);
    vau_expect_user("123");
    fake_level_ms += KEY_GRACE_MS + 1;
    for (int i = 0; i < 300; i++, fake_level_ms += 20) {
        arrives(101, 555, (uint16_t)i, 1, video, sizeof video);
        one_tick();
        assert(!vau_take_key_recovery(dave_epoch, user, &ssrc));
    }
    assert(!peers[0].missing_packets);
    vau_detach();
    key_test = fake_level_clock = 0;

    // The camera itself, with its thread. A keyframe is SPS, PPS and an IDR slice in one packet.
    const uint8_t whole[] = {0x78, 0, 4, 0x67, 0x42, 0xe0, 0x1f, 0, 3, 0x68, 0xce, 0x3c, 0, 5, 0x65, 0x88, 0x84, 0, 0x33};
    const uint8_t next[] = {0x41, 0x9a, 0x24, 0x6c, 0x41, 0x4f, 0xfe};
    camera_size size = {.wish = CAMERA_WISH};
    assert(!camera_smaller(&size, 0, 1000) && !camera_smaller(&size, 0, 2000) && !camera_smaller(&size, 1, 3000)); // one that opens starts it anew
    assert(!camera_smaller(&size, 0, 4000) && !camera_smaller(&size, 0, 4100) && !camera_smaller(&size, 0, 4200) && size.wish == 70); // all at once
    assert(camera_smaller(&size, 0, 6500) && size.wish == 50 && !camera_smaller(&size, 0, 6600) && !camera_smaller(&size, 0, 9200));
    assert(camera_smaller(&size, 0, 9300) && size.wish == 30);
    for (int i = 0; i < 20; i++) assert(!camera_smaller(&size, 0, 10000 + i * 1000) && size.wish == 30); // no smaller one
    assert(!camera_larger(&size, 30000) && !camera_larger(&size, 90000)); // and never up from there
    // The largest after 5 s without a refusal; refused, it goes back to where it was and stays.
    size = (camera_size){.wish = CAMERA_WISH};
    assert(!camera_larger(&size, 1000) && !camera_smaller(&size, 0, 15000) && !camera_larger(&size, 16000) && !camera_larger(&size, 20900));
    assert(!camera_smaller(&size, 1, 20950) && camera_larger(&size, 21000) && size.wish == 100 && !camera_larger(&size, 99000));
    assert(!camera_smaller(&size, 0, 100000) && !camera_smaller(&size, 0, 101000) && camera_smaller(&size, 0, 102500) && size.wish == CAMERA_WISH);
    assert(!camera_larger(&size, 103000) && !camera_larger(&size, 200000) && size.wish == CAMERA_WISH);
    // No picture at all in the large size: back as well. The small one waits as long as ever.
    assert(!camera_stuck(&size, 200000, 210000));
    size = (camera_size){.wish = 100};
    assert(!camera_stuck(&size, 200000, 203900) && camera_stuck(&size, 200000, 204000) && size.wish == CAMERA_WISH && !camera_larger(&size, 1) && !camera_larger(&size, 90000));
    // The largest is for one camera alone: a second one takes it back, and alone again it gets it again.
    size = (camera_size){.wish = 100};
    assert(camera_shared(&size) && size.wish == CAMERA_WISH && !camera_larger(&size, 1) && !camera_larger(&size, 4900) && camera_larger(&size, 5001) && size.wish == 100);
    size = (camera_size){.wish = CAMERA_WISH};
    assert(!camera_shared(&size));
    camera_numbers("123", 0, 0);
    assert(!camera_on("123") && !camera_watch(0, "123", camera_seen) && !camera_watch(0, "", camera_seen) && !camera_watch(0, NULL, camera_seen));
    vau_attach(fds[0], transport_key, 42, "self", 0);
    camera_numbers("123", 555, 556);
    camera_numbers("456", 557, 558);
    assert(camera_on("123") && camera_on("456"));
    if (!daveMaxSupportedProtocolVersion()) { // built without libdave: no camera can be opened
        assert(!camera_watch(0, "123", camera_seen) && !camera_watched(0, NULL) && !video_take);
        goto done;
    }
    assert(camera_watch(0, "123", camera_seen));
    assert(camera_watched(0, user) == 555 && !strcmp(user, "123"));
    #define PICTURE(number, data) arrives(101 | 0x80, 555, (uint16_t)(number), (uint32_t)(number) * 3000, data, sizeof data)
    wire_by_hand.reports = 0, wire_by_hand.wanted = -1;
    arrives(101 | 0x80, 557, 1, 3000, whole, sizeof whole); // somebody else's
    PICTURE(65535, whole);
    PICTURE(65536, next);
    PICTURE(65538, next); // one is missing
    assert(camera_within(3000, 2, 0) && seen_camera.keys == 1);
    assert(seen_camera.last_n == 4 + sizeof next && !memcmp(seen_camera.last, "\0\0\0\1\x41\x9a\x24\x6c", 8));
    for (int i = 0; i < 200 && __atomic_load_n(&wire_by_hand.wanted, __ATOMIC_SEQ_CST) < 0; i++) camera_within(5, 99, 0);
    assert(__atomic_load_n(&wire_by_hand.wanted, __ATOMIC_SEQ_CST) == 1); // 65537
    uint8_t again[2 + sizeof next] = {0, 1};
    memcpy(again + 2, next, sizeof next);
    arrives(102, 556, 7, 65537u * 3000, again, sizeof again);
    assert(camera_within(3000, 4, 0) && seen_camera.keys == 1);
    // The sender says its picture is to be turned: that reaches the sink with it (header note 4, value 1).
    assert(!seen_camera.turn);
    uint8_t turned[8 + sizeof next] = {0xbe, 0xde, 0, 1, 0x40, 1};
    memcpy(turned + 8, next, sizeof next);
    arrives(0x1000 | 101 | 0x80, 555, 3, 65539u * 3000, turned, sizeof turned);
    assert(camera_within(3000, 5, 0) && seen_camera.turn == 1 && seen_camera.last_n == 4 + sizeof next);
    // Discord's server hears when its numbered packets came (header note 5): voices, others' pictures and ours, in one count.
    assert(!wire_by_hand.came);
    wire_waited_us = 3000;
    uint8_t counted[8 + sizeof next] = {0xbe, 0xde, 0, 1, 0x51, 0, 7};
    memcpy(counted + 8, next, sizeof next);
    arrives(0x1000 | 101 | 0x80, 555, 4, 65540u * 3000, counted, sizeof counted);
    counted[6] = 8;
    arrives(0x1000 | VAU_RTP_PT, 99, 500, 1, counted, sizeof counted);
    counted[6] = 10; // 9 is missing
    arrives(0x1000 | 101 | 0x80, 557, 2, 6000, counted, sizeof counted);
    for (int i = 0; i < 200 && !__atomic_load_n(&wire_by_hand.came, __ATOMIC_SEQ_CST); i++) camera_within(5, 99, 0);
    assert(wire_by_hand.came == 4 && wire_by_hand.came_from == 7);
    wire_waited_us = -1; // no time of arrival, no word about it
    wire_by_hand.came = 0;
    counted[6] = 11;
    arrives(0x1000 | 101 | 0x80, 555, 5, 65541u * 3000, counted, sizeof counted);
    for (int i = 0; i < 60; i++) camera_within(5, 99, 0);
    assert(!wire_by_hand.came);
    camera_stop(0);
    assert(seen_camera.ends == 1 && !camera_watched(0, user) && !user[0]);
    camera_stop(0); // nothing left to close
    assert(seen_camera.ends == 1);
    // Another camera on the same connection: the reports go on counting where they were.
    const int told = wire_by_hand.came_count;
    wire_waited_us = 3000;
    assert(camera_watch(1, "456", camera_seen));
    usleep(120000);
    counted[6] = 200;
    arrives(0x1000 | 101 | 0x80, 557, 7, 6000, counted, sizeof counted);
    for (int i = 0; i < 200 && !__atomic_load_n(&wire_by_hand.came, __ATOMIC_SEQ_CST); i++) slot_within(1, 5, 99, 0);
    assert(wire_by_hand.came == 1 && wire_by_hand.came_from == 200 && wire_by_hand.came_count == ((told + 1) & 255));
    wire_waited_us = -1;
    camera_stop(1);

    // Off, other numbers, the call's end: closed at once, and it does not open again by itself.
    for (int how = 0; how < 3; how++) {
        memset(&seen_camera, 0, sizeof seen_camera);
        camera_numbers("123", 555, 556);
        assert(camera_watch(0, "123", camera_seen));
        PICTURE(1, whole);
        assert(camera_within(3000, 1, 0));
        if (how == 0) camera_numbers("123", 0, 0);
        if (how == 1) camera_numbers("123", 655, 656);
        if (how == 2) camera_forget_all();
        assert(!camera_watched(0, NULL) && camera_within(1000, 0, 1) && !video_take); // its packets are no longer kept
        camera_numbers("123", 555, 556);
        const unsigned shown = seen_camera.pictures;
        PICTURE(2, whole);
        camera_within(50, 99, 0);
        assert(seen_camera.pictures == shown && seen_camera.ends == 1 && !camera_watched(0, NULL));
    }
    // The sink has seen enough: closed the same way.
    memset(&seen_camera, 0, sizeof seen_camera);
    close_after = 1;
    assert(camera_watch(0, "123", camera_seen));
    PICTURE(1, whole);
    PICTURE(2, next);
    assert(camera_within(3000, 1, 1) && seen_camera.pictures == 1 && !camera_watched(0, NULL));
    close_after = 0;
    // One that ended by itself, and another before it was tidied up: what came between is not told as lost.
    wire_waited_us = 3000;
    camera_numbers("456", 557, 558);
    memset(&seen_camera, 0, sizeof seen_camera);
    assert(camera_watch(1, "456", camera_seen));
    counted[6] = 210;
    arrives(0x1000 | 101 | 0x80, 557, 8, 6000, counted, sizeof counted);
    slot_within(1, 150, 99, 0);
    camera_ended(); // of those before
    camera_numbers("456", 0, 0);
    int over = 0;
    for (int i = 0; i < 200 && !(over = camera_ended()); i++) usleep(5000);
    assert(over && !camera_ended() && !video_take);
    wire_by_hand.came = 0;
    memset(seen_cameras, 0, sizeof seen_cameras);
    assert(camera_watch(0, "123", camera_seen));
    counted[6] = 215;
    arrives(0x1000 | 101 | 0x80, 555, 9, 6000, counted, sizeof counted);
    for (int i = 0; i < 200 && !__atomic_load_n(&wire_by_hand.came, __ATOMIC_SEQ_CST); i++) camera_within(5, 99, 0);
    assert(wire_by_hand.came == 1 && wire_by_hand.came_from == 215);
    wire_waited_us = -1;
    camera_stop(0), camera_stop(1);
    // The other person's camera replaces the first; a repeated op 12 with the same numbers changes nothing.
    memset(&seen_camera, 0, sizeof seen_camera);
    camera_numbers("456", 557, 558);
    assert(camera_watch(0, "123", camera_seen));
    camera_numbers("123", 555, 556);
    camera_within(50, 99, 0);
    assert(camera_watched(0, user) == 555 && !seen_camera.ends);
    assert(camera_watch(0, "456", camera_seen) && seen_camera.ends == 1);
    seen_camera.ends = 0;
    assert(camera_watched(0, user) == 557 && !strcmp(user, "456"));
    vau_detach(); // the connection drops and is taken up again: the camera waits, and its size is not to blame
    camera_within(4200, 99, 0);
    vau_attach(fds[0], transport_key, 42, "self", 0);
    arrives(101 | 0x80, 557, 1, 3000, whole, sizeof whole);
    assert(camera_within(3000, 1, 0));
    { camera_want one[CAMERAS]; assert(!seen_camera.ends && camera_wanted(one) == 1 && one[0].wish == CAMERA_LARGE); }
    camera_stop(0);
    assert(seen_camera.ends == 1 && !video_take);
    #undef PICTURE

    // Two at once, each in its own slot: every packet reaches its own camera only, and nobody is open twice.
    #define OF(number_of, number, data) arrives(101 | 0x80, number_of, (uint16_t)(number), (uint32_t)(number) * 3000, data, sizeof data)
    camera_want wants[CAMERAS];
    memset(seen_cameras, 0, sizeof seen_cameras);
    assert(camera_watch(0, "123", camera_seen));
    assert(camera_wanted(wants) == 1 && wants[0].ssrc == 555 && wants[0].wish == CAMERA_LARGE); // alone, so large
    camera_beside_stream(1); // not beside a stream
    assert(camera_wanted(wants) == 1 && wants[0].wish == CAMERA_WISH);
    camera_beside_stream(0);
    assert(!camera_watch(1, "123", camera_seen) && !camera_watched(1, NULL) && camera_watched(0, NULL) == 555);
    assert(camera_watch(1, "456", camera_seen) && video_take);
    assert(camera_wanted(wants) == 2 && wants[0].ssrc == 555 && wants[0].wish == CAMERA_WISH && wants[1].ssrc == 557 && wants[1].wish == CAMERA_WISH);
    OF(555, 1, whole);
    OF(557, 1, whole);
    OF(555, 2, next);
    OF(555, 3, next);
    assert(slot_within(0, 3000, 3, 0) && slot_within(1, 3000, 1, 0));
    camera_within(50, 99, 0);
    assert(seen_cameras[0].pictures == 3 && seen_cameras[1].pictures == 1);
    // One closed while the other goes on: the engine keeps feeding it, and it misses no picture.
    OF(557, 2, next);
    camera_stop(0);
    assert(video_take && seen_cameras[0].ends == 1 && camera_wanted(wants) == 1 && wants[0].ssrc == 557);
    OF(557, 3, next);
    assert(slot_within(1, 3000, 3, 0) && !seen_cameras[1].ends);
    // One ends by itself while the other is opened anew.
    memset(seen_cameras, 0, sizeof seen_cameras);
    assert(camera_watch(0, "123", camera_seen));
    camera_numbers("123", 0, 0);
    assert(camera_watch(1, "456", camera_seen) && seen_cameras[1].ends == 1); // the one there was before it
    seen_cameras[1].ends = 0;
    OF(557, 1, whole);
    assert(slot_within(1, 3000, 1, 0) && slot_within(0, 1000, 0, 1) && video_take && !seen_cameras[1].ends);
    // Both end in the same moment: nothing is fed any more, and both are given back.
    camera_numbers("123", 555, 556);
    memset(seen_cameras, 0, sizeof seen_cameras);
    assert(camera_watch(0, "123", camera_seen));
    camera_forget_all();
    assert(!camera_wanted(wants) && slot_within(0, 1000, 0, 1) && slot_within(1, 1000, 0, 1) && !video_take);
    camera_tidy();
    #undef OF
done:
    camera_forget_all();
    vau_detach();
    wire_by_hand.fd = -1;
    wire_by_hand.at = wire_by_hand.n = 0;
    close(fds[0]);
    close(fds[1]);
}

int main(void)
{
    // Host capture/mute tests start with a known real console owner.
    console_user_test_reset();
    console_user_test_name(0, "real", 1);
    console_user_test_foreground(0); console_user_poll();
    char directory[] = "/tmp/ps5-discord-pcm-test-XXXXXX";
    assert(mkdtemp(directory));
    const unsigned char raw[32] = {0};
    assert(core_key_make(directory, raw) == 0);
    prefs_load(directory, 0); // the settings of the user on screen
    person_playback();
    missing_key_recovery();
    silence_names_nobody();
    network_counters();
    cameras();
    stream_sound();
    no_copy_across_calls();
    wave3_audio_lifetime();
    socket_fcntl_fallback();
    producer_versions();
    wave3_admission();
    app_exit_handoff();
    app_pause_clock();
    selected_input_levels();
    universal_mute();
    voice_cleaning();
    speech_onsets();
    speaking_wakeup();
    automatic_routes();
    // parked: old USB transport lifetime checks apply only when cv_usb_audio_enabled() returns 1.
    if (cv_usb_audio_enabled()) {
        external_routes();
        retained_controller_routes();
        remote_play_reservation();
        socket_input_recovery();
        split_playback_alignment();
    }
    parked_controller_routes();
    relay_call_notices();
    relay_output_fallbacks();
    relay_reconnect_grace();
    relay_call_lifecycle();
    partial_playback();
    split_routes();
    route_fallbacks();
    directional_resets();
    controller_picks();
    relay_transports();
    console_identity_handoff();
    transport_backpressure();
    external_mic_handoff();
    relay_picks();
    threaded_mute();
    assert(usb_listen_fd < 0);
    assert(!vau_usb_connected());
    int app = connect_role(VAU_PORT, 1);
    wait_flag(0, 1);
    // Parked bridge has no listener and cannot own the USB interface.
    wait_flag(1, 0);
    alive(app);
    int replacement = connect_role(VAU_PORT, 1);
    closed(app);
    alive(replacement);
    wait_flag(0, 1);
    alive(replacement); // App remains available after rejected USB bridge admission.
    close(replacement);
    wait_flag(0, 0);
    char path[256];
    snprintf(path, sizeof path, "%s/control.key", directory);
    assert(unlink(path) == 0);
    snprintf(path, sizeof path, "%s/people-00000000", directory);
    assert(unlink(path) == 0);
    snprintf(path, sizeof path, "%s/prefs-00000000", directory);
    assert(unlink(path) == 0 && rmdir(directory) == 0);
    puts("PCM engine: wrong key and parked USB rejected, app replacement, external owners, "
         "partial stereo alignment, speech buffering/pre-roll, RTP continuity, "
         "disconnect/timeout/mute discard, SPEAKING wake/drain, Automatic and split routes, "
         "directional fallback/reset, legacy choice alias, ignored controller opt-in, "
         "once-per-call overlay warning, relay handover/framing/mic fallback/stale drain, pending pick success/timeout/refusal/failure passed");
    return 0;
}
