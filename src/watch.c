// SPDX-License-Identifier: AGPL-3.0-or-later
// Watching a Go Live stream (watch.h). Three threads:
//   - one per stream (watch_main): waits for the gateway's answer, then runs the stream's voice websocket: identify, UDP
//     setup, transport key, DAVE group (rtc_server_id - 1, as for our own stream);
//   - one per connection (rx_main): reads UDP, repairs (video_rx.h), decrypts whole frames, asks for what is missing;
//   - one for each of the app's links (link_main), stream and cameras, which live as long as the core.
// No lock is taken while another is held, but for `cam_life`. `lock`: what is wanted, and the gateway's
// side. `mlock`: the running connection's keys and numbers. A link's `lock`: frames on their way to the app.
// ponytail: the websocket and DAVE steps repeat stream.c, whose working sender is not bent for this; share them once this has
// run against Discord. One stream, no sound, no resume, no retry.
#include "watch.h"
#include "json_num.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <dave/dave.h>
#include "camera.h"
#include "core_key.h"
#include "h264_order.h"
#include "log.h"
#include "props.h"
#include "stream.h"
#include "tls.h"
#include "video_rx.h"
#include "voice.h"
#include "voice_audio.h"
#include "voice_proto.h"
#include "ws.h"

#define IDS 32
#define MAX_USERS 99
#define PT_OPUS VOICE_PT_OPUS // the numbers our own stream uses: the answer (op 4) is in the same ones
#define PT_H264 VOICE_PT_H264
#define PT_H264_RTX VOICE_PT_H264_RTX
#ifndef WATCH_ANSWER_MS     // a test takes less
#define WATCH_ANSWER_MS 15000 // from the request to the server's address
#define WATCH_BLIND_MS 45000  // so long without a usable picture ends it
#define UNREAD_MS 10000       // nobody looks: closed, a stream or a camera
#endif
#define KEEPALIVE_MS 5000
#define LINK_BYTES (16u << 20)
#define LINK_FRAMES 90 // 1.5 s at 60 a second: what a repaired hole brings at once must fit (see kQueue in the app)

typedef struct {
    char endpoint[256], token[256], server_id[IDS], channel_id[IDS], user_id[IDS], session_id[64], owner[IDS];
    char agent[AGENT_MAX]; // of the account that watches
    unsigned call, number;
    ws_conn ws;
    int udp;
    uint32_t self_ssrc;
    int64_t seq_ack, hb_ms, next_hb;
    int hb_acked;
    int pending_version, readds;
    uint8_t ext_sender[512];
    size_t ext_sender_len;
    char users[MAX_USERS][IDS];
    int n_users;
    char err[200];
    // mlock:
    uint8_t key[32];
    int stop, blind; // blind: rx_main gave up
    uint32_t video_ssrc, rtx_ssrc, audio_ssrc;
    int dave_version, dave_ready, keyed;
    DAVESessionHandle dave;
    DAVEDecryptorHandle dec;
    // rx_main only:
    video_in in;
    int64_t read_ms; // when the app last read along
    uint32_t counter, frame;
    unsigned opened, bad_seal, other, heard, refused, unkeyed, rtcp_sent, shown, repairs_told;
    uint8_t sealed[WATCH_FRAME_MAX], plain[WATCH_FRAME_MAX];
} conn;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed; // of `lock`, on the monotonic clock
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t mlock = PTHREAD_MUTEX_INITIALIZER;
static char state[16] = "off", error[200];
static int want, running;
static _Atomic int given_up; // set with `want` going, for a wait that cannot take the lock
// The cameras of the call (camera.c) beside it, each with a state of its own under `lock`. The index is the same everywhere:
// camera.c's slot, the app's link, the place in "watch_cameras" and the app's player.
typedef struct {
    char state[16], error[200], owner[IDS];
    int want, running;
    unsigned number; // which watch it is
    unsigned shown;  // the camera's thread, once it runs; so are the pictures' numbers
    int64_t read_ms; // when the app last read along
} camera_state;
static camera_state cams[CAMERAS] = {{.state = "off"}, {.state = "off"}};
static pthread_mutex_t cam_life = PTHREAD_MUTEX_INITIALIZER; // opening and stopping them; before every other lock, never in cam_sink
static unsigned stream_number; // `lock`; which watch it is, as camera_state.number: a link that ends stops only the one it served
static unsigned want_call; // the call it belongs to
static int asked;   // op 20 went to the gateway and its end did not yet: Discord must hear that too
static int sending; // the gateway thread has one of our ops in hand
static int created; // STREAM_CREATE came: a STREAM_DELETE is now an end, before it a refusal
static char key_[160], owner_[IDS];
static char rtc_server[IDS], rtc_channel[IDS], endpoint[256], token[256];
static cJSON *gw_queue[2];
static int gw_count;

// ---- the app's link -------------------------------------------------------------

typedef struct {
    uint8_t *p;
    uint32_t n, ts, number;
    uint8_t codec, flags;
    unsigned watch; // whose it is
} link_frame;
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    link_frame queue[LINK_FRAMES];
    unsigned head, n, dropped;
    int fd, port;  // the listener
    int on;        // an app is reading
    int wants_key; // nothing but a keyframe may be queued
    int ask;       // tell the sender so
    int mixed;     // this sender's pictures come out of order (h264_order.h)
    int told;      // the app has a header that says they do not
    unsigned served; // the watch it brought a picture of last, or was opened for; link_main only
} app_link;
// One for the stream and one for each camera: none waits for another, and one ending empties only its own.
static app_link links[1 + CAMERAS] = {{.lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .port = WATCH_PORT},
                                      {.lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .port = WATCH_CAMERA_PORT},
                                      {.lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .port = WATCH_CAMERA2_PORT}};
static app_link *const stream_link = &links[0], *const cam_links = &links[1];

static int64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static struct timespec in_ms(int ms)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000)
        t.tv_sec++, t.tv_nsec -= 1000000000;
    return t;
}

static void make_conds(void)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&changed, &a);
    for (int i = 0; i < 1 + CAMERAS; i++)
        pthread_cond_init(&links[i].cond, &a);
    pthread_condattr_destroy(&a);
}

// l->lock held.
static void link_empty(app_link *l)
{
    while (l->n) {
        free(l->queue[l->head].p);
        l->head = (l->head + 1) % LINK_FRAMES;
        l->n--;
    }
}

