// SPDX-License-Identifier: AGPL-3.0-or-later
// camera.h. Locks: `life` (open and close, held while a thread is joined), `lock` (who has a camera, what is watched).
// The camera's thread takes `lock` and the sound engine's lock, never both, and never `life`.
#include "camera.h"
#include "h264_order.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <dave/dave.h>
#include "log.h"
#include "video_rx.h"
#include "voice_audio.h"
#include "voice_proto.h"

#define PT_H264 VOICE_PT_H264
#define PT_H264_RTX VOICE_PT_H264_RTX
#define QUEUE 1024u // packets, a power of two: more than a tick's burst
#define PEOPLE 32   // Discord allows 25 cameras in a call

typedef struct {
    // One writer (the engine's thread) and one reader (ours); neither ever waits for the other.
    _Atomic unsigned put, got, dropped;
    struct { uint16_t n; uint8_t b[VAU_MAX_PKT]; } q[QUEUE];
    video_in in;
    uint8_t sealed[CAMERA_FRAME_MAX], plain[CAMERA_FRAME_MAX];
    char user[VAU_ID];
    uint32_t ssrc, rtx;
    camera_sink sink;
    DAVEDecryptorHandle dec;
    int shut; // the last one could not be opened
    camera_size size; // the thread's; `wish` is what others see of it
    unsigned step_shown, step_refused; // since that size was asked for
    uint8_t head[48]; // the parameter set of the last whole picture that was described, and whether that one opened
    size_t head_n;
    int head_opened;
    unsigned told;
    int why; // the decryptor's last answer
    int turn, noted; // the turn last logged; the header notes were logged
    uint32_t dims[2]; // the size of the pictures that open now
    unsigned step_frames; // since the last line in the log, and their bytes
    size_t step_bytes;
    unsigned opened, bad_seal, refused, unkeyed, frames, asked;
} room;

static pthread_mutex_t life = PTHREAD_MUTEX_INITIALIZER, lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char user[VAU_ID]; uint32_t ssrc, rtx; } people[PEOPLE];
static room *open_;       // life; the engine reaches it only between vau_video(take) and vau_video(NULL)
static pthread_t thread_; // life
static char watched[VAU_ID]; // lock; "" when nothing is watched any more
static uint32_t watched_ssrc;
static int wish; // lock
static _Atomic int ask_key;

static int64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// ---- who has a camera ---------------------------------------------------------------

static void unwatch_locked(void)
{
    watched[0] = 0;
    watched_ssrc = 0;
}

void camera_numbers(const char *user, uint32_t ssrc, uint32_t rtx)
{
    if (!user || !*user || strlen(user) >= VAU_ID)
        return;
    pthread_mutex_lock(&lock);
    int at = -1, empty = -1;
    for (int i = 0; i < PEOPLE; i++)
        if (!strcmp(people[i].user, user))
            at = i;
        else if (!people[i].user[0] && empty < 0)
            empty = i;
    if (at < 0 && ssrc)
        at = empty;
    if (at >= 0) {
        // The same person with other numbers is another picture too: what is open ends.
        if (!strcmp(watched, user) && watched_ssrc != ssrc)
            unwatch_locked();
        memset(&people[at], 0, sizeof people[at]);
        if (ssrc) {
            snprintf(people[at].user, VAU_ID, "%s", user);
            people[at].ssrc = ssrc;
            people[at].rtx = rtx;
        }
    }
    pthread_mutex_unlock(&lock);
}

void camera_forget_all(void)
{
    pthread_mutex_lock(&lock);
    memset(people, 0, sizeof people);
    unwatch_locked();
    pthread_mutex_unlock(&lock);
}

static int find_locked(const char *user)
{
    for (int i = 0; user && *user && i < PEOPLE; i++)
        if (!strcmp(people[i].user, user))
            return i;
    return -1;
}

int camera_on(const char *user)
{
    pthread_mutex_lock(&lock);
    const int on = find_locked(user) >= 0;
    pthread_mutex_unlock(&lock);
    return on;
}

uint32_t camera_watched(char user[VAU_ID])
{
    pthread_mutex_lock(&lock);
    if (user)
        memcpy(user, watched, VAU_ID);
    const uint32_t ssrc = watched_ssrc;
    pthread_mutex_unlock(&lock);
    return ssrc;
}

