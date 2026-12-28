// SPDX-License-Identifier: AGPL-3.0-or-later
// camera.h. The sound engine hands every packet of the call to one reader, which opens each once, tells Discord's server
// when it arrived, and gives each open camera (a room, with a thread of its own) the packets of its picture.
// Locks, in this order: `life` (open and close, held while a thread is joined), `gate` (which rooms the reader feeds,
// together with the vau_video call that goes with it), the engine's own lock. `lock` (who has a camera, what is watched)
// may be taken under `life`, and nothing is taken while it is held. take() runs under the engine's lock and takes none of
// these. Neither the reader nor a camera's thread takes `life`.
#include "camera.h"
#include "arrivals.h"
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
    // One writer (the reader's thread) and one reader (ours); neither ever waits for the other. Opened packets.
    _Atomic unsigned put, got, dropped;
    struct { uint16_t n; unsigned line; uint8_t b[VAU_MAX_PKT]; } q[QUEUE];
    video_in in;
    uint8_t sealed[CAMERA_FRAME_MAX], plain[CAMERA_FRAME_MAX];
    int slot;
    char user[VAU_ID];
    uint32_t ssrc, rtx; // as long as the room lives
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
    unsigned opened, refused, unkeyed, frames, asked;
} room;

typedef struct {
    // One writer (the engine's thread) and one reader (ours), as above. Still sealed.
    _Atomic unsigned put, got, dropped;
    struct { uint16_t n; uint8_t gap; unsigned line; int64_t at; uint8_t b[VAU_MAX_PKT]; } q[QUEUE];
    uint8_t gap; // the writer's: some were thrown away since the last one it put here
    _Atomic int stop;
    pthread_t thread;
    unsigned bad_seal;
} reader;

static pthread_mutex_t life = PTHREAD_MUTEX_INITIALIZER, gate = PTHREAD_MUTEX_INITIALIZER, lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char user[VAU_ID]; uint32_t ssrc, rtx; } people[PEOPLE];
static room *open_[CAMERAS];         // life
static pthread_t thread_[CAMERAS];   // life
static room *fed[CAMERAS];           // gate
static reader *reader_;              // life; take() reaches it only between vau_video(take) and vau_video(NULL)
static arrivals came; // the reader's; outlives it, because the same connection goes on with the same count of reports
static int beside; // lock; a stream is watched too
static _Atomic int ended; // a room's thread is through: its memory waits
static char watched[CAMERAS][VAU_ID]; // lock; "" when nothing is watched any more
static uint32_t watched_ssrc[CAMERAS];
static int wish[CAMERAS]; // lock
static _Atomic int ask_key[CAMERAS];

static int64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// ---- who has a camera ---------------------------------------------------------------

static void unwatch_locked(int slot)
{
    watched[slot][0] = 0;
    watched_ssrc[slot] = 0;
}

static int watched_locked(const room *r) // this room's picture is still asked for
{
    return watched_ssrc[r->slot] == r->ssrc && !strcmp(watched[r->slot], r->user);
}

static int alone_locked(int slot) // nothing else is watched: this picture is the large one
{
    if (beside)
        return 0;
    for (int i = 0; i < CAMERAS; i++)
        if (i != slot && watched_ssrc[i])
            return 0;
    return 1;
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
        for (int i = 0; i < CAMERAS; i++)
            if (!strcmp(watched[i], user) && watched_ssrc[i] != ssrc)
                unwatch_locked(i);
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
    for (int i = 0; i < CAMERAS; i++)
        unwatch_locked(i);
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

uint32_t camera_watched(int slot, char user[VAU_ID])
{
    pthread_mutex_lock(&lock);
    if (user)
        memcpy(user, watched[slot], VAU_ID);
    const uint32_t ssrc = watched_ssrc[slot];
    pthread_mutex_unlock(&lock);
    return ssrc;
}

int camera_wanted(camera_want out[CAMERAS])
{
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < CAMERAS; i++)
        if (watched_ssrc[i])
            out[n++] = (camera_want){watched_ssrc[i], wish[i]};
    if (n == 2 && out[0].ssrc > out[1].ssrc) { // by number: the same two in other places are nothing new to say
        const camera_want first = out[0];
        out[0] = out[1], out[1] = first;
    }
    pthread_mutex_unlock(&lock);
    return n;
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
    s->tried |= s->wish > CAMERA_WISH;
    s->wish = s->wish > CAMERA_WISH ? CAMERA_WISH : s->wish > 50 ? 50 : 30;
    s->refused = 0;
    return 1;
}