static void link_push(app_link *l, unsigned watch, const uint8_t *p, size_t n, uint32_t ts, uint32_t number, int codec, int key, int turn)
{
    pthread_mutex_lock(&l->lock);
    if (!number)
        l->mixed = l->told = 0;
    if (l->on && !(l->wants_key && !key)) {
        size_t bytes = n;
        for (unsigned i = 0; i < l->n; i++)
            bytes += l->queue[(l->head + i) % LINK_FRAMES].n;
        const size_t room = n + H264_ORDER_MORE < WATCH_FRAME_MAX ? n + H264_ORDER_MORE : WATCH_FRAME_MAX;
        uint8_t *copy = l->n < LINK_FRAMES && bytes <= LINK_BYTES ? malloc(room < n ? n : room) : NULL;
        if (copy) {
            const int mixed = l->mixed;
            const size_t m = codec == 0 && n <= room ? h264_in_order(p, n, copy, room, &l->mixed) : 0;
            if (l->mixed && !mixed && l->told) { // the decoder was promised otherwise: from a whole picture, with the header as it is
                free(copy);
                l->wants_key = l->ask = 1;
                pthread_mutex_unlock(&l->lock);
                return;
            }
            if (m)
                n = m;
            else
                memcpy(copy, p, n);
            if (key || m)
                l->told = m != 0;
            l->queue[(l->head + l->n++) % LINK_FRAMES] =
                (link_frame){copy, (uint32_t)n, ts, number, (uint8_t)codec,
                             (uint8_t)((key ? WATCH_KEY : 0) | turn << WATCH_TURN_SHIFT), watch};
            l->wants_key = 0;
            pthread_cond_signal(&l->cond);
        } else { // the app does not keep up: go on from a whole picture
            const int ended = l->n && !l->queue[l->head].p; // the end of the stream before must still arrive
            l->dropped += l->n + 1 - (unsigned)ended;
            link_empty(l);
            if (ended)
                l->queue[(l->head + l->n++) % LINK_FRAMES] = (link_frame){.flags = WATCH_END};
            l->wants_key = l->ask = 1;
        }
    }
    pthread_mutex_unlock(&l->lock);
}

static void link_end(app_link *l)
{
    pthread_mutex_lock(&l->lock);
    link_empty(l);
    if (l->on)
        l->queue[(l->head + l->n++) % LINK_FRAMES] = (link_frame){.flags = WATCH_END};
    l->wants_key = 1;
    l->ask = 0;
    pthread_cond_signal(&l->cond);
    pthread_mutex_unlock(&l->lock);
}

// All of p within two seconds. Asks poll() first: not every socket here heeds O_NONBLOCK.
static int link_send(int fd, const uint8_t *p, size_t n)
{
    const int64_t end = mono_ms() + 2000;
    while (n) {
        struct pollfd w = {.fd = fd, .events = POLLOUT};
        const int64_t left = end - mono_ms();
        if (left <= 0 || poll(&w, 1, (int)left) <= 0)
            return -1;
        const ssize_t k = send(fd, p, n > 65536 ? 65536 : n, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (k < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (k <= 0)
            return -1;
        p += k, n -= (size_t)k;
    }
    return 0;
}

static int link_key(int fd)
{
    char k[CORE_KEY_LEN];
    size_t n = 0;
    const int64_t end = mono_ms() + 2000;
    while (n < sizeof k) {
        struct pollfd r = {.fd = fd, .events = POLLIN};
        const int64_t left = end - mono_ms();
        if (left <= 0 || poll(&r, 1, (int)left) <= 0)
            return 0;
        const ssize_t got = recv(fd, k + n, sizeof k - n, MSG_DONTWAIT);
        if (got < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (got <= 0)
            return 0;
        n += (size_t)got;
    }
    return core_key_ok(k, sizeof k);
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }

static void link_serve(app_link *l, int fd)
{
    for (;;) {
        char c[16];
        struct pollfd r = {.fd = fd, .events = POLLIN};
        if (poll(&r, 1, 0) > 0) {
            const ssize_t n = recv(fd, c, sizeof c, MSG_DONTWAIT);
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR))
                return;
            for (ssize_t i = 0; i < n; i++)
                if (l == stream_link && ((uint8_t)c[i] & 0x80)) // a camera has no sound of its own
                    vau_show_delay((uint8_t)c[i] & 0x7f);
            if (n > 0 && memchr(c, 'K', (size_t)n)) {
                pthread_mutex_lock(&l->lock);
                l->wants_key = l->ask = 1;
                pthread_mutex_unlock(&l->lock);
            }
        }
        link_frame f = {0};
        pthread_mutex_lock(&l->lock);
        if (!l->n) {
            const struct timespec until = in_ms(50);
            pthread_cond_timedwait(&l->cond, &l->lock, &until);
        }
        const int got = l->n > 0;
        if (got) {
            f = l->queue[l->head];
            l->head = (l->head + 1) % LINK_FRAMES;
            l->n--;
        }
        pthread_mutex_unlock(&l->lock);
        if (!got)
            continue;
        uint8_t h[WATCH_HEAD] = {'W', 'V', f.codec, f.flags};
        put32(h + 4, f.n), put32(h + 8, f.ts), put32(h + 12, f.number);
        const int ok = link_send(fd, h, sizeof h) == 0 && link_send(fd, f.p, f.n) == 0;
        free(f.p);
        if (!ok)
            return;
        if (f.watch)
            l->served = f.watch;
    }
}

static void stop_stream(const char *whose, unsigned number);
static void stop_slot(int slot, unsigned number);

static void *link_main(void *arg)
{
    app_link *l = arg;
    const char *what = l == stream_link ? "stream" : l == cam_links ? "camera 1" : "camera 2";
    for (;;) {
        struct pollfd in = {.fd = l->fd, .events = POLLIN};
        if (poll(&in, 1, 1000) <= 0)
            continue;
        const int fd = accept(l->fd, NULL, NULL);
        if (fd < 0) {
            usleep(100000);
            continue;
        }
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        const struct timeval most = {.tv_sec = 2}; // for a system that waits in spite of MSG_DONTWAIT
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &most, sizeof most);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &most, sizeof most);
        if (link_key(fd)) {
            LOG("watch: app connected (%s)", what);
            pthread_mutex_lock(&lock);
            l->served = l == stream_link ? stream_number : cams[l - cam_links].number;
            pthread_mutex_unlock(&lock);
            pthread_mutex_lock(&l->lock);
            l->on = l->wants_key = l->ask = 1;
            pthread_mutex_unlock(&l->lock);
            link_serve(l, fd);
            pthread_mutex_lock(&cam_life); // a camera asked for from here on is the next app's
            pthread_mutex_lock(&l->lock);
            l->on = 0;
            link_empty(l);
            pthread_mutex_unlock(&l->lock);
            LOG("watch: app gone (%s)", what);
            if (l->served) // 0: opened before the first watch, and it brought nothing
                l == stream_link ? stop_stream(NULL, l->served) : stop_slot((int)(l - cam_links), l->served); // nobody sees it any more
            pthread_mutex_unlock(&cam_life);
        }
        close(fd);
    }
    return NULL;
}