uint32_t camera_wanted(int *size)
{
    pthread_mutex_lock(&lock);
    const uint32_t ssrc = watched_ssrc;
    *size = ssrc ? wish : 0;
    pthread_mutex_unlock(&lock);
    return ssrc;
}

int camera_smaller(camera_size *s, int opened, int64_t now)
{
    if (opened) {
        s->refused = 0;
        return 0;
    }
    s->steady = 0;
    if (!s->refused++)
        s->since = now;
    if (s->refused < 3 || now - s->since < 2500 || s->wish <= 30)
        return 0;
    s->wish = s->wish > CAMERA_WISH ? CAMERA_WISH : s->wish > 50 ? 50 : 30;
    s->refused = 0;
    return 1;
}

int camera_larger(camera_size *s, int64_t now)
{
    if (!s->steady)
        s->steady = now;
    if (s->tried || s->wish != CAMERA_WISH || now - s->steady < 20000)
        return 0;
    s->wish = 100;
    s->tried = 1;
    return 1;
}

int camera_stuck(camera_size *s, int64_t seen, int64_t now)
{
    if (s->wish <= CAMERA_WISH || now - seen < 4000)
        return 0;
    s->wish = CAMERA_WISH;
    s->refused = 0;
    return 1;
}

void camera_ask(void) { atomic_store(&ask_key, 1); }

// ---- its packets -----------------------------------------------------------------------

static void take(const uint8_t *pkt, size_t n) // the engine's thread, its lock held
{
    room *r = open_;
    const unsigned put = atomic_load_explicit(&r->put, memory_order_relaxed);
    if (n > sizeof r->q[0].b || put - atomic_load_explicit(&r->got, memory_order_acquire) == QUEUE) {
        atomic_fetch_add_explicit(&r->dropped, 1, memory_order_relaxed);
        return;
    }
    memcpy(r->q[put % QUEUE].b, pkt, n);
    r->q[put % QUEUE].n = (uint16_t)n;
    atomic_store_explicit(&r->put, put + 1, memory_order_release);
}

static void packet(room *r, const vau_line *line, const uint8_t *in, size_t n, int64_t now)
{
    // The number stands in the clear part: other people's cameras cost nothing.
    const uint32_t ssrc = (uint32_t)in[8] << 24 | (uint32_t)in[9] << 16 | (uint32_t)in[10] << 8 | in[11];
    const int pt = in[1] & 0x7f, rtx = r->rtx && ssrc == r->rtx && pt == PT_H264_RTX;
    if (!rtx && (ssrc != r->ssrc || pt != PT_H264))
        return;
    uint8_t plain[VAU_MAX_PKT];
    const size_t m = voice_gcm_open(line->key, in, n, plain, sizeof plain);
    if (!m) {
        r->bad_seal++;
        return;
    }
    r->opened++;
    video_in_put(&r->in, r->ssrc, plain, m, rtx, now);
}

static uint32_t uleb(const uint8_t *p, size_t n, size_t *at)
{
    uint32_t v = 0;
    for (int shift = 0; *at < n && shift < 32; shift += 7) {
        const uint8_t b = p[(*at)++];
        v |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80))
            return v;
    }
    *at = n + 1; // cut short
    return 0;
}