int camera_larger(camera_size *s, int64_t now)
{
    if (!s->steady)
        s->steady = now;
    if (s->tried || s->wish != CAMERA_WISH || now - s->steady < 5000)
        return 0;
    s->wish = CAMERA_LARGE;
    return 1;
}

int camera_stuck(camera_size *s, int64_t seen, int64_t now)
{
    if (s->wish <= CAMERA_WISH || now - seen < 4000)
        return 0;
    s->wish = CAMERA_WISH;
    s->refused = 0;
    s->tried = 1;
    return 1;
}

int camera_shared(camera_size *s)
{
    if (s->wish <= CAMERA_WISH)
        return 0;
    s->wish = CAMERA_WISH;
    s->refused = 0;
    s->steady = 0;
    return 1;
}

static void share_locked(void) // the largest is for one alone; its thread does the rest
{
    for (int i = 0; i < CAMERAS; i++)
        if (wish[i] > CAMERA_WISH)
            wish[i] = CAMERA_WISH;
}

void camera_beside_stream(int on)
{
    pthread_mutex_lock(&lock);
    beside = on;
    if (on)
        share_locked();
    pthread_mutex_unlock(&lock);
}

void camera_ask(int slot) { atomic_store(&ask_key[slot], 1); }

// ---- its packets -----------------------------------------------------------------------

static uint32_t ssrc_of(const uint8_t *rtp)
{
    return (uint32_t)rtp[8] << 24 | (uint32_t)rtp[9] << 16 | (uint32_t)rtp[10] << 8 | rtp[11];
}

static void queue(room *r, const uint8_t *pkt, size_t n, unsigned line)
{
    const unsigned put = atomic_load_explicit(&r->put, memory_order_relaxed);
    if (n > sizeof r->q[0].b || put - atomic_load_explicit(&r->got, memory_order_acquire) == QUEUE) {
        atomic_fetch_add_explicit(&r->dropped, 1, memory_order_relaxed);
        return;
    }
    memcpy(r->q[put % QUEUE].b, pkt, n);
    r->q[put % QUEUE].n = (uint16_t)n;
    r->q[put % QUEUE].line = line;
    atomic_store_explicit(&r->put, put + 1, memory_order_release);
}

static void take(const uint8_t *pkt, size_t n, int64_t at, unsigned line) // the engine's thread, its lock held
{
    reader *r = reader_;
    const unsigned put = atomic_load_explicit(&r->put, memory_order_relaxed);
    if (n > sizeof r->q[0].b || put - atomic_load_explicit(&r->got, memory_order_acquire) == QUEUE) {
        atomic_fetch_add_explicit(&r->dropped, 1, memory_order_relaxed);
        r->gap = 1;
        return;
    }
    memcpy(r->q[put % QUEUE].b, pkt, n);
    r->q[put % QUEUE].n = (uint16_t)n;
    r->q[put % QUEUE].at = at;
    r->q[put % QUEUE].line = line;
    r->q[put % QUEUE].gap = r->gap;
    r->gap = 0;
    atomic_store_explicit(&r->put, put + 1, memory_order_release);
}

// The room that is fed in this slot from here on, NULL: none. When it returns nobody writes into the one that was there.
// The engine goes on while another camera is open, which so misses nothing.
static void feed(int slot, room *r)
{
    pthread_mutex_lock(&gate);
    fed[slot] = r;
    int any = 0;
    for (int i = 0; i < CAMERAS; i++)
        any |= fed[i] != NULL;
    vau_video(any ? take : NULL);
    if (!any && reader_) // nobody is in take() now; what comes until a room is fed again is not lost, only not counted
        reader_->gap = 1;
    pthread_mutex_unlock(&gate);
}