static int start_thread(void *(*run)(void *), void *arg, pthread_t *out)
{
    pthread_attr_t a;
    pthread_t t;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    if (!out)
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    const int r = pthread_create(out ? out : &t, &a, run, arg);
    pthread_attr_destroy(&a);
    return r == 0 ? 0 : -1;
}

static int link_open(app_link *l)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)l->port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const int one = 1;
    l->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (l->fd >= 0)
        setsockopt(l->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (l->fd < 0 || bind(l->fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(l->fd, 2) != 0 || start_thread(link_main, l, NULL) != 0) {
        LOG("watch: no link for the app on port %d, errno %d", l->port, errno);
        if (l->fd >= 0)
            close(l->fd);
        l->fd = -1;
        return -1;
    }
    return 0;
}

int watch_init(void)
{
    pthread_once(&once, make_conds);
    // A build that shows no cameras listens for none.
    int r = link_open(stream_link);
    for (int i = 0; voice_cameras() && i < CAMERAS; i++)
        r |= link_open(&cam_links[i]);
    return r;
}

// ---- small helpers ---------------------------------------------------------------

static void copy(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%s", src ? src : ""); }

static const char *str(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

// Whole numbers in [0, max]; anything else is 0. SSRCs, ports and intervals come from the network.
static int64_t num(cJSON *o, const char *k, int64_t max)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsNumber(v))
        return v->valuedouble >= 0 && v->valuedouble <= (double)max ? (int64_t)v->valuedouble : 0;
    const int64_t n = cJSON_IsString(v) ? strtoll(v->valuestring, NULL, 10) : 0;
    return n >= 0 && n <= max ? n : 0;
}

static int fatal(conn *c, const char *msg)
{
    copy(c->err, sizeof c->err, msg);
    return -2;
}

static int still_wanted(const conn *c)
{
    pthread_mutex_lock(&lock);
    const int w = want;
    pthread_mutex_unlock(&lock);
    return w && voice_wanted() && voice_call_id() == c->call;
}
static int cancelled(void *c) { return !still_wanted(c); }

// ---- media ------------------------------------------------------------------------

static void rx_packet(conn *c, const uint8_t *in, size_t n, int64_t now)
{
    uint8_t plain[2048];
    if (n < 12 || (in[1] >= 200 && in[1] <= 206)) // too short, or the server's own reports
        return;
    const size_t m = voice_gcm_open(c->key, in, n, plain, sizeof plain);
    if (!m) {
        c->bad_seal++;
        return;
    }
    c->opened++;
    const uint32_t ssrc = (uint32_t)plain[8] << 24 | (uint32_t)plain[9] << 16 | (uint32_t)plain[10] << 8 | plain[11];
    const int pt = plain[1] & 0x7f;
    pthread_mutex_lock(&mlock);
    const uint32_t video = c->video_ssrc, rtx = c->rtx_ssrc;
    const int is_sound = c->audio_ssrc && ssrc == c->audio_ssrc && pt == PT_OPUS;
    if (is_sound && (c->keyed || c->dave_version <= 0) && vau_show_packet(c->dec, plain, m))
        c->heard++;
    pthread_mutex_unlock(&mlock);
    const int is_video = video && ssrc == video && pt == PT_H264, is_rtx = rtx && ssrc == rtx && pt == PT_H264_RTX;
    if (!is_video && !is_rtx) { // or a format we did not offer
        c->other += !is_sound;
        return;
    }
    if (video_in_put(&c->in, video, plain, m, is_rtx, now) && c->repairs_told < 40) { // where the time of a pause goes
        c->repairs_told++;
        LOG("watch: packet %u came again %d ms after it was missed; asked %u times, first after %d ms, last after %d ms", c->in.rx.repair.seq,
            c->in.rx.repair.came_ms, c->in.rx.repair.tries, c->in.rx.repair.first_ms, c->in.rx.repair.last_ms);
    }
}

// Frames that are whole: decrypted and on their way to the app. Returns how many.
static int rx_frames(conn *c, int64_t now)
{
    int good = 0, key;
    uint32_t ts;
    for (size_t n; (n = video_rx_get(&c->in.rx, c->sealed, sizeof c->sealed, &ts, &key, now)) > 0;) {
        size_t got = 0;
        pthread_mutex_lock(&mlock);
        // Also without DAVE (version 0): during the change both kinds arrive, and the decryptor tells them apart.
        if (!c->keyed && c->dave_version > 0)
            c->unkeyed++;
        else if (daveDecryptorDecrypt(c->dec, DAVE_MEDIA_TYPE_VIDEO, c->sealed, n, c->plain, sizeof c->plain, &got) !=
                 DAVE_DECRYPTOR_RESULT_CODE_SUCCESS)
            got = 0, c->refused++;
        pthread_mutex_unlock(&mlock);
        if (!got || got > WATCH_FRAME_MAX) {
            video_rx_broken(&c->in.rx);
            continue;
        }
        link_push(stream_link, c->number, c->plain, got, ts, c->frame++, 0, key, 0);
        good++;
    }
    return good;
}

static void *rx_main(void *arg)
{
    conn *c = arg;
    int64_t next_alive = 0, next_log = mono_ms() + 5000;
    uint32_t alive = 0;
    video_in_init(&c->in, VRX_H264, mono_ms());
    c->read_ms = mono_ms();
    for (;;) {
        pthread_mutex_lock(&mlock);
        const int stop = c->stop;
        pthread_mutex_unlock(&mlock);
        if (stop)
            return NULL;
        struct pollfd u = {.fd = c->udp, .events = POLLIN};
        const int ready = poll(&u, 1, 5);
        int64_t now = mono_ms();
        if (ready > 0) {
            uint8_t in[2048];
            for (int i = 0; i < 64; i++) {
                const ssize_t n = recv(c->udp, in, sizeof in, MSG_DONTWAIT);
                if (n <= 0)
                    break;
                rx_packet(c, in, (size_t)n, now);
            }
        }
        if (now >= next_alive) { // keeps the way through the router open, as in a call
            const uint8_t k[8] = {(uint8_t)alive, (uint8_t)(alive >> 8), (uint8_t)(alive >> 16), (uint8_t)(alive >> 24)};
            alive++;
            (void)send(c->udp, k, sizeof k, MSG_DONTWAIT);
            next_alive = now + KEEPALIVE_MS;
        }
        if (rx_frames(c, now)) {
            if (!c->shown++) {
                LOG("watch: first picture");
                pthread_mutex_lock(&lock);
                if (want)
                    copy(state, sizeof state, "live");
                pthread_mutex_unlock(&lock);
            }
            video_in_good(&c->in, now);
        }
        pthread_mutex_lock(&stream_link->lock);
        const int ask = stream_link->ask, read = stream_link->on;
        stream_link->ask = 0;
        pthread_mutex_unlock(&stream_link->lock);
        if (ask)
            video_rx_broken(&c->in.rx);
        if (read)
            c->read_ms = now;
        else if (now - c->read_ms > UNREAD_MS) { // the app ended before it opened its side: the call would hear it for ever
            LOG("watch: nobody looks");
            stop_stream(NULL, c->number);
            return NULL;
        }
        if (now - c->in.seen_ms > WATCH_BLIND_MS) { // no use in asking for ever
            pthread_mutex_lock(&mlock);
            c->blind = 1;
            pthread_mutex_unlock(&mlock);
            return NULL;
        }
        uint8_t plain[VIN_ASK_MAX], out[VIN_ASK_MAX + 100];
        const size_t m = video_in_ask(&c->in, c->self_ssrc, plain, sizeof plain, now);
        const size_t sealed = m ? voice_gcm_seal_rtcp(c->key, c->counter++, plain, m, out, sizeof out) : 0;
        if (sealed && send(c->udp, out, sealed, MSG_DONTWAIT) == (ssize_t)sealed)
            c->rtcp_sent++;
        if (now >= next_log) {
            const vrx_counts *v = &c->in.rx.n;
            LOG("watch: %u frames, %u keyframes; packets %u opened, %u not ours, %u other, %u of sound; asked again %u, repaired %u, too late %u, given "
                "up %u, broken %u; DAVE refused %u, no key yet %u; sent %u reports, %u keyframe requests; app dropped %u",
                c->shown ? c->frame : 0, v->keyframes, c->opened, c->bad_seal, c->other, c->heard, v->asked, v->repaired, v->repaired_late, v->given_up,
                v->bad_frames, c->refused, c->unkeyed, c->rtcp_sent, c->in.plis, stream_link->dropped);
            next_log = now + 5000;
        }
    }
}

// ---- the stream's voice connection ----------------------------------------------------

static cJSON *op(int n, cJSON **d)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddNumberToObject(m, "op", n);
    *d = cJSON_AddObjectToObject(m, "d");
    return m;
}
static int send_plain(conn *c, char *s)
{
    const int r = s ? ws_send(&c->ws, WS_TEXT, s, strlen(s)) : -1;
    free(s);
    return r;
}
static int send_text(conn *c, cJSON *m)
{
    char *s = cJSON_PrintUnformatted(m);
    cJSON_Delete(m);
    return send_plain(c, s);
}
static int send_bin(conn *c, int code, const uint8_t *p, size_t n)
{
    uint8_t *buf = malloc(n + 1);
    if (!buf)
        return -1;
    const size_t k = voice_bin_build(buf, n + 1, code, p, n);
    const int r = k ? ws_send(&c->ws, WS_BINARY, buf, k) : -1;
    free(buf);
    return r;
}

