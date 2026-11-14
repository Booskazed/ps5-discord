// SPDX-License-Identifier: AGPL-3.0-or-later
// Real engine sockets: authenticated priority and legacy-client lifetime.
#include "../src/core_key.h"
#include "../src/voice_audio.h"
#include "../src/ws.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

// Include the real engine to exercise its parser/routing and force partial writes.
// Deterministic checks run before vau_init() starts the engine thread.
static ssize_t engine_send(int fd, const void *bytes, size_t count, int flags);
static int engine_encode(OpusEncoder *encoder, const opus_int16 *pcm, int frames,
                         unsigned char *data, opus_int32 max_bytes);
#define send engine_send
#define opus_encode engine_encode
#include "../src/voice_audio.c"
#undef opus_encode
#undef send

static int partial_fd = -1;
static size_t partial_left;
static int capture_fd = -1, encoded_count, packet_count;
static int16_t encoded_pcm[64][VAU_FRAME];
static vau_rtp sent_rtp[64];

static int engine_encode(OpusEncoder *encoder, const opus_int16 *pcm, int frames,
                         unsigned char *data, opus_int32 max_bytes)
{
    if (capture_fd >= 0) {
        assert(frames == VAU_FRAME && encoded_count < 64);
        memcpy(encoded_pcm[encoded_count++], pcm, sizeof encoded_pcm[0]);
    }
    return opus_encode(encoder, pcm, frames, data, max_bytes);
}

static ssize_t engine_send(int fd, const void *bytes, size_t count, int flags)
{
    if (fd == capture_fd && capture_fd >= 0) {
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

static void speech_onsets(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    capture_fd = fds[0];
    const uint8_t transport_key[32] = {0};
    enc_opus = vau_encoder_new();
    assert(enc_opus && prefs_get("mic_gain") == 5);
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
    vau_speaking_sent(ticket);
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

    // Natural close retains the closing frame for the next onset, without replaying hang audio.
    vad.hang = 1;
    onset_frame(10);
    assert(!vad_on && !audio_ok && pre_count == 1 && !pending_count);
    vau_attach(fds[0], transport_key, 42, "self", 0);
    assert(!pre_count && !vad.hang);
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

static int accept_pair(int usb)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    assert(pending_fd == -1);
    pending_fd = fds[0];
    pending_usb = usb;
    char key[CORE_KEY_LEN];
    memset(key, '0', sizeof key);
    assert(send(fds[1], key, sizeof key, 0) == sizeof key);
    check_pending();
    assert(pending_fd == -1);
    if (usb) {
        char ack[2];
        assert(recv(fds[1], ack, sizeof ack, MSG_WAITALL) == 2 && memcmp(ack, "OK", 2) == 0);
    }
    return fds[1];
}

static void external_routes(void)
{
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

    assert(vau_ext_acquire(VAU_EXT_REMOTE_PLAY));
    assert(!strcmp(vau_effective_owner(), "remote_play"));
    // BT release between RP acquire and setting holding cannot clear RP's route.
    vau_ext_release(VAU_EXT_BT);
    assert(vau_ext_get() && ext_owner == VAU_EXT_REMOTE_PLAY);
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
    assert(ext_owner == VAU_EXT_BT && ext_mic_count == 0 && ext_out.count == 0);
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
}

static void refused_usb(void)
{
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    assert(pending_fd == -1);
    pending_fd = fds[0];
    pending_usb = 1;
    char key[CORE_KEY_LEN];
    memset(key, '0', sizeof key);
    assert(send(fds[1], key, sizeof key, 0) == sizeof key);
    check_pending();
    assert(pending_fd == -1 && !vau_usb_connected());
    char ack[2];
    assert(recv(fds[1], ack, sizeof ack, MSG_DONTWAIT) == 0); // No OK/admission.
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
    pending_fd = late[0];
    pending_usb = 1;
    pending_ms = now_ms();
    char key[CORE_KEY_LEN];
    memset(key, '0', sizeof key);
    assert(send(late[1], key, sizeof key / 2, 0) == sizeof key / 2);
    check_pending();
    assert(pending_fd == late[0]); // Authentication began before the reservation.
    assert(vau_remote_play_reserve());
    assert(vau_remote_play_reserved() && vau_usb_blocked());
    assert(!vau_usb_connected() && vau_app_connected());
    assert(!vau_remote_play_reserve()); // Another session cannot steal this lifetime.
    assert(send(late[1], key + sizeof key / 2, sizeof key / 2, 0) == sizeof key / 2);
    check_pending();
    assert(pending_fd == -1 && !vau_usb_connected());
    char ack[2];
    assert(recv(late[1], ack, sizeof ack, MSG_DONTWAIT) == 0);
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
    for (size_t partial = 1; partial < 4; ++partial) {
        int app = accept_pair(0);
        int16_t frame[2 * VAU_FRAME];
        memset(frame, 0x5a, sizeof frame);
        out_push(frame);
        partial_fd = audio_clients.current;
        partial_left = partial;
        out_flush(); // Real socket write, then forced EAGAIN mid-stereo-frame.
        partial_fd = -1;
        uint8_t received[4 + sizeof frame];
        assert(recv(app, received, partial, MSG_WAITALL) == (ssize_t)partial);
        assert(out_len == sizeof frame - partial);
        int usb = accept_pair(1);
        assert(out_len == 0);
        vau_usb_release();
        close(usb);
        assert(out_len == 4 - partial);
        memset(frame, 0x37, sizeof frame);
        out_push(frame);
        out_flush();
        size_t remaining = 4 - partial + sizeof frame;
        assert(recv(app, received + partial, remaining, MSG_WAITALL) == (ssize_t)remaining);
        for (size_t i = 0; i < partial; ++i)
            assert(received[i] == 0x5a);
        for (size_t i = partial; i < 4; ++i)
            assert(received[i] == 0);
        assert(memcmp(received + 4, frame, sizeof frame) == 0);
        assert(audio_clients.playback_phase == 0);
        client_drop();
        close(app);
    }
}

static int connect_role(int port, int valid)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(fd, (struct sockaddr *)&address, sizeof address) == 0);
    char key[64];
    memset(key, valid ? '0' : 'x',
           sizeof key); // Fixture key: 32 zero bytes, no user key.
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
    assert(recv(fd, &byte, 1, 0) == 0);
    close(fd);
}