// One packet for the reader, `gate` held. Each goes to the camera it is of and nowhere else, so a burst for one cannot fill
// the other's queue.
static void read_packet(reader *r, const vau_line *line, const uint8_t *in, size_t n, int64_t at)
{
    uint8_t plain[VAU_MAX_PKT];
    const size_t m = voice_gcm_open(line->key, in, n, plain, sizeof plain);
    if (!m) {
        r->bad_seal++;
        return;
    }
    // Voices and others' pictures too: the server has one count for all, and one left out would look lost.
    const int number = arrivals_number(plain, m);
    if (number >= 0 && at)
        arrivals_put(&came, (uint16_t)number, at);
    else if (number >= 0)
        came.on = 0; // no time is made up for it: the reports go on behind it
    const uint32_t ssrc = ssrc_of(plain);
    const int pt = plain[1] & 0x7f;
    for (int i = 0; i < CAMERAS; i++) {
        room *to = fed[i];
        if (to && ((ssrc == to->ssrc && pt == PT_H264) || (to->rtx && ssrc == to->rtx && pt == PT_H264_RTX)))
            queue(to, plain, m, line->number);
    }
}

static void *reader_main(void *arg)
{
    reader *r = arg;
    vau_line line = {0};
    int64_t next_log = mono_ms() + 5000;
    came.on = 0; // nobody counted until now
    while (!atomic_load(&r->stop)) {
        vau_line is;
        vau_line_now(&is);
        if (is.number != line.number)
            came.on = 0;
        line = is;
        uint32_t about = 0; // the report has to name a picture; which one does not matter
        pthread_mutex_lock(&gate);
        for (int i = 0; i < CAMERAS; i++)
            if (fed[i])
                about = fed[i]->ssrc;
        unsigned got = atomic_load_explicit(&r->got, memory_order_relaxed);
        const unsigned put = atomic_load_explicit(&r->put, memory_order_acquire);
        for (; got != put; got++) {
            const int other = (int)(r->q[got % QUEUE].line - line.number);
            if (other > 0) // the connection changed just now: its packets wait for its key
                break;
            if (r->q[got % QUEUE].gap) // we had no room for some: that is no loss on the line, and none is reported
                came.on = 0;
            if (line.number && !other)
                read_packet(r, &line, r->q[got % QUEUE].b, r->q[got % QUEUE].n, r->q[got % QUEUE].at);
            atomic_store_explicit(&r->got, got + 1, memory_order_release);
        }
        pthread_mutex_unlock(&gate);
        uint8_t report[ARRIVALS_MAX];
        const int64_t next = came.next;
        const uint8_t count = came.count;
        const size_t n = line.number && about ? arrivals_report(&came, line.ssrc, about, report, sizeof report, mono_ms() * 1000) : 0;
        if (n && !vau_send_rtcp(line.number, report, n))
            came.next = next, came.count = count; // it did not go out: the next one tells it
        const int64_t now = mono_ms();
        if (now >= next_log) {
            LOG("cameras: %u arrival reports for %u packets, %u of them missing; %u with the system's time, %u without; %u not ours, %u had no room",
                came.reports, came.told, came.missing, line.timed, line.untimed, r->bad_seal, atomic_load(&r->dropped));
            next_log = now + 5000;
        }
        usleep(5000);
    }
    return NULL;
}

// life held. The reader is there as long as a room is.
static int reader_start(void)
{
    if (reader_)
        return 1;
    reader *r = calloc(1, sizeof *r);
    if (!r)
        return 0;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256 * 1024);
    const int ok = pthread_create(&r->thread, &a, reader_main, r) == 0;
    pthread_attr_destroy(&a);
    if (ok)
        reader_ = r;
    else
        free(r);
    return ok;
}

static void reader_rest(void) // life held: ends it when no room is left
{
    for (int i = 0; i < CAMERAS; i++)
        if (open_[i])
            return;
    if (!reader_)
        return;
    atomic_store(&reader_->stop, 1);
    pthread_join(reader_->thread, NULL);
    free(reader_); // the last room's feed(NULL) took it from the engine
    reader_ = NULL;
}