// Discord's own client names one "screen" here for whoever watches as well as for whoever streams.
static int identify(conn *c)
{
    return send_plain(c, voice_json_identify_video(c->server_id, c->channel_id, c->user_id, c->session_id, c->token,
                                                   daveMaxSupportedProtocolVersion(), "screen"));
}

static int select_protocol(conn *c, const char *address, uint16_t port)
{
    return send_plain(c, voice_json_select_video(address, port, VOICE_MODE_GCM));
}

static int udp_open(conn *c, const char *ip, int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    if (port <= 0 || inet_pton(AF_INET, ip, &a.sin_addr) != 1)
        return -1;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    const struct timeval tv = {.tv_sec = 1};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    const int buf = 1 << 20; // a keyframe comes as one burst of packets
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        close(fd);
        return -1;
    }
    c->udp = fd;
    return 0;
}

static int on_ready(conn *c, cJSON *d)
{
    if (c->udp >= 0)
        return fatal(c, "Discord's stream server sent an unexpected reply. Try again.");
    c->self_ssrc = (uint32_t)num(d, "ssrc", UINT32_MAX);
    int gcm = 0;
    cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(d, "modes"))
        gcm |= cJSON_IsString(m) && strcmp(m->valuestring, VOICE_MODE_GCM) == 0;
    if (!gcm)
        return fatal(c, "Discord's stream server offered no setup this build supports.");
    const char *ip = str(d, "ip");
    char address[64];
    uint16_t port = 0;
    if (!ip || udp_open(c, ip, (int)num(d, "port", 65535)) != 0 || voice_discover(c->udp, c->self_ssrc, &given_up, address, &port) != 0)
        return fatal(c, "Could not reach Discord's stream server.");
    if (!still_wanted(c))
        return -1;
    return select_protocol(c, address, port) == 0 ? 0 : -1;
}

static int check_codec(conn *c, cJSON *d, int opcode)
{
    const char *video = str(d, "video_codec");
    LOG("watch: op %d video_codec=%s", opcode, video ? video : "(missing)");
    return video && strcmp(video, "H264") != 0 ? fatal(c, "Can't show this stream's video format.") : 0;
}

static void dave_failed(const char *source, const char *reason, void *user)
{
    (void)user;
    LOG("watch: DAVE %s: %s", source ? source : "?", reason ? reason : "?");
}

// mlock held. The streamer's current key, once the group has one.
static void take_key(conn *c)
{
    if (!c->dec)
        return;
    daveDecryptorTransitionToPassthroughMode(c->dec, c->dave_version <= 0);
    DAVEKeyRatchetHandle r = c->dave && c->dave_ready ? daveSessionGetKeyRatchet(c->dave, c->owner) : NULL;
    if (r) {
        daveDecryptorTransitionToKeyRatchet(c->dec, r); // a copy: ours to destroy
        daveKeyRatchetDestroy(r);
        if (!c->keyed)
            LOG("watch: the streamer's key is in (DAVE %d)", c->dave_version);
        c->keyed = 1;
    }
}

// mlock held.
static void dave_start(conn *c, int version)
{
    c->dave_version = c->pending_version = version;
    if (version <= 0)
        return;
    if (!c->dave)
        c->dave = daveSessionCreate(NULL, "", dave_failed, NULL);
    if (c->dave) {
        daveSessionInit(c->dave, (uint16_t)version, strtoull(c->server_id, NULL, 10) - 1, c->user_id);
        if (c->ext_sender_len)
            daveSessionSetExternalSender(c->dave, c->ext_sender, c->ext_sender_len);
    }
}

static int send_key_package(conn *c)
{
    uint8_t *kp = NULL;
    size_t len = 0;
    if (c->dave)
        daveSessionGetMarshalledKeyPackage(c->dave, &kp, &len);
    const int r = kp ? send_bin(c, 26, kp, len) : 0;
    daveFree(kp);
    return r;
}