// How we put a picture together, its parameter sets, and what the seal at its end says: the sender's counter and the ranges left
// readable. Nothing else of it: some senders do not encrypt, and then every other byte is the picture itself.
static void describe(const char *what, const uint8_t *p, size_t n)
{
    char line[400];
    size_t at = 0, pos = 0, len;
    const uint8_t *nal;
    for (int i = 0; i < 12 && at < sizeof line - 24 && (nal = h264_next_nal(p, n, &pos, &len)) && len; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d@%zu+%zu", nal[0] & 31, (size_t)(nal - p), len);
    LOG("camera: %s, %zu bytes:%s", what, n, at ? line : " no parts");
    pos = at = 0;
    for (int i = 0; i < 4 && (nal = h264_next_nal(p, n, &pos, &len)) && len; i++) {
        for (size_t k = 0; ((nal[0] & 31) == 7 || (nal[0] & 31) == 8) && k < len && k < 48; k++)
            at += (size_t)snprintf(line + at, sizeof line - at, "%s%02x", k ? "" : " ", nal[k]);
    }
    LOG("camera: %s, parameters%s", what, at ? line : " none");
    // tag (8), counter, ranges (start and length), the size of all this, 0xfafa
    const size_t tail = n > 11 && p[n - 1] == 0xfa && p[n - 2] == 0xfa ? p[n - 3] : 0, end = n - 3;
    if (tail < 12 || tail > n) {
        LOG("camera: %s, no seal", what);
        return;
    }
    pos = n - tail + 8;
    const uint32_t counter = uleb(p, end, &pos);
    if (pos > end) {
        LOG("camera: %s, no seal", what);
        return;
    }
    uint32_t last = 0;
    for (at = 0, line[0] = 0; pos < end && at < sizeof line - 24;) {
        const uint32_t from = uleb(p, end, &pos), size = uleb(p, end, &pos);
        if (pos > end || from < last || size > n || from > n - size) {
            LOG("camera: %s, no seal", what);
            return;
        }
        last = from + size;
        at += (size_t)snprintf(line + at, sizeof line - at, " %u+%u", from, size);
    }
    LOG("camera: %s, counter %u, readable%s", what, counter, line);
}

static size_t unseal(room *r, size_t n)
{
    size_t got = 0;
    r->why = daveDecryptorDecrypt(r->dec, DAVE_MEDIA_TYPE_VIDEO, r->sealed, n, r->plain, sizeof r->plain, &got);
    return r->why == DAVE_DECRYPTOR_RESULT_CODE_SUCCESS ? got : 0;
}

// Chromium's parameter set ends with a zero too many at some sizes (960x540, 640x360). The seal covers it, so a picture that
// lost it on the way is refused. ponytail: a guess, to be kept or taken out after the first call that logs one of the two.
static size_t unseal_with_zero(room *r, size_t n)
{
    size_t pos = 0, len;
    const uint8_t *nal = h264_next_nal(r->sealed, n, &pos, &len);
    if (!nal || !len || (nal[0] & 31) != 7 || n >= sizeof r->sealed)
        return 0;
    uint8_t *end = r->sealed + (nal - r->sealed) + len;
    memmove(end + 1, end, n - (size_t)(end - r->sealed));
    *end = 0;
    return unseal(r, n + 1);
}

// 1 for a whole picture unlike the last one described: another parameter set (its size stands in it), or the first that
// opened or was refused after the other kind. So the log shows at which size it begins.
static int is_new(room *r, size_t n, int opened)
{
    size_t pos = 0, len;
    const uint8_t *nal = h264_next_nal(r->sealed, n, &pos, &len);
    if (!nal || !len || (nal[0] & 31) != 7)
        return 0;
    if (len > sizeof r->head)
        len = sizeof r->head;
    if ((r->told && opened == r->head_opened && len == r->head_n && !memcmp(nal, r->head, len)) || r->told >= 24)
        return 0;
    memcpy(r->head, nal, r->head_n = len);
    r->head_opened = opened;
    r->told++;
    return 1;
}

static void step_done(const room *r)
{
    LOG("camera: with %d asked for: %u shown, %u refused", r->size.wish, r->step_shown, r->step_refused);
}

static void take_size(room *r, camera_size next)
{
    step_done(r);
    r->step_shown = r->step_refused = r->told = 0; // each size is described anew; there are at most four steps
    pthread_mutex_lock(&lock);
    if (watched_ssrc == r->ssrc && !strcmp(watched, r->user))
        wish = next.wish; // the voice thread says it
    pthread_mutex_unlock(&lock);
    LOG("camera: a %s picture is asked for, %d", next.wish < r->size.wish ? "smaller" : "larger", next.wish);
}

static void log_notes(const uint16_t notes[VRX_NOTES])
{
    char line[VRX_NOTES * 8 + 1] = "";
    for (size_t i = 0, at = 0; i < VRX_NOTES && notes[i]; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d+%d", notes[i] >> 8, notes[i] & 255);
    LOG("camera: header notes%s", line[0] ? line : " none");
}

// 0 when nobody wants them any more. fresh: the key belongs to the group as it is now.
static int pictures(room *r, const vau_line *line, int keyed, int fresh, int64_t now)
{
    uint32_t ts;
    int key;
    for (size_t n; (n = video_rx_get(&r->in.rx, r->sealed, sizeof r->sealed, &ts, &key, now)) > 0;) {
        size_t got = 0;
        int counts = 1; // as opened or refused
        if (key && !r->noted++)
            log_notes(r->in.rx.notes);
        // Also without DAVE (version 0): during the change both kinds arrive, and the decryptor tells them apart.
        if (!keyed && line->dave_version > 0)
            r->unkeyed++, counts = 0;
        else if (!(got = unseal(r, n))) {
            const int tell = (key && is_new(r, n, 0)) | (r->refused < 6);
            r->refused++;
            if (tell) {
                describe("refused", r->sealed, n);
                LOG("camera: refused: %d asked for, %d packets, reason %d", r->size.wish, r->in.rx.last_packets, r->why);
            }
            if (key && (got = unseal_with_zero(r, n)) && tell)
                LOG("camera: opens with a zero after the parameter set");
        } else if (key && is_new(r, n, 1)) {
            describe("opened", r->sealed, n);
            LOG("camera: opened: %d asked for, %d packets", r->size.wish, r->in.rx.last_packets);
        }
        r->shut = !got;
        if (counts)
            *(got ? &r->step_shown : &r->step_refused) += 1;
        camera_size next = r->size;
        if (!got)
            next.steady = 0; // also one that does not count as too large
        if ((counts && (fresh || got) && camera_smaller(&next, got > 0, now)) || (got && camera_larger(&next, now)))
            take_size(r, next);
        r->size = next;
        if (!got || got > sizeof r->plain) {
            video_rx_broken(&r->in.rx);
            continue;
        }
        if (!r->frames++)
            LOG("camera: first picture");
        r->step_frames++;
        r->step_bytes += n;
        size_t pos = 0, len;
        const uint8_t *nal = key ? h264_next_nal(r->plain, got, &pos, &len) : NULL;
        if (nal && len && (nal[0] & 31) == 7)
            h264_shown_size(nal, len, r->dims);
        video_in_good(&r->in, now);
        if (r->turn != r->in.rx.turn) {
            r->turn = r->in.rx.turn;
            LOG("camera: the picture is to be turned by %d degrees", r->turn * 90);
        }
        if (!r->sink(r->plain, got, ts, key, r->turn))
            return 0;
    }
    return 1;
}

static void *camera_main(void *arg)
{
    room *r = arg;
    vau_line line = {0};
    int keyed = 0, blind = 0, fresh = 0; // fresh: the key belongs to the group as it is now
    int64_t next_key = 0, next_log = mono_ms() + 5000;
    video_in_init(&r->in, VRX_H264, mono_ms());
    for (;;) {
        const int64_t now = mono_ms();
        pthread_mutex_lock(&lock);
        const int on = watched_ssrc == r->ssrc && !strcmp(watched, r->user);
        pthread_mutex_unlock(&lock);
        blind = on && now - r->in.seen_ms > CAMERA_LOST_MS;
        if (!on || blind)
            break;
        vau_line is;
        vau_line_now(&is);
        if (is.number != line.number) { // the connection was taken up again: go on from a whole picture
            const int64_t seen = r->in.seen_ms;
            video_in_init(&r->in, VRX_H264, now);
            r->in.seen_ms = seen;
            fresh = 0;
        }
        if (is.keys != line.keys || is.dave_version != line.dave_version)
            fresh = 0;
        if (!fresh)
            r->size.refused = 0; // a picture sealed for the group before or after says nothing about its size
        line = is;
        if (!fresh && line.number && now >= next_key) {
            daveDecryptorTransitionToPassthroughMode(r->dec, line.dave_version <= 0);
            fresh = line.dave_version <= 0 || vau_video_key(r->user, r->dec);
            keyed |= fresh && line.dave_version > 0;
            next_key = now + 100;
        }
        unsigned got = atomic_load_explicit(&r->got, memory_order_relaxed);
        const unsigned put = atomic_load_explicit(&r->put, memory_order_acquire);
        for (; got != put; got++) {
            if (line.number)
                packet(r, &line, r->q[got % QUEUE].b, r->q[got % QUEUE].n, now);
            atomic_store_explicit(&r->got, got + 1, memory_order_release);
        }
        if (!pictures(r, &line, keyed, fresh, now))
            break;
        camera_size next = r->size;
        if (camera_stuck(&next, r->in.seen_ms, now))
            take_size(r, next);
        r->size = next;
        if (atomic_exchange(&ask_key, 0))
            video_rx_broken(&r->in.rx);
        uint8_t rtcp[VIN_ASK_MAX];
        const size_t m = line.number ? video_in_ask(&r->in, line.ssrc, rtcp, sizeof rtcp, now) : 0;
        if (m)
            r->asked += (unsigned)vau_send_rtcp(line.number, rtcp, m);
        if (now >= next_log) {
            const vrx_counts *v = &r->in.rx.n;
            const int64_t ms = now - next_log + 5000; // a small picture made large, or few bits for it?
            LOG("camera: %ux%u, %u kbit/s, %.1f pictures/s, %d asked for", r->dims[0], r->dims[1], (unsigned)(r->step_bytes * 8 / (size_t)ms),
                r->step_frames * 1000.0 / (double)ms, r->size.wish);
            r->step_frames = 0, r->step_bytes = 0;
            LOG("camera: %u pictures, %u keyframes; packets %u opened, %u twice, %u not ours, %u had no room; asked again %u, repaired %u, too late %u, "
                "given up %u, broken %u; DAVE refused %u, no key yet %u; sent %u reports, %u keyframe requests",
                r->frames, v->keyframes, r->opened, v->twice, r->bad_seal, atomic_load(&r->dropped), v->asked, v->repaired, v->repaired_late, v->given_up,
                v->bad_frames, r->refused, r->unkeyed, r->asked, r->in.plis);
            next_log = now + 5000;
        }
        usleep(5000);
    }
    pthread_mutex_lock(&lock);
    if (watched_ssrc == r->ssrc && !strcmp(watched, r->user)) // it ended here, not by anybody's word
        unwatch_locked();
    pthread_mutex_unlock(&lock);
    vau_video(NULL); // the memory waits for the next open or close, the packets need not
    r->sink(NULL, 0, 0, blind && r->shut ? CAMERA_SEALED : blind, 0);
    step_done(r);
    LOG("camera: closed after %u pictures", r->frames);
    return NULL;
}

// ---- open and close ------------------------------------------------------------------

// life held.
static void close_locked(void)
{
    if (!open_)
        return;
    pthread_mutex_lock(&lock);
    unwatch_locked();
    pthread_mutex_unlock(&lock);
    vau_video(NULL); // the engine's thread is out of take() now
    pthread_join(thread_, NULL);
    daveDecryptorDestroy(open_->dec);
    free(open_);
    open_ = NULL;
}

void camera_stop(void)
{
    pthread_mutex_lock(&life);
    close_locked();
    pthread_mutex_unlock(&life);
}

void camera_tidy(void)
{
    pthread_mutex_lock(&life);
    if (!camera_watched(NULL))
        close_locked();
    pthread_mutex_unlock(&life);
}

int camera_watch(const char *user, camera_sink sink)
{
    pthread_mutex_lock(&life);
    close_locked();
    room *r = camera_on(user) ? calloc(1, sizeof *r) : NULL;
    int ok = r && (r->dec = daveDecryptorCreate()) != NULL;
    if (ok) {
        r->sink = sink;
        snprintf(r->user, sizeof r->user, "%s", user);
        r->size.wish = CAMERA_WISH;
        atomic_store(&ask_key, 0);
        pthread_mutex_lock(&lock);
        const int at = find_locked(user); // it may have gone off meanwhile
        if ((ok = at >= 0)) {
            r->ssrc = watched_ssrc = people[at].ssrc;
            wish = CAMERA_WISH;
            r->rtx = people[at].rtx;
            snprintf(watched, sizeof watched, "%s", user);
        }
        pthread_mutex_unlock(&lock);
    }
    if (ok) {
        open_ = r;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 256 * 1024);
        vau_video(take); // before the thread, which may end at once and take it back
        ok = pthread_create(&thread_, &a, camera_main, r) == 0;
        pthread_attr_destroy(&a);
        if (ok) {
            LOG("camera: opened");
        } else {
            vau_video(NULL);
            open_ = NULL;
            pthread_mutex_lock(&lock);
            unwatch_locked();
            pthread_mutex_unlock(&lock);
        }
    }
    if (!ok && r) {
        if (r->dec)
            daveDecryptorDestroy(r->dec);
        free(r);
    }
    pthread_mutex_unlock(&life);
    return ok;
}