static void alive(int fd)
{
    char byte;
    assert(recv(fd, &byte, 1, MSG_DONTWAIT) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

int main(void)
{
    char directory[] = "/tmp/ps5-discord-pcm-test-XXXXXX";
    assert(mkdtemp(directory));
    const unsigned char raw[32] = {0};
    assert(core_key_make(directory, raw) == 0);
    speech_onsets();
    speaking_wakeup();
    external_routes();
    remote_play_reservation();
    partial_playback();
    vau_init();
    int bad = connect_role(VAU_USB_PORT, 0);
    closed(bad);
    assert(!vau_usb_connected());
    int app = connect_role(VAU_PORT, 1);
    wait_flag(0, 1);
    int usb = connect_role(VAU_USB_PORT, 1);
    struct pollfd ready = {.fd = usb, .events = POLLIN};
    assert(poll(&ready, 1, 2000) > 0);
    char ack[2];
    assert(recv(usb, ack, sizeof ack, MSG_WAITALL) == 2 && memcmp(ack, "OK", 2) == 0);
    wait_flag(1, 1);
    alive(app); // USB parks the real app socket instead of disconnecting it.
    assert(send(app, "old", 3, MSG_NOSIGNAL) == 3);
    int busy = connect_role(VAU_USB_PORT, 1);
    closed(busy);
    assert(vau_usb_connected());
    int replacement = connect_role(VAU_PORT, 1);
    closed(app);
    alive(replacement);
    vau_usb_release();
    closed(usb);
    wait_flag(1, 0);
    wait_flag(0, 1);
    alive(replacement); // Same parked app connection resumes without reconnect.
    close(replacement);
    wait_flag(0, 0);
    char path[256];
    snprintf(path, sizeof path, "%s/control.key", directory);
    assert(unlink(path) == 0 && rmdir(directory) == 0);
    puts("PCM engine: wrong key rejected, USB ACK/priority, busy rejection, "
         "parked app replacement/resume, external owners, app mic handback, "
         "partial stereo alignment, speech buffering/pre-roll, RTP continuity, "
         "disconnect/timeout/mute discard, SPEAKING wake/drain passed");
    return 0;
}