static int on_session(conn *c, cJSON *d, pthread_t *rx, int *rx_on)
{
    if (*rx_on || c->udp < 0)
        return fatal(c, "Discord's stream server sent an unexpected reply. Try again.");
    if (check_codec(c, d, 4) != 0)
        return -2;
    cJSON *k = cJSON_GetObjectItem(d, "secret_key");
    if (cJSON_GetArraySize(k) != 32)
        return fatal(c, "Discord's stream server sent a bad key.");
    pthread_mutex_lock(&mlock);
    for (int i = 0; i < 32; i++)
        c->key[i] = (uint8_t)json_item_int(cJSON_GetArrayItem(k, i), 0);
    dave_start(c, (int)num(d, "dave_protocol_version", 1000));
    c->dec = daveDecryptorCreate();
    const int ok = c->dec != NULL;
    if (ok)
        take_key(c);
    pthread_mutex_unlock(&mlock);
    LOG("watch: session up, DAVE version %d", c->dave_version);
    if (!ok || start_thread(rx_main, c, rx) != 0)
        return fatal(c, "Couldn't open the stream.");
    *rx_on = 1;
    // Full size, whatever comes: Discord's client starts with the same.
    cJSON *w, *m = op(15, &w);
    cJSON_AddNumberToObject(w, "any", 100);
    if (send_text(c, m) != 0)
        return -1;
    return send_key_package(c);
}

// Op 12: which numbers the streamer's picture has now.
static void on_video(conn *c, cJSON *d)
{
    const char *who = str(d, "user_id");
    if (!who || strcmp(who, c->owner) != 0)
        return;
    uint32_t ssrc, rtx;
    (void)voice_video_numbers(d, &ssrc, &rtx);
    pthread_mutex_lock(&mlock);
    const int news = c->video_ssrc != ssrc;
    c->audio_ssrc = (uint32_t)num(d, "audio_ssrc", UINT32_MAX);
    c->video_ssrc = ssrc;
    c->rtx_ssrc = rtx;
    pthread_mutex_unlock(&mlock);
    if (news)
        LOG("watch: the streamer's picture is %s", ssrc ? "on" : "off");
}

static size_t recognized(conn *c, const char *ids[MAX_USERS + 2])
{
    size_t n = 0;
    int me = 0, him = 0;
    for (int i = 0; i < c->n_users; i++) {
        ids[n++] = c->users[i];
        me |= strcmp(c->users[i], c->user_id) == 0;
        him |= strcmp(c->users[i], c->owner) == 0;
    }
    if (!me)
        ids[n++] = c->user_id;
    if (!him)
        ids[n++] = c->owner;
    return n;
}

static void users_change(conn *c, const char *id, int in)
{
    for (int i = 0; i < c->n_users; i++)
        if (strcmp(c->users[i], id) == 0) {
            if (!in) {
                memmove(c->users[i], c->users[i + 1], (size_t)(c->n_users - i - 1) * IDS);
                c->n_users--;
            }
            return;
        }
    if (in && c->n_users < MAX_USERS)
        copy(c->users[c->n_users++], IDS, id);
}

static void group_ready(conn *c)
{
    pthread_mutex_lock(&mlock);
    c->dave_ready = 1;
    take_key(c);
    pthread_mutex_unlock(&mlock);
}

static int on_binary(conn *c, const uint8_t *msg, size_t len)
{
    voice_bin b;
    if (voice_bin_parse(msg, len, &b) != 0)
        return 0;
    if (b.seq >= 0)
        c->seq_ack = b.seq;
    LOG("watch: DAVE op %d, %zu bytes", b.op, b.len);
    if (b.op == 25) {
        if (b.len <= sizeof c->ext_sender) {
            memcpy(c->ext_sender, b.payload, b.len);
            c->ext_sender_len = b.len;
        }
        pthread_mutex_lock(&mlock);
        if (c->dave)
            daveSessionSetExternalSender(c->dave, b.payload, b.len);
        pthread_mutex_unlock(&mlock);
        return 0;
    }
    if (!c->dave || b.len < 2)
        return 0;
    const char *ids[MAX_USERS + 2];
    const size_t n_ids = recognized(c, ids);
    if (b.op == 27) {
        uint8_t *out = NULL;
        size_t out_len = 0;
        pthread_mutex_lock(&mlock);
        daveSessionProcessProposals(c->dave, b.payload, b.len, ids, n_ids, &out, &out_len);
        pthread_mutex_unlock(&mlock);
        const int r = out && out_len ? send_bin(c, 28, out, out_len) : 0;
        if (out)
            daveFree(out);
        return r;
    }
    if (b.op != 29 && b.op != 30)
        return 0;
    const int64_t tid = b.payload[0] << 8 | b.payload[1];
    int failed, ignored = 0;
    pthread_mutex_lock(&mlock);
    if (b.op == 29) {
        DAVECommitResultHandle r = daveSessionProcessCommit(c->dave, b.payload + 2, b.len - 2);
        failed = !r || daveCommitResultIsFailed(r);
        ignored = r && daveCommitResultIsIgnored(r);
        if (r)
            daveCommitResultDestroy(r);
    } else {
        DAVEWelcomeResultHandle r = daveSessionProcessWelcome(c->dave, b.payload + 2, b.len - 2, ids, n_ids);
        failed = !r;
        if (r)
            daveWelcomeResultDestroy(r);
    }
    pthread_mutex_unlock(&mlock);
    LOG("watch: DAVE %s %s", b.op == 29 ? "commit" : "welcome", failed ? "failed" : ignored ? "not for us" : "ok");
    if (failed) {
        if (c->readds++ >= 3)
            return fatal(c, "Couldn't set up the stream's encryption.");
        return send_plain(c, voice_json_transition(31, tid));
    }
    if (tid && send_plain(c, voice_json_transition(23, tid)) != 0)
        return -1;
    if (!ignored) {
        c->readds = 0;
        group_ready(c);
    }
    return 0;
}