static void packet(room *r, const uint8_t *plain, size_t n, int64_t now)
{
    r->opened++;
    video_in_put(&r->in, r->ssrc, plain, n, ssrc_of(plain) != r->ssrc, now);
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
static void describe(const room *r, const char *what, const uint8_t *p, size_t n)
{
    char line[400];
    size_t at = 0, pos = 0, len;
    const uint8_t *nal;
    for (int i = 0; i < 12 && at < sizeof line - 24 && (nal = h264_next_nal(p, n, &pos, &len)) && len; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d@%zu+%zu", nal[0] & 31, (size_t)(nal - p), len);
    LOG("camera %d: %s, %zu bytes:%s", r->slot + 1, what, n, at ? line : " no parts");
    pos = at = 0;
    for (int i = 0; i < 4 && (nal = h264_next_nal(p, n, &pos, &len)) && len; i++) {
        for (size_t k = 0; ((nal[0] & 31) == 7 || (nal[0] & 31) == 8) && k < len && k < 48; k++)
            at += (size_t)snprintf(line + at, sizeof line - at, "%s%02x", k ? "" : " ", nal[k]);
    }
    LOG("camera %d: %s, parameters%s", r->slot + 1, what, at ? line : " none");
    // tag (8), counter, ranges (start and length), the size of all this, 0xfafa
    const size_t tail = n > 11 && p[n - 1] == 0xfa && p[n - 2] == 0xfa ? p[n - 3] : 0, end = n - 3;
    if (tail < 12 || tail > n) {
        LOG("camera %d: %s, no seal", r->slot + 1, what);
        return;
    }
    pos = n - tail + 8;
    const uint32_t counter = uleb(p, end, &pos);
    if (pos > end) {
        LOG("camera %d: %s, no seal", r->slot + 1, what);
        return;
    }
    uint32_t last = 0;
    for (at = 0, line[0] = 0; pos < end && at < sizeof line - 24;) {
        const uint32_t from = uleb(p, end, &pos), size = uleb(p, end, &pos);
        if (pos > end || from < last || size > n || from > n - size) {
            LOG("camera %d: %s, no seal", r->slot + 1, what);
            return;
        }
        last = from + size;
        at += (size_t)snprintf(line + at, sizeof line - at, " %u+%u", from, size);
    }
    LOG("camera %d: %s, counter %u, readable%s", r->slot + 1, what, counter, line);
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
    LOG("camera %d: with %d asked for: %u shown, %u refused", r->slot + 1, r->size.wish, r->step_shown, r->step_refused);
}

static void take_size(room *r, camera_size next)
{
    step_done(r);
    r->step_shown = r->step_refused = r->told = 0; // each size is described anew; there are at most four steps
    pthread_mutex_lock(&lock);
    if (watched_locked(r)) // the voice thread says it; the largest not if a second camera came just now
        wish[r->slot] = next.wish > CAMERA_WISH && !alone_locked(r->slot) ? CAMERA_WISH : next.wish;
    pthread_mutex_unlock(&lock);
    LOG("camera %d: a %s picture is asked for, %d", r->slot + 1, next.wish < r->size.wish ? "smaller" : "larger", next.wish);
}

static void log_notes(const room *r)
{
    const uint16_t *notes = r->in.rx.notes;
    char line[VRX_NOTES * 8 + 1] = "";
    for (size_t i = 0, at = 0; i < VRX_NOTES && notes[i]; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d+%d", notes[i] >> 8, notes[i] & 255);
    LOG("camera %d: header notes%s", r->slot + 1, line[0] ? line : " none");
}

// 0 when nobody wants them any more. fresh: the key belongs to the group as it is now.
static int pictures(room *r, const vau_line *line, int keyed, int fresh, int alone, int64_t now)
{
    uint32_t ts;
    int key;
    for (size_t n; (n = video_rx_get(&r->in.rx, r->sealed, sizeof r->sealed, &ts, &key, now)) > 0;) {
        size_t got = 0;
        int counts = 1; // as opened or refused
        if (key && !r->noted++)
            log_notes(r);
        // Also without DAVE (version 0): during the change both kinds arrive, and the decryptor tells them apart.
        if (!keyed && line->dave_version > 0)
            r->unkeyed++, counts = 0;
        else if (!(got = unseal(r, n))) {
            const int tell = (key && is_new(r, n, 0)) | (r->refused < 6);
            r->refused++;
            if (tell) {
                describe(r, "refused", r->sealed, n);
                LOG("camera %d: refused: %d asked for, %d packets, reason %d", r->slot + 1, r->size.wish, r->in.rx.last_packets, r->why);
            }
            if (key && (got = unseal_with_zero(r, n)) && tell)
                LOG("camera %d: opens with a zero after the parameter set", r->slot + 1);
        } else if (key && is_new(r, n, 1)) {
            describe(r, "opened", r->sealed, n);
            LOG("camera %d: opened: %d asked for, %d packets", r->slot + 1, r->size.wish, r->in.rx.last_packets);
        }
        r->shut = !got;
        if (counts)
            *(got ? &r->step_shown : &r->step_refused) += 1;
        camera_size next = r->size;
        if (!got)
            next.steady = 0; // also one that does not count as too large
        if ((counts && (fresh || got) && camera_smaller(&next, got > 0, now)) || (got && alone && camera_larger(&next, now)))
            take_size(r, next);
        r->size = next;
        if (!got || got > sizeof r->plain) {
            video_rx_broken(&r->in.rx);
            continue;
        }
        if (!r->frames++)
            LOG("camera %d: first picture", r->slot + 1);
        r->step_frames++;
        r->step_bytes += n;
        size_t pos = 0, len;
        const uint8_t *nal = key ? h264_next_nal(r->plain, got, &pos, &len) : NULL;
        if (nal && len && (nal[0] & 31) == 7)
            h264_shown_size(nal, len, r->dims);
        video_in_good(&r->in, now);
        if (r->turn != r->in.rx.turn) {
            r->turn = r->in.rx.turn;
            LOG("camera %d: the picture is to be turned by %d degrees", r->slot + 1, r->turn * 90);
        }
        if (!r->sink(r->slot, r->plain, got, ts, key, r->turn))
            return 0;
    }
    return 1;
}

static void *camera_main(void *arg)
{
    room *r = arg;
    vau_line line = {0};
    int keyed = 0, blind = 0, fresh = 0; // fresh: the key belongs to the group as it is now
    int64_t next_key = 0, next_log = mono_ms() + 5000, line_ms = 0; // since when this connection stands
    video_in_init(&r->in, VRX_H264, mono_ms());
    for (;;) {
        const int64_t now = mono_ms();
        pthread_mutex_lock(&lock);
        const int on = watched_locked(r), alone = alone_locked(r->slot), large = wish[r->slot] > CAMERA_WISH;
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
            line_ms = now;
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
            const int other = (int)(r->q[got % QUEUE].line - line.number);
            if (other > 0) // the reader saw the new connection first: go round once more
                break;
            if (line.number && !other)
                packet(r, r->q[got % QUEUE].b, r->q[got % QUEUE].n, now);
            atomic_store_explicit(&r->got, got + 1, memory_order_release);
        }
        if (!alone)
            r->size.steady = 0;
        camera_size next = r->size;
        if (!large && camera_shared(&next)) { // a second camera or a stream was opened meanwhile
            take_size(r, next);
            r->size = next;
        }
        if (!pictures(r, &line, keyed, fresh, alone, now))
            break;
        next = r->size;
        if (line.number && camera_stuck(&next, r->in.seen_ms > line_ms ? r->in.seen_ms : line_ms, now)) // no connection says nothing about the size
            take_size(r, next);
        r->size = next;
        if (atomic_exchange(&ask_key[r->slot], 0))
            video_rx_broken(&r->in.rx);
        uint8_t rtcp[VIN_ASK_MAX];
        const size_t m = line.number ? video_in_ask(&r->in, line.ssrc, rtcp, sizeof rtcp, now) : 0;
        if (m)
            r->asked += (unsigned)vau_send_rtcp(line.number, rtcp, m);
        if (now >= next_log) {
            const vrx_counts *v = &r->in.rx.n;
            const int64_t ms = now - next_log + 5000; // a small picture made large, or few bits for it?
            LOG("camera %d: %ux%u, %u kbit/s, %.1f pictures/s, %d asked for", r->slot + 1, r->dims[0], r->dims[1], (unsigned)(r->step_bytes * 8 / (size_t)ms),
                r->step_frames * 1000.0 / (double)ms, r->size.wish);
            r->step_frames = 0, r->step_bytes = 0;
            LOG("camera %d: %u pictures, %u keyframes; packets %u, %u twice, %u had no room; asked again %u, repaired %u, too late %u, "
                "given up %u, broken %u; DAVE refused %u, no key yet %u; sent %u reports, %u keyframe requests",
                r->slot + 1, r->frames, v->keyframes, r->opened, v->twice, atomic_load(&r->dropped), v->asked, v->repaired, v->repaired_late, v->given_up,
                v->bad_frames, r->refused, r->unkeyed, r->asked, r->in.plis);
            next_log = now + 5000;
        }
        usleep(5000);
    }
    pthread_mutex_lock(&lock);
    if (watched_locked(r)) // it ended here, not by anybody's word
        unwatch_locked(r->slot);
    pthread_mutex_unlock(&lock);
    feed(r->slot, NULL); // the memory waits for the next open or close, the packets need not
    r->sink(r->slot, NULL, 0, 0, blind && r->shut ? CAMERA_SEALED : blind, 0);
    step_done(r);
    LOG("camera %d: closed after %u pictures", r->slot + 1, r->frames);
    atomic_store(&ended, 1);
    return NULL;
}

// ---- open and close ------------------------------------------------------------------

// life held.
static void close_locked(int slot)
{
    if (!open_[slot])
        return;
    pthread_mutex_lock(&lock);
    unwatch_locked(slot);
    pthread_mutex_unlock(&lock);
    feed(slot, NULL);
    pthread_join(thread_[slot], NULL);
    daveDecryptorDestroy(open_[slot]->dec);
    free(open_[slot]);
    open_[slot] = NULL;
}

void camera_stop(int slot)
{
    pthread_mutex_lock(&life);
    close_locked(slot);
    reader_rest();
    pthread_mutex_unlock(&life);
}

int camera_ended(void) { return atomic_exchange(&ended, 0); }

void camera_tidy(void)
{
    pthread_mutex_lock(&life);
    for (int i = 0; i < CAMERAS; i++)
        if (!camera_watched(i, NULL))
            close_locked(i);
    reader_rest();
    pthread_mutex_unlock(&life);
}

int camera_watch(int slot, const char *user, camera_sink sink)
{
    pthread_mutex_lock(&life);
    close_locked(slot);
    room *r = camera_on(user) ? calloc(1, sizeof *r) : NULL;
    int ok = r && (r->dec = daveDecryptorCreate()) != NULL;
    if (ok) {
        r->slot = slot;
        r->sink = sink;
        snprintf(r->user, sizeof r->user, "%s", user);
        atomic_store(&ask_key[slot], 0);
        pthread_mutex_lock(&lock);
        const int at = find_locked(user); // it may have gone off meanwhile
        ok = at >= 0;
        for (int i = 0; i < CAMERAS; i++)
            ok = ok && strcmp(watched[i], user); // never the same person twice
        if (ok) {
            r->ssrc = watched_ssrc[slot] = people[at].ssrc;
            r->rtx = people[at].rtx;
            snprintf(watched[slot], VAU_ID, "%s", user);
            share_locked(); // both said in one go
            r->size.wish = wish[slot] = alone_locked(slot) ? CAMERA_LARGE : CAMERA_WISH;
        }
        pthread_mutex_unlock(&lock);
    }
    if (ok) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 256 * 1024);
        if ((ok = reader_start()))
            feed(slot, r); // before the thread, which may end at once and take it back
        ok = ok && pthread_create(&thread_[slot], &a, camera_main, r) == 0;
        pthread_attr_destroy(&a);
        if (ok) {
            open_[slot] = r;
            LOG("camera %d: opened", slot + 1);
        } else {
            feed(slot, NULL);
            pthread_mutex_lock(&lock);
            unwatch_locked(slot);
            pthread_mutex_unlock(&lock);
        }
    }
    if (!ok && r) {
        if (r->dec)
            daveDecryptorDestroy(r->dec);
        free(r);
    }
    reader_rest();
    pthread_mutex_unlock(&life);
    return ok;
}