static int on_text(conn *c, const char *json, pthread_t *rx, int *rx_on)
{
    cJSON *m = cJSON_Parse(json);
    if (!m)
        return 0;
    if (cJSON_IsNumber(cJSON_GetObjectItem(m, "seq")))
        c->seq_ack = num(m, "seq", INT32_MAX);
    const int code = (int)num(m, "op", 1000);
    cJSON *d = cJSON_GetObjectItem(m, "d"), *u;
    int r = 0;
    switch (cJSON_IsNumber(cJSON_GetObjectItem(m, "op")) ? code : -1) {
    case 8:
        c->hb_ms = num(d, "heartbeat_interval", 600000);
        c->hb_ms = c->hb_ms < 1000 ? 1000 : c->hb_ms;
        c->next_hb = mono_ms() + c->hb_ms;
        break;
    case 2:
        r = on_ready(c, d);
        break;
    case 4:
        r = on_session(c, d, rx, rx_on);
        break;
    case 14:
        r = check_codec(c, d, 14);
        break;
    case 6:
        c->hb_acked = 1;
        break;
    case 11:
        cJSON_ArrayForEach(u, cJSON_GetObjectItem(d, "user_ids"))
            if (cJSON_IsString(u))
                users_change(c, u->valuestring, 1);
        break;
    case 12:
        on_video(c, d);
        break;
    case 13:
        if (str(d, "user_id"))
            users_change(c, str(d, "user_id"), 0);
        break;
    case 21: { // PREPARE_TRANSITION
        const int64_t tid = num(d, "transition_id", 65535);
        c->pending_version = (int)num(d, "protocol_version", 1000);
        if (tid) {
            r = send_plain(c, voice_json_transition(23, tid));
            break;
        }
    } // transition 0 is executed at once
    // fall through
    case 22:
        pthread_mutex_lock(&mlock);
        c->dave_version = c->pending_version;
        take_key(c);
        pthread_mutex_unlock(&mlock);
        break;
    case 24: // PREPARE_EPOCH; epoch 1 starts a new group. The old key goes on until the new one is there.
        if (num(d, "epoch", INT32_MAX) == 1) {
            pthread_mutex_lock(&mlock);
            if (c->dave)
                daveSessionDestroy(c->dave);
            c->dave = NULL;
            c->dave_ready = 0;
            c->readds = 0;
            dave_start(c, (int)num(d, "protocol_version", 1000));
            pthread_mutex_unlock(&mlock);
            r = send_key_package(c);
        }
        break;
    default: {
        static uint64_t told; // once for each number, without what it says
        if (code < 64 && !(told >> code & 1)) {
            told |= 1ull << code;
            LOG("watch: op %d not used (%zu bytes)", code, strlen(json));
        }
    }
    }
    cJSON_Delete(m);
    return r;
}

// Until it ends: the close code, 0 when stopped, -1 dropped, -2 with c->err.
static int serve(conn *c, pthread_t *rx, int *rx_on)
{
    if (identify(c) != 0)
        return -1;
    c->hb_acked = 1;
    const int64_t hello_by = mono_ms() + HELLO_TIMEOUT_MS, session_by = mono_ms() + 2 * HELLO_TIMEOUT_MS;
    for (;;) {
        if (!still_wanted(c))
            return 0;
        pthread_mutex_lock(&mlock);
        const int blind = c->blind;
        pthread_mutex_unlock(&mlock);
        if (blind)
            return fatal(c, "No picture came from the stream.");
        const int64_t now = mono_ms();
        if ((!c->next_hb && now > hello_by) || (!*rx_on && now > session_by))
            return -1;
        if (c->next_hb && now >= c->next_hb) {
            if (!c->hb_acked)
                return -1;
            c->hb_acked = 0;
            if (send_plain(c, voice_json_heartbeat(now, c->seq_ack)) != 0)
                return -1;
            c->next_hb = now + c->hb_ms;
        }
        const int m = ws_recv(&c->ws, 200);
        if (m == 0)
            continue;
        if (m == WS_CLOSE)
            return c->ws.close_code ? c->ws.close_code : -1;
        if (m < 0)
            return -1;
        const int r = m == WS_BINARY ? on_binary(c, c->ws.msg, c->ws.msg_len) : on_text(c, (const char *)c->ws.msg, rx, rx_on);
        if (r)
            return r;
    }
}

// ---- one stream, from the request to its end ----------------------------------------------

// lock held.
static void gw_push(int code)
{
    cJSON *d, *m = op(code, &d);
    cJSON_AddStringToObject(d, "stream_key", key_);
    if (gw_count < 2)
        gw_queue[gw_count++] = m;
    else
        cJSON_Delete(m);
}

// lock held.
static void gw_clear(void)
{
    while (gw_count)
        cJSON_Delete(gw_queue[--gw_count]);
}

// lock held. The request that never went out needs no end.
static void gw_end(void)
{
    gw_clear();
    if (asked)
        gw_push(19);
}

static void *watch_main(void *arg)
{
    conn *c = arg;
    int code = 0, got = 0;
    const int64_t until = mono_ms() + WATCH_ANSWER_MS;
    int here = 1;
    pthread_mutex_lock(&lock);
    while (want && here && !(rtc_server[0] && endpoint[0] && token[0]) && mono_ms() < until) {
        const struct timespec soon = in_ms(200);
        pthread_cond_timedwait(&changed, &lock, &soon);
        pthread_mutex_unlock(&lock);
        here = still_wanted(c); // the call may have ended meanwhile
        pthread_mutex_lock(&lock);
    }
    if (want && here && rtc_server[0] && endpoint[0] && token[0]) {
        got = 1;
        copy(c->endpoint, sizeof c->endpoint, endpoint);
        copy(c->token, sizeof c->token, token);
        copy(c->server_id, sizeof c->server_id, rtc_server);
        copy(c->channel_id, sizeof c->channel_id, rtc_channel);
    } else if (want && here)
        code = fatal(c, "Discord didn't answer.");
    pthread_mutex_unlock(&lock);
    pthread_t rx;
    int rx_on = 0;
    if (got) {
        char url[400];
        snprintf(url, sizeof url, "wss://%s/?v=8", c->endpoint);
        code = -1;
        if (ws_open_cancel(&c->ws, url, c->agent, cancelled, c) == 0) {
            code = serve(c, &rx, &rx_on);
            if (rx_on) {
                pthread_mutex_lock(&mlock);
                c->stop = 1;
                pthread_mutex_unlock(&mlock);
                pthread_join(rx, NULL);
            }
            ws_close(&c->ws, 1000);
        } else
            tls_close(&c->ws.tls);
        LOG("watch: connection ended (%d): %u frames", code, c->frame);
    }
    link_end(stream_link);
    vau_show_end();
    const char *why = code == -2 ? c->err : code ? "Lost Discord's stream server." : "";
    pthread_mutex_lock(&lock);
    if (want) { // ended by itself: no second try
        copy(error, sizeof error, why);
        copy(state, sizeof state, why[0] ? "error" : "off");
    } else if (strcmp(state, "error") != 0) // stopped, or Discord's own reason stands there already
        copy(state, sizeof state, "off");
    want = 0;
    gw_end();
    pthread_mutex_unlock(&lock);
    if (c->dec)
        daveDecryptorDestroy(c->dec);
    if (c->dave)
        daveSessionDestroy(c->dave);
    if (c->udp >= 0)
        close(c->udp);
    free(c);
    stream_hold(0);
    camera_beside_stream(0);
    pthread_mutex_lock(&lock);
    running = 0;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return NULL;
}

int watch_start(const char *owner, const char **why)
{
    char g[IDS], ch[IDS], me[IDS], sess[64];
    const char *no = NULL;
    pthread_once(&once, make_conds);
    const unsigned id = voice_call_id();
    if (!voice_current(g, ch, me, sess))
        no = "Join a call first.";
    else if (stream_link->fd < 0)
        no = "Can't reach the app. Restart Dcord.";
    else if (!owner || !owner[0] || strlen(owner) >= IDS || strspn(owner, "0123456789") != strlen(owner) || strcmp(owner, me) == 0)
        no = "Nobody to watch.";
    conn *c = no ? NULL : calloc(1, sizeof *c);
    if (!no && !c)
        no = "Not enough memory.";
    pthread_mutex_lock(&lock);
    if (!no && (running || gw_count || sending)) // also while the last one's end is still on its way
        no = "Stop the other stream first.";
    else if (!no) {
        given_up = 0;
        running = want = 1; // nobody else starts one from here on; a stop from here on counts, if it is for this person
        copy(owner_, sizeof owner_, owner);
        c->number = ++stream_number;
    }
    pthread_mutex_unlock(&lock);
    if (!no && stream_hold(1) != 0) {
        no = "Stop Go Live first.";
        pthread_mutex_lock(&lock);
        running = want = 0;
        pthread_cond_broadcast(&changed);
        pthread_mutex_unlock(&lock);
    }
    int undo = 0;
    pthread_mutex_lock(&lock);
    if (!no && !want) {
        no = "Stopped.";
        running = 0;
        undo = 1;
        pthread_cond_broadcast(&changed);
    }
    if (!no) {
        c->udp = -1;
        c->seq_ack = -1;
        c->call = id;
        props_account_agent(c->agent);
        copy(c->user_id, sizeof c->user_id, me);
        copy(c->session_id, sizeof c->session_id, sess);
        copy(c->owner, sizeof c->owner, owner);
        if (g[0])
            snprintf(key_, sizeof key_, "guild:%s:%s:%s", g, ch, owner);
        else
            snprintf(key_, sizeof key_, "call:%s:%s", ch, owner);
        rtc_server[0] = rtc_channel[0] = endpoint[0] = token[0] = error[0] = 0;
        created = asked = 0;
        want_call = id;
        vau_show_begin(id);
        camera_beside_stream(1);
        if (start_thread(watch_main, c, NULL) == 0) {
            copy(state, sizeof state, "starting");
            gw_push(20);
        } else {
            want = running = 0;
            vau_show_end();
            camera_beside_stream(0);
            no = "Could not start.";
            undo = 1;
        }
    }
    pthread_mutex_unlock(&lock);
    if (undo)
        stream_hold(0);
    if (no)
        free(c);
    else
        LOG("watch: asked for a stream");
    if (no && why)
        *why = no;
    return no ? -1 : 0;
}

// A camera's pictures on their way to the app. Camera's thread.
static int cam_sink(int slot, const uint8_t *p, size_t n, uint32_t ts, int key, int turn)
{
    camera_state *c = &cams[slot];
    app_link *l = &cam_links[slot];
    if (p) {
        link_push(l, c->number, p, n, // the number stands while this camera runs
                  ts, c->shown, 0, key, turn);
        if (!c->shown++) {
            pthread_mutex_lock(&lock);
            if (c->want)
                copy(c->state, sizeof c->state, "live");
            pthread_mutex_unlock(&lock);
        }
        pthread_mutex_lock(&l->lock);
        const int ask = l->ask, read = l->on;
        l->ask = 0;
        pthread_mutex_unlock(&l->lock);
        if (ask)
            camera_ask(slot);
        const int64_t now = mono_ms();
        if (read)
            c->read_ms = now;
        return now - c->read_ms < UNREAD_MS;
    }
    link_end(l); // the last picture goes, whatever the reason
    stream_hold(0);
    pthread_mutex_lock(&lock);
    copy(c->error, sizeof c->error, !c->want || !key ? "" : key == CAMERA_SEALED ? "Can't show this camera's picture." : "This camera sends no picture.");
    copy(c->state, sizeof c->state, c->want && key ? "error" : "off");
    c->want = c->running = 0;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return 0;
}

int watch_camera(const char *owner, const char **why)
{
    char g[IDS], ch[IDS], me[IDS], sess[64];
    const char *no = NULL;
    pthread_once(&once, make_conds);
    pthread_mutex_lock(&cam_life);
    if (!voice_current(g, ch, me, sess))
        no = "Join a call first.";
    else if (cam_links[0].fd < 0 && cam_links[1].fd < 0)
        no = "Can't reach the app. Restart Dcord.";
    else if (!owner || strlen(owner) >= IDS || !camera_on(owner))
        no = "This person's camera is off.";
    int slot = -1;
    pthread_mutex_lock(&lock);
    if (!no) {
        // A free slot, and nobody twice. Of two free ones the first that is off or was this person's.
        int twice = 0, spare = -1;
        for (int i = 0; i < CAMERAS; i++) {
            const int theirs = !strcmp(cams[i].owner, owner);
            if (cams[i].running) {
                twice |= theirs;
                continue;
            }
            if (cam_links[i].fd < 0)
                continue;
            if (slot < 0 && (theirs || !strcmp(cams[i].state, "off")))
                slot = i;
            if (spare < 0)
                spare = i;
        }
        if (slot < 0)
            slot = spare;
        if (twice || slot < 0)
            no = "Close the other camera first.";
        else
            cams[slot].running = cams[slot].want = 1, cams[slot].number++;
    }
    pthread_mutex_unlock(&lock);
    if (!no) {
        camera_state *c = &cams[slot];
        const int held = stream_hold(1) == 0; // other people's cameras are never on screen while we are live
        if (held) {
            pthread_mutex_lock(&lock);
            copy(c->owner, sizeof c->owner, owner);
            copy(c->state, sizeof c->state, "starting");
            c->error[0] = 0;
            pthread_mutex_unlock(&lock);
            c->shown = 0;
            c->read_ms = mono_ms(); // the app opens its side once it knows
        }
        if (!held || !camera_watch(slot, owner, cam_sink)) {
            no = held ? "This person's camera is off." : "Stop Go Live first.";
            if (held) {
                link_end(&cam_links[slot]);
                stream_hold(0);
            }
            pthread_mutex_lock(&lock);
            copy(c->state, sizeof c->state, "off");
            c->want = c->running = 0;
            pthread_cond_broadcast(&changed);
            pthread_mutex_unlock(&lock);
        }
    }
    pthread_mutex_unlock(&cam_life);
    if (no && why)
        *why = no;
    return no ? -1 : slot;
}

// Only whom the user meant: a close that comes late must not end the next one's picture. NULL: whoever it is.
// number: only that watch, 0 any.
static void stop_stream(const char *whose, unsigned number)
{
    pthread_mutex_lock(&lock);
    if ((whose && strcmp(whose, owner_)) || (number && number != stream_number)) {
        pthread_mutex_unlock(&lock);
        return;
    }
    if (want) // at once, not when the thread is through: the app must not take it for a new one
        copy(state, sizeof state, "off");
    want = 0, given_up = 1;
    vau_show_end();
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

// cam_life held: a camera is open or it is not, never half.
static void stop_slot(int slot, unsigned number) // number: only this watch, 0: whichever it is
{
    pthread_mutex_lock(&lock);
    if (number && number != cams[slot].number) {
        pthread_mutex_unlock(&lock);
        return;
    }
    cams[slot].want = 0;
    const int open = cams[slot].running;
    pthread_mutex_unlock(&lock);
    if (open)
        camera_stop(slot);
}

// cam_life held.
static void stop_camera(const char *whose)
{
    for (int i = 0; i < CAMERAS; i++) {
        pthread_mutex_lock(&lock);
        const int meant = !whose || !strcmp(whose, cams[i].owner);
        pthread_mutex_unlock(&lock);
        if (meant)
            stop_slot(i, 0);
    }
}

void watch_stop_stream(const char *whose)
{
    pthread_once(&once, make_conds);
    stop_stream(whose, 0);
}

void watch_stop_camera(const char *whose)
{
    pthread_once(&once, make_conds);
    pthread_mutex_lock(&cam_life);
    stop_camera(whose);
    pthread_mutex_unlock(&cam_life);
}

void watch_stop(void)
{
    watch_stop_stream(NULL);
    watch_stop_camera(NULL);
}

// lock held. The stream or a camera has not ended yet.
static int busy_locked(void)
{
    int r = running;
    for (int i = 0; i < CAMERAS; i++)
        r |= cams[i].running;
    return r;
}

int watch_wait_stopped(int timeout_ms)
{
    pthread_once(&once, make_conds);
    const struct timespec until = in_ms(timeout_ms);
    pthread_mutex_lock(&lock);
    while (busy_locked() && pthread_cond_timedwait(&changed, &lock, &until) == 0) {
    }
    const int r = busy_locked() ? -1 : 0;
    pthread_mutex_unlock(&lock);
    return r;
}

cJSON *watch_json(int which)
{
    cJSON *o = cJSON_CreateObject();
    pthread_mutex_lock(&lock);
    const camera_state *c = which ? &cams[which - 1] : NULL;
    cJSON_AddStringToObject(o, "state", c ? c->state : state);
    cJSON_AddStringToObject(o, "user", c ? c->owner : owner_);
    cJSON_AddStringToObject(o, "error", c ? c->error : error);
    pthread_mutex_unlock(&lock);
    return o;
}

cJSON *watch_take_gateway(void)
{
    cJSON *m = NULL;
    const unsigned now = voice_wanted() ? voice_call_id() : 0;
    pthread_mutex_lock(&lock);
    if (gw_count && num(gw_queue[0], "op", 100) == 20 && (!want || now != want_call)) { // that call is over
        gw_clear();
        want = 0, given_up = 1;
        pthread_cond_broadcast(&changed);
    }
    if (gw_count) {
        m = gw_queue[0];
        gw_queue[0] = gw_queue[1];
        gw_count--;
        sending = 1;
        asked = num(m, "op", 100) == 20;
    }
    pthread_mutex_unlock(&lock);
    return m;
}

void watch_sent_gateway(void)
{
    pthread_mutex_lock(&lock);
    sending = 0;
    pthread_mutex_unlock(&lock);
}

// It did not get out. A request is not sent twice: the gateway was lost, so this try is over. An end is sent again.
void watch_return_gateway(cJSON *m)
{
    pthread_mutex_lock(&lock);
    sending = 0;
    if (num(m, "op", 100) == 19 && gw_count < 2) {
        gw_queue[1] = gw_queue[0];
        gw_queue[0] = m;
        gw_count++;
        asked = 1;
        m = NULL;
    } else if (num(m, "op", 100) == 20) {
        asked = 0;
        gw_clear(); // no end for what never began
        if (want) {
            copy(error, sizeof error, "The connection to Discord was lost.");
            copy(state, sizeof state, "error");
            want = 0, given_up = 1;
            pthread_cond_broadcast(&changed);
        }
    }
    pthread_mutex_unlock(&lock);
    cJSON_Delete(m);
}

int watch_gateway_pending(void)
{
    pthread_mutex_lock(&lock);
    const int n = gw_count + sending;
    pthread_mutex_unlock(&lock);
    return n;
}

void watch_forget_gateway(void)
{
    pthread_mutex_lock(&lock);
    owner_[0] = error[0] = 0; // another account may follow
    if (!running)
        copy(state, sizeof state, "off");
    for (int i = 0; i < CAMERAS; i++) {
        cams[i].owner[0] = cams[i].error[0] = 0;
        if (!cams[i].running)
            copy(cams[i].state, sizeof cams[i].state, "off");
    }
    gw_clear();
    asked = 0;
    pthread_mutex_unlock(&lock);
}

void watch_on_dispatch(const char *type, cJSON *d)
{
    const char *k = str(d, "stream_key");
    pthread_mutex_lock(&lock);
    if (asked && k && strcmp(k, key_) == 0) { // also while it is ending
        if (strcmp(type, "STREAM_CREATE") == 0) {
            created = 1;
            copy(rtc_server, sizeof rtc_server, str(d, "rtc_server_id"));
            copy(rtc_channel, sizeof rtc_channel, str(d, "rtc_channel_id"));
        } else if (strcmp(type, "STREAM_SERVER_UPDATE") == 0) {
            copy(endpoint, sizeof endpoint, str(d, "endpoint"));
            copy(token, sizeof token, str(d, "token"));
        } else if (strcmp(type, "STREAM_DELETE") == 0) {
            const char *reason = str(d, "reason");
            if (want && !created && (!reason || strcmp(reason, "user_requested") == 0)) {
                pthread_mutex_unlock(&lock); // the answer to the end of the one before
                return;
            }
            LOG("watch: Discord %s (%s)", created ? "ended the stream" : "refused the stream", reason ? reason : "?");
            if (want && !created)
                snprintf(error, sizeof error, "Discord did not open the stream (%.60s).", reason ? reason : "no reason");
            if (want)
                copy(state, sizeof state, created ? "off" : "error");
            want = asked = 0, given_up = 1; // Discord knows that it is over
            vau_show_end();
            gw_clear();
        }
        pthread_cond_broadcast(&changed);
    }
    pthread_mutex_unlock(&lock);
}
