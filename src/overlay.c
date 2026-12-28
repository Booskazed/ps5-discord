// SPDX-License-Identifier: AGPL-3.0-or-later
#include "overlay.h"
#include "app_path.h"

#include <cJSON.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#ifdef __PROSPERO__
#include <poll.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "data_path_errors.h"
#include "broadcast.h"
#include "browser_auth.h"
#include "controller_voice.h"
#include "chat.h"
#include "headset.h"
#include "prefs.h"
#include "settings_model.h"
#include "stream.h"
#include "http.h"
#include "log.h"
#include "notify.h"
#include "overlay_paint.h"
#include "plain_letters.h"
#include "playing.h"
#include "text_picture.h"
#include "languages.h"
#include "png_circle.h"
#include "voice.h"
#include "voice_audio.h"
#include "voice_people.h"
#include "web.h"

// The overlay engine's data folder (overlay/src/core/protocol.hpp parent_dir).
#define OVERLAY_DIR "/data/dcord/overlay"
#define IDLE_LINE "3|x|o|0||0||||||" // state x: the core quit (the overlay goes inert)
// overlay/src/core/protocol.hpp Command, written by the overlay (Builder::send).
typedef struct {
    uint64_t signature, seq;
    char text[48];
} overlay_command;
#define OVERLAY_MAGIC 0x31434f504c564f44ULL
#define OVERLAY_TEXT_MAX 8192
// protocol.hpp Outbox (send.bin), written by the overlay (Builder::send_text).
typedef struct {
    uint64_t signature, seq;
    uint32_t len, reserved;
    char channel[24];
    char text[OVERLAY_TEXT_MAX];
} overlay_outbox;
#define MAX_PEOPLE 8
#define AVATAR_PX 128 // round PNGs in OVERLAY_DIR/av, scaled down by the overlay

// Copies at most n bytes of src, whole UTF-8 characters only; the line's separators (| , ~ ^ ;)
// and control characters become spaces.
static int put(char *out, int cap, int at, const char *src, int n)
{
    char plain[256]; // the console has no font for styled letters
    plain_letters(src, plain, sizeof plain);
    src = plain;
    int len = (int)strlen(src);
    if (len > n)
        len = n;
    if (at + len >= cap)
        len = cap - 1 - at;
    if (len < 0)
        return at;
    while (len > 0 && ((unsigned char)src[len] & 0xc0) == 0x80 && src[len] != 0)
        len--; // do not cut a character
    for (int i = 0; i < len; i++) {
        const char c = src[i];
        out[at++] = c == '|' || c == ',' || c == '~' || c == '^' || c == ';' || ((unsigned char)c < 0x20) ? ' ' : c;
    }
    out[at] = 0;
    return at;
}

static int sep(char *out, int cap, int at, char c)
{
    if (at + 1 < cap) {
        out[at++] = c;
        out[at] = 0;
    }
    return at;
}

// Whether the picture of a text the console has no letters for is ready (picture_ready). NULL: text only.
static int (*_Atomic text_picture)(const char *text, int style, const char *key);

static void plain_text(const char *src, char *out, size_t cap)
{
    plain_letters(src, out, cap);
    for (char *c = out; *c; c++)
        if ((unsigned char)*c < 0x20 || *c == 0x7f)
            *c = ' ';
}

// The name of a person's text's picture at out[at]; at itself when it stays text.
static int put_picture(char *out, int cap, int at, const char *src, int style)
{
    char plain[TEXT_PICTURE_BYTES + 1], key[TEXT_PICTURE_KEY];
    plain_text(src, plain, sizeof plain);
    if (text_picture && at + TEXT_PICTURE_KEY < cap && text_picture_key(plain, style, key) && text_picture(plain, style, key))
        at += snprintf(out + at, (size_t)(cap - at), "%c%s", TEXT_PICTURE_MARK, key);
    return at;
}

int overlay_glance_enabled(int mode, int talking)
{
    return mode == 2 || (mode == 1 && talking);
}

int overlay_line(char *line, int cap, char state, char me, int glance, const char *live, int viewers,
                 const char *call, const char *timer, const char *quality, const char *settings,
                 const overlay_headset *bt, const overlay_person *people, int count, const char *audio)
{
    if (cap <= 0)
        return 0;
    line[0] = 0;
    if (cap > 2048)
        cap = 2048; // the engine reads 2047 bytes at most
    const int audio_len = (int)strlen(audio);
    if (audio_len && audio_len + 1 >= cap)
        return 0;
    const int limit = cap - (audio_len ? audio_len + 1 : 0);
    // Build the fixed fields before checking space: never emit a partial field.
    char header[640];
    char *out = header;
    cap = sizeof header;
    int n, at = snprintf(out, (size_t)cap, "3|%c|%c|%d|", state, me, glance ? 1 : 0);
    at = put(out, cap, at, live, 16);
    at += snprintf(out + at, (size_t)(cap - at), "|%d|", viewers);
    n = put_picture(out, cap, at, call, TEXT_CALL);
    at = n > at ? n : put(out, cap, at, call, 63);
    at = sep(out, cap, at, '|');
    at = put(out, cap, at, timer, 12);
    at = sep(out, cap, at, '|');
    at = put(out, cap, at, quality, 24);
    at = sep(out, cap, at, '|');
    at = put(out, cap, at, settings, 80);
    at = sep(out, cap, at, '|');
    // The headset: on~connected address~address^name;... (paired ones, up to four)
    at += snprintf(out + at, (size_t)(cap - at), "%d~", bt->on);
    at = put(out, cap, at, bt->connected, 17);
    at = sep(out, cap, at, '~');
    for (int i = 0; i < bt->count && i < 4; i++) {
        if (i)
            at = sep(out, cap, at, ';');
        at = put(out, cap, at, bt->addr[i], 17);
        at = sep(out, cap, at, '^');
        at = put(out, cap, at, bt->name[i], 32);
    }
    at = sep(out, cap, at, '|');
    if (at >= limit)
        return 0;
    memcpy(line, header, (size_t)at + 1);
    out = line;
    cap = limit;
    int first = 1;
    for (int pass = 0; pass < 2; pass++) // talking first
        for (int i = 0; i < count; i++) {
            const overlay_person *p = people + i;
            if ((p->flag == 't') != (pass == 0))
                continue;
            char one[160];
            n = put(one, (int)sizeof one, 0, p->id, 23);
            n = sep(one, (int)sizeof one, n, '~');
            n = put(one, (int)sizeof one, n, p->avatar, 63);
            n = sep(one, (int)sizeof one, n, '~');
            const int name = n;
            n = put_picture(one, (int)sizeof one, n, p->name, TEXT_CARD);
            if (n == name)
                n = put(one, (int)sizeof one, n, p->name, 32);
            n = sep(one, (int)sizeof one, n, '~');
            n = sep(one, (int)sizeof one, n, p->flag);
            if (at + !first + n >= cap)
                goto done; // full: the rest do not fit
            if (!first)
                out[at++] = ',';
            memcpy(out + at, one, (size_t)n + 1);
            at += n;
            first = 0;
        }
done:
    if (audio_len) {
        out[at++] = '|';
        memcpy(out + at, audio, (size_t)audio_len + 1);
        at += audio_len;
    }
    return at;
}

// Your Discord status, a second letter in the "me" field ("3|c|od|..."): o, i(dle), d(nd) or
// n (invisible). The in-game overlay reads the first letter only; the Control Center menu both.
void overlay_own_status(char *line, int cap, char status)
{
    const int len = (int)strlen(line);
    if (!status || len < 5 || len + 2 > cap)
        return;
    memmove(line + 6, line + 5, (size_t)len - 4);
    line[5] = status;
}

// Trailing audio field: out_vid.out_pid.in_vid.in_pid;in:selected:choice.vid.pid~name,...;out:selected:...
// Names are UTF-8 bytes percent-escaped into ASCII; six options per direction.
// Choice 0 includes the effective device, up to 39 bytes; other names use up to 28.
int overlay_audio_field_policy(char *out, int cap, int controller, const char *bt_name, int bt_mic,
                               const usb_headset_device *usb, int count, int usb_policy, int speaker, int microphone,
                               int out_vid, int out_pid, int in_vid, int in_pid,
                               const char *output_owner, const char *input_owner)
{
    // parked: restore choice 2 and availability with core cv_usb_audio_enabled().
    controller = 0;
    if (speaker == 2) speaker = 1;
    if (microphone == 2) microphone = 1;
    if (cap < 32) { if (cap > 0) out[0] = 0; return 0; }
    int at = snprintf(out, (size_t)cap, "%d.%d.%d.%d", out_vid, out_pid, in_vid, in_pid);
    for (int input = 1; input >= 0; input--) {
        const int vid = input ? in_vid : out_vid, pid = input ? in_pid : out_pid;
        struct { int choice, vid, pid; const char *name; } options[6] = {{0, 0, 0, "Automatic"}};
        char automatic[40] = "Automatic", usb_name[32];
        const char *owner = input ? input_owner : output_owner;
        const char *active = NULL;
        if (owner && !strcmp(owner, "app")) active = "TV / Controller";
        else if (owner && (!strcmp(owner, "controller") || !strcmp(owner, "remote_play"))) active = "TV / Controller";
        else if (owner && !strcmp(owner, "bluetooth")) active = bt_name;
        else if (owner && !strcmp(owner, "usb_headset"))
            for (int i = 0; i < count; i++)
                if (input ? usb[i].active_in : usb[i].active_out) {
                    snprintf(usb_name, sizeof usb_name, "USB audio %04x:%04x", usb[i].vid, usb[i].pid);
                    active = usb[i].name[0] ? usb[i].name : usb_name;
                    break;
                }
        if (active && *active && (input ? microphone : speaker) == 0) { // only while Automatic is the choice
            int bytes = (int)strlen(active);
            if (bytes > 27) bytes = 27; // 39 bytes minus "Automatic (" and ')'.
            while (bytes && ((unsigned char)active[bytes] & 0xc0) == 0x80) bytes--;
            snprintf(automatic, sizeof automatic, "Automatic (%.*s)", bytes, active);
        }
        options[0].name = automatic;
        int n = 1, selected = 0;
        options[n].choice = 1; options[n++].name = "TV / Controller";
        if (bt_name && *bt_name && (!input || bt_mic)) {
            options[n].choice = 3; options[n++].name = bt_name;
        }
        if (controller) { options[n].choice = 2; options[n++].name = "USB controller"; }
        // Match app audio_devices.hpp USB policy filter: hide all when Off (3), and hide
        // PS5-held devices unless Always (1) or Manual (2).
        for (int pass = 0; pass < 2; pass++) // Keep the saved device visible within the six-option limit.
            for (int i = 0; i < count && n < 6; i++)
                if ((usb[i].vid == vid && usb[i].pid == pid) == (pass == 0) &&
                    (input ? usb[i].can_record : usb[i].can_play) &&
                    usb_policy != 3 && (!usb[i].kernel_driver_attached || usb_policy == 1 || usb_policy == 2)) {
                    options[n].choice = 4; options[n].vid = usb[i].vid; options[n].pid = usb[i].pid;
                    options[n++].name = usb[i].name[0] ? usb[i].name : "USB audio";
                }
        for (int i = 0; i < n; i++)
            if (options[i].choice == (input ? microphone : speaker) &&
                (options[i].choice != 4 || (options[i].vid == vid && options[i].pid == pid))) selected = i;
        char direction[720];
        int len = snprintf(direction, sizeof direction, ";%s:%d:", input ? "in" : "out", selected);
        for (int i = 0; i < n; i++) {
            len += snprintf(direction + len, sizeof direction - (size_t)len, "%s%d.%d.%d~",
                            i ? "," : "", options[i].choice, options[i].vid, options[i].pid);
            const unsigned char *name = (const unsigned char *)options[i].name;
            int bytes = (int)strlen(options[i].name);
            const int max_bytes = i == 0 ? 39 : 28;
            if (bytes > max_bytes) bytes = max_bytes;
            while (bytes && (name[bytes] & 0xc0) == 0x80) bytes--;
            for (int j = 0; j < bytes; j++) {
                const unsigned char c = name[j];
                if (c >= 0x20 && c < 0x7f && !strchr("%|;:,~", c)) direction[len++] = (char)c;
                else len += snprintf(direction + len, sizeof direction - (size_t)len, "%%%02X", c);
            }
            direction[len] = 0;
        }
        if (at + len >= cap) { out[0] = 0; return 0; }
        memcpy(out + at, direction, (size_t)len + 1);
        at += len;
    }
    return at;
}

int overlay_audio_field(char *out, int cap, int controller, const char *bt_name, int bt_mic,
                        const usb_headset_device *usb, int count, int speaker, int microphone, int out_vid, int out_pid, int in_vid, int in_pid,
                        const char *output_owner, const char *input_owner)
{
    return overlay_audio_field_policy(out, cap, controller, bt_name, bt_mic, usb, count, 0,
                                      speaker, microphone, out_vid, out_pid, in_vid, in_pid,
                                      output_owner, input_owner);
}

// Open without blocking or following symlinks, verify regular file, and read up to cap bytes.
// When exact_eof is non-zero, requires exactly cap bytes followed by EOF.
static int read_regular_file(const char *path, void *out, size_t cap, size_t *out_len, int exact_eof)
{
    if (out_len)
        *out_len = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    struct stat st;
    int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    size_t got = 0;
    unsigned char *dst = out;
    while (ok && got < cap) {
        ssize_t n = read(fd, dst + got, cap - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            ok = 0;
            break;
        }
        if (n == 0)
            break;
        got += (size_t)n;
    }
    if (ok && exact_eof) {
        unsigned char extra = 0;
        ssize_t n;
        do {
            n = read(fd, &extra, 1);
        } while (n < 0 && errno == EINTR);
        if (got != cap || n != 0)
            ok = 0;
    }
    close(fd);
    if (ok && out_len)
        *out_len = got;
    return ok;
}

uint64_t overlay_read_command(const char *path, char *text, size_t cap)
{
    if (!path || !text || cap == 0)
        return 0;
    overlay_command c;
    if (!read_regular_file(path, &c, sizeof c, NULL, 1) || c.signature != OVERLAY_MAGIC)
        return 0;
    const size_t n = strnlen(c.text, sizeof c.text);
    if (n >= sizeof c.text || n >= cap)
        return 0;
    memcpy(text, c.text, n + 1);
    return c.seq;
}

// "join <guild or 0> <channel>" fits cmd.bin even with two 20-digit ids.
int overlay_parse_join(const char *command, char guild[21], char channel[21])
{
    if (strncmp(command, "join ", 5)) return 0;
    const char *g = command + 5;
    size_t n = strspn(g, "0123456789");
    if (!n || n > 20 || (n > 1 && *g == '0') || g[n] != ' ') return 0;
    const char *c = g + n + 1;
    size_t m = strspn(c, "0123456789");
    if (!m || m > 20 || *c == '0' || c[m]) return 0;
    memcpy(guild, g, n);
    guild[*g == '0' ? 0 : n] = 0;
    memcpy(channel, c, m + 1);
    return 1;
}

// "person <id> 200 1" is at most 33 bytes of cmd.bin's 47. No signs, partial numbers or suffix.
int overlay_parse_person(const char *command, const char *me, char id[21], int *volume, int *muted)
{
    if (!me || !*me || strncmp(command, "person ", 7))
        return 0;
    const char *p = command + 7;
    const size_t n = strspn(p, "0123456789");
    if (!n || n > 20 || p[n] != ' ' || p[0] == '0')
        return 0;
    memcpy(id, p, n);
    id[n] = 0;
    p += n + 1;
    const size_t digits = strspn(p, "0123456789");
    if (!strcmp(id, me) || !digits || digits > 3 || p[digits] != ' ')
        return 0;
    *volume = atoi(p);
    p += digits + 1;
    if (*volume > 200 || (*p != '0' && *p != '1') || p[1])
        return 0;
    *muted = *p - '0';
    return 1;
}

// The typed message in the outbox file: its seq (0 when there is none, or it is not valid) and
// the text, NUL-terminated, into text (cap at least OVERLAY_TEXT_MAX + 1), and the chat's channel id
// into channel (digits; legacy empty targets are reported as send failures).
uint64_t overlay_read_outbox(const char *path, char *text, size_t cap, char *channel, size_t channel_cap)
{
    static overlay_outbox box; // the feed and tests only; 8 KB stays off the small thread stacks
    if (!read_regular_file(path, &box, sizeof box, NULL, 1) || box.signature != OVERLAY_MAGIC ||
        box.len == 0 || box.len > sizeof box.text || cap <= box.len)
        return 0;
    const size_t n = strnlen(box.channel, sizeof box.channel);
    if (n >= sizeof box.channel || n >= channel_cap || strspn(box.channel, "0123456789") != n)
        return 0; // an id is digits only: it goes into a URL
    memcpy(channel, box.channel, n + 1);
    memcpy(text, box.text, box.len);
    text[box.len] = 0;
    return box.seq;
}

// ---- the chat feed ----------------------------------------------------------------------------
// Whole characters, at most n bytes of src (and cap-1 in all) at out[at]; control characters (tab and
// newline separate the feed's fields and records) become spaces.
static int put_text(char *out, int cap, int at, const char *src, int n)
{
    char plain[8192]; // the longest mention (R20-16)
    plain_letters(src, plain, sizeof plain);
    src = plain;
    int len = (int)strlen(src);
    if (len > n)
        len = n;
    if (at + len >= cap)
        len = cap - 1 - at;
    if (len < 0)
        return at;
    while (len > 0 && ((unsigned char)src[len] & 0xc0) == 0x80 && src[len] != 0)
        len--;
    for (int i = 0; i < len; i++)
        out[at++] = (unsigned char)src[i] < 0x20 || src[i] == 0x7f ? ' ' : src[i];
    out[at] = 0;
    return at;
}

// A tab, then put_text.
static int tab_put(char *out, int cap, int at, const char *src, int n)
{
    if (at + 1 >= cap)
        return at;
    out[at++] = '\t';
    return put_text(out, cap, at, src, n);
}

// The names of the pictures of a whole text's lines (reader_ready). 0: not ready yet; -1: text only.
enum { READER_LINES = 128 };
static int (*_Atomic reader_pictures)(const char *text, const char *key, char *out, int cap);

// A person's text for one of the overlay's labels: its picture's name, or put_text.
static int put_label(char *out, int cap, int at, const char *src, int n, int style)
{
    const int end = put_picture(out, cap, at, src, style);
    return end > at ? end : put_text(out, cap, at, src, n);
}

// A tab, then put_label.
static int tab_label(char *out, int cap, int at, const char *src, int n, int style)
{
    if (at + 1 >= cap)
        return at;
    out[at++] = '\t';
    return put_label(out, cap, at, src, n, style);
}

// A room's people: as they are, or "You, " when you are one and a picture of the others, with how
// many more there are. The overlay translates "You", so it is never in a picture.
static int put_people(char *out, int cap, int at, const chat_room *r)
{
    char others[128] = TEXT_PICTURE_LTR;
    const int start = (int)strlen(others);
    int n = start, you = 0;
    // Left-to-right marks: the names keep their order in any script, and the count ends the list.
    for (const char *p = r->names; *p;) {
        const char *end = strstr(p, ", ");
        const int len = end ? (int)(end - p) : (int)strlen(p);
        if (!you && r->you)
            you = 1;
        else if (n < (int)sizeof others)
            n += snprintf(others + n, sizeof others - (size_t)n, "%s%.*s", n > start ? TEXT_PICTURE_LTR ", " : "", len, p);
        p += len + (end ? 2 : 0);
    }
    if (r->count > 3 && n < (int)sizeof others)
        snprintf(others + n, sizeof others - (size_t)n, TEXT_PICTURE_LTR " +%d", r->count - 3);
    const int from = you ? put_text(out, cap, at, "You, ", 5) : at;
    const int end = put_picture(out, cap, from, others, TEXT_PEOPLE);
    if (end > from)
        return end;
    // Somebody else called "You": the overlay translates only the bare word.
    if (!r->you && !strncmp(r->names, "You", 3) && (!r->names[3] || r->names[3] == ','))
        at = put_text(out, cap, at, " ", 1);
    return put_text(out, cap, at, r->names, 95);
}

// Feed thread, under chat_mu. Resetting the account drops the result, not its counter.
void overlay_join_result(overlay_chat *c, const char *channel, const char *error)
{
    static uint64_t seq;
    c->join_seq = ++seq;
    snprintf(c->join_channel, sizeof c->join_channel, "%s", channel);
    snprintf(c->room_error, sizeof c->room_error, "%s", error ? error : "");
}

// A bare clock time reads as today's: a message older than a day shows its age instead.
static void msg_time(char *out, size_t cap, const overlay_msg *m, time_t now, int clock24)
{
    struct tm tm;
    if (!m->at || !localtime_r(&m->at, &tm))
        snprintf(out, cap, "%s", m->time);
    else if (now - m->at >= 86400)
        overlay_age(out, cap, (long)(now - m->at));
    else if (clock24)
        strftime(out, cap, "%H:%M", &tm);
    else
        overlay_clock(out, cap, &tm);
}

// The feed with the messages from skip on and the first nmen mentions; -1 when it does not fit in cap.
static int chat_build(char *out, int cap, const overlay_chat *c, int skip, int nmen, time_t now, int with_reader)
{
    char one[8448]; // R20-16: one full mention, never an unbounded record
    int at = 0, n;
#define APPEND_LINE()                                                                                                  \
    do {                                                                                                               \
        if (at + n + 1 >= cap)                                                                                         \
            return -1;                                                                                                 \
        memcpy(out + at, one, (size_t)n);                                                                              \
        out[at += n] = '\n';                                                                                           \
        out[++at] = 0;                                                                                                 \
    } while (0)
    n = snprintf(one, sizeof one, "H\t%c\t", c->kind == 'c' || c->kind == 'd' ? c->kind : '-');
    n = put_text(one, sizeof one, n, c->chan, 23);
    n = tab_put(one, sizeof one, n, c->title, 64);
    n = tab_put(one, sizeof one, n, c->sub, 64);
    n = tab_put(one, sizeof one, n, c->icon, 63);
    n += snprintf(one + n, sizeof one - (size_t)n, "\t%d\t", c->unseen < 0 ? 0 : c->unseen);
    n = put_text(one, sizeof one, n, c->focus, 23);
    n += snprintf(one + n, sizeof one - (size_t)n, "\t%d", c->rev < 0 ? 0 : c->rev);
    if (c->send_error[0] || c->target[0]) // optional destination follows the send error
        n = tab_put(one, sizeof one, n, c->send_error, 95);
    if (c->target[0]) n = tab_put(one, sizeof one, n, c->target, 23);
    APPEND_LINE();
    if (c->account_epoch > 0) {
        n = snprintf(one, sizeof one, "A\t%d", c->account_epoch);
        APPEND_LINE();
    }
    // The call is independent of the chat destination. Reserve it before any history.
    if (c->call.channel[0]) {
        const int count = c->call.count < OVERLAY_PEOPLE ? c->call.count : OVERLAY_PEOPLE;
        n = snprintf(one, sizeof one, "C\t%d\t", count);
        n = put_text(one, sizeof one, n, c->call.channel, 23);
        n += snprintf(one + n, sizeof one - (size_t)n, "\t%llu", (unsigned long long)c->call.since_ms);
        if (c->call.server[0] || c->call.name[0]) n = tab_label(one, sizeof one, n, c->call.server, 63, TEXT_SERVER);
        if (c->call.name[0]) n = tab_label(one, sizeof one, n, c->call.name, 63, TEXT_ROOM);
        APPEND_LINE();
        for (int i = 0; i < count; i++) {
            const overlay_member *m = c->call.people + i;
            const overlay_person *p = &m->person;
            n = snprintf(one, sizeof one, "U\t");
            n = put_text(one, sizeof one, n, p->id, 23);
            n = tab_put(one, sizeof one, n, p->avatar, 63);
            n = tab_label(one, sizeof one, n, p->name, 63, TEXT_PERSON);
            n += snprintf(one + n, sizeof one - (size_t)n, "\t%c\t%d\t%d\t%d",
                          p->flag == 'm' || p->flag == 'd' ? p->flag : '-', m->volume, m->muted, m->self);
            APPEND_LINE();
        }
    }
    if (c->rooms_loaded) {
        n = snprintf(one, sizeof one, "L\t%d\t%d\t%c\t%d\t%s", c->room_offset, c->room_total,
                     c->call_state ? c->call_state : '-', c->room_live,
                     c->room_focus[0] ? c->room_focus : "0");
        APPEND_LINE();
        for (int i = 0; i < c->nrooms && i < OVERLAY_ROOMS; i++) {
            const chat_room *r = c->rooms + i;
            n = snprintf(one, sizeof one, "R\t%s\t%s\t%d", r->guild, r->chan, r->count);
            n = tab_label(one, sizeof one, n, r->server, 63, TEXT_SERVER);
            n = tab_label(one, sizeof one, n, r->name, 63, TEXT_ROOM);
            one[n++] = '\t';
            n = put_people(one, sizeof one, n, r);
            APPEND_LINE();
        }
    }
    if (c->join_seq) {
        n = snprintf(one, sizeof one, "J\t%llu\t%s", (unsigned long long)c->join_seq, c->join_channel);
        n = tab_put(one, sizeof one, n, c->room_error, 63);
        APPEND_LINE();
    }
    for (int i = skip; i < c->nmsg; i++) {
        const overlay_msg *m = c->msgs + i;
        n = snprintf(one, sizeof one, "M\t");
        n = put_text(one, sizeof one, n, m->id, 23);
        n = tab_put(one, sizeof one, n, m->avatar, 63);
        one[n++] = '\t';
        n = put_label(one, sizeof one, n, m->name, 32, TEXT_CHAT_NAME);
        char when[sizeof m->time];
        msg_time(when, sizeof when, m, now, c->clock24);
        n = tab_put(one, sizeof one, n, when, 11);
        n += snprintf(one + n, sizeof one - (size_t)n, "\t%d\t", m->mine ? 1 : 0);
        n = put_label(one, sizeof one, n, m->text, 120, m->mine ? TEXT_CHAT_MINE : TEXT_CHAT);
        APPEND_LINE();
    }
    // If the full reader overlaps a Rooms page, keep even the last mention
    // addressable. Ten compact previews fit in 1860 bytes, without avatar keys.
    const int compact = with_reader && c->rooms_loaded && c->reader_id[0] && skip == c->nmsg;
    for (int i = 0; i < nmen; i++) {
        const overlay_mention *m = c->men + i;
        char age[12];
        overlay_age(age, sizeof age, (long)(now - m->at));
        n = snprintf(one, sizeof one, "N\t");
        n = put_text(one, sizeof one, n, m->id, 23);
        n = tab_put(one, sizeof one, n, m->chan, 23);
        n = tab_put(one, sizeof one, n, m->place, compact ? 36 : 76);
        n = tab_put(one, sizeof one, n, m->avatar, compact ? 0 : 63);
        one[n++] = '\t';
        n = put_label(one, sizeof one, n, m->name, 32, TEXT_MENTION_NAME);
        n = tab_put(one, sizeof one, n, age, 7);
        one[n++] = '\t';
        n = put_label(one, sizeof one, n, m->text, compact ? 56 : 120, TEXT_MENTION);
        APPEND_LINE();
    }
    // R20-17: page metadata plus at most four complete destination records.
    if (c->targets_loaded) {
        n = snprintf(one, sizeof one, "P\t%d\t%d\t%d", c->target_offset, c->target_total, c->target_rev);
        APPEND_LINE();
        for (int i = 0; i < c->ntargets && i < OVERLAY_TARGETS; i++) {
            n = snprintf(one, sizeof one, "T\t");
            n = put_text(one, sizeof one, n, c->targets[i].chan, 23);
            n = tab_put(one, sizeof one, n, c->targets[i].title, 71);
            n = tab_put(one, sizeof one, n, c->targets[i].sub, 71);
            n += snprintf(one + n, sizeof one - (size_t)n, "\t%d", c->targets[i].readonly ? 1 : 0);
            APPEND_LINE();
        }
    }
    // R20-16: list rows remain short; only the requested reader carries full text.
    for (int i = 0; with_reader && c->reader_id[0] && i < nmen; i++) {
        const overlay_mention *m = c->men + i;
        if (strcmp(m->id, c->reader_id) != 0)
            continue;
        n = snprintf(one, sizeof one, "B\t");
        n = put_text(one, sizeof one, n, m->id, 23);
        n = tab_put(one, sizeof one, n, "", 0);
        char plain[sizeof m->text], key[TEXT_PICTURE_KEY];
        plain_text(m->text, plain, sizeof plain);
        const int pictures = reader_pictures && text_picture_key(plain, TEXT_READER, key)
                                 ? reader_pictures(plain, key, one + n, (int)sizeof one - n) : -1;
        if (!pictures)
            break; // the overlay says "Loading text" meanwhile
        n = pictures > 0 ? n + pictures : put_text(one, sizeof one, n, m->text, sizeof m->text - 1);
        APPEND_LINE();
        break;
    }
#undef APPEND_LINE
    return at;
}

int overlay_chat_feed(char *out, int cap, const overlay_chat *c, time_t now)
{
    if (cap > OVERLAY_FEED_MAX)
        cap = OVERLAY_FEED_MAX;
    const int nmsg = c->nmsg < OVERLAY_MSGS ? c->nmsg : OVERLAY_MSGS;
    const int nmen = c->nmen < OVERLAY_MENTIONS ? c->nmen : OVERLAY_MENTIONS;
    // Normally the reader is optional. During a Rooms transition keep both
    // snapshots intact, trimming whole history records first.
    int n = chat_build(out, cap, c, 0, nmen, now, 1);
    if (n < 0 && c->rooms_loaded && c->reader_id[0])
        n = chat_build(out, cap, c, nmsg, nmen, now, 1);
    for (int skip = 0; n < 0 && skip <= nmsg; skip++) // the oldest messages go first
        n = chat_build(out, cap, c, skip, nmen, now, 0);
    for (int m = nmen - 1; n < 0 && m >= 0; m--) // then the oldest mentions
        n = chat_build(out, cap, c, nmsg, m, now, 0);
    if (n < 0) { // not even the header fits
        if (cap > 0)
            out[0] = 0;
        n = 0;
    }
    return n;
}

void overlay_age(char *out, size_t cap, long s)
{
    if (s < 60)
        snprintf(out, cap, "now");
    else if (s < 3600)
        snprintf(out, cap, "%ldm", s / 60);
    else if (s < 86400)
        snprintf(out, cap, "%ldh", s / 3600);
    else
        snprintf(out, cap, "%ldd", s / 86400);
}

void overlay_clock(char *out, size_t cap, const struct tm *tm)
{
    snprintf(out, cap, "%d:%02d %s", tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
}

int overlay_mention_add(overlay_chat *c, const overlay_mention *m)
{
    for (int i = 0; i < c->nmen; i++)
        if (strcmp(c->men[i].id, m->id) == 0)
            return 0;
    for (int i = 0; m->dm && i < c->nmen; i++) // a DM is one entry: its latest message
        if (c->men[i].dm && strcmp(c->men[i].chan, m->chan) == 0) {
            if (m->at < c->men[i].at)
                return 0;
            if (m->at == c->men[i].at && strtoull(m->id, NULL, 10) < strtoull(c->men[i].id, NULL, 10))
                return 0;
            memmove(c->men + i, c->men + i + 1, (size_t)(c->nmen - i - 1) * sizeof *c->men);
            c->nmen--;
            break;
        }
    int pos = 0; // the newest first, by id within one second: the unseen ones are the first ones
    while (pos < c->nmen && (c->men[pos].at > m->at ||
                             (c->men[pos].at == m->at && strtoull(c->men[pos].id, NULL, 10) > strtoull(m->id, NULL, 10))))
        pos++;
    if (pos >= OVERLAY_MENTIONS)
        return 0; // older than the ten kept
    if (c->nmen < OVERLAY_MENTIONS)
        c->nmen++;
    memmove(c->men + pos + 1, c->men + pos, (size_t)(c->nmen - 1 - pos) * sizeof *c->men);
    c->men[pos] = *m;
    return 1;
}

int overlay_msg_add(overlay_chat *c, const overlay_msg *m)
{
    for (int i = 0; i < c->nmsg; i++)
        if (strcmp(c->msgs[i].id, m->id) == 0)
            return 0;
    if (c->nmsg == OVERLAY_MSGS) {
        memmove(c->msgs, c->msgs + 1, (size_t)(OVERLAY_MSGS - 1) * sizeof *c->msgs);
        c->nmsg--;
    }
    c->msgs[c->nmsg++] = *m;
    return 1;
}

int overlay_msg_edit(overlay_chat *c, const char *id, const char *text)
{
    for (int i = 0; i < c->nmsg; i++)
        if (strcmp(c->msgs[i].id, id) == 0) {
            snprintf(c->msgs[i].text, sizeof c->msgs[i].text, "%s", text);
            return 1;
        }
    return 0;
}

int overlay_msg_remove(overlay_chat *c, const char *id)
{
    for (int i = 0; i < c->nmsg; i++)
        if (strcmp(c->msgs[i].id, id) == 0) {
            memmove(c->msgs + i, c->msgs + i + 1, (size_t)(c->nmsg - i - 1) * sizeof *c->msgs);
            c->nmsg--;
            return 1;
        }
    return 0;
}

int overlay_write_file(const char *path, const char *data)
{
    char tmp[256];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return -1;
    const int ok = fputs(data, f) >= 0;
    if (fclose(f) != 0 || !ok || rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

#if defined(__PROSPERO__) || defined(OVERLAY_ACCOUNT_TEST)
static uint64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static pthread_mutex_t status_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t status_last_ok;

static int overlay_status_fresh(uint64_t at_ms, uint64_t now)
{
    return at_ms >= now ? (at_ms - now <= 1000) : (now - at_ms < 3000);
}

// Match the loader's legacy-lock admission probe. Old engines cannot read our stop.bin.
static int legacy_running_at(const char *parent, const char *worker)
{
    const char *paths[] = {parent, worker};
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        int fd = open(paths[i], O_RDWR);
        if (fd < 0) {
            if (data_path_absent_error(errno))
                continue;
            return 1; // Unavailable locks must not admit a new service either.
        }
        const int busy = flock(fd, LOCK_EX | LOCK_NB) != 0;
        close(fd);
        if (busy)
            return 1;
    }
    return 0;
}

// The service reports in status.bin (overlay/src/core/protocol.hpp Status: signature,
// token, at_ms on the shared monotonic clock, updates, state; 2 = running).
static int running_at(const char *path, uint64_t now)
{
    struct {
        uint64_t signature, token, at_ms, updates;
        int32_t state;
    } st;
    size_t got = 0;
    const int ok = read_regular_file(path, &st, sizeof st, &got, 0) && got == sizeof st;
    pthread_mutex_lock(&status_mu);
    if (!ok || st.signature != OVERLAY_MAGIC) { // caught mid-write (5 a second): the last good read stands
        const int alive = status_last_ok && (status_last_ok >= now || now - status_last_ok < 3000);
        pthread_mutex_unlock(&status_mu);
        return alive;
    }
    if (st.state == 2 && overlay_status_fresh(st.at_ms, now)) {
        status_last_ok = now;
        pthread_mutex_unlock(&status_mu);
        return 1;
    }
    status_last_ok = 0;
    pthread_mutex_unlock(&status_mu);
    return 0;
}

static pthread_mutex_t feed_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t feed_cv = PTHREAD_COND_INITIALIZER;
static _Atomic int feed_quitting;
static pthread_mutex_t feed_write_mu = PTHREAD_MUTEX_INITIALIZER;
static int feed_started, feed_exited, avatar_started, avatar_exited, mentions_started, mentions_exited;
static pthread_t feed_tid, avatar_tid, mentions_tid;
static int idle_pending;

static int feed_wait_ms(unsigned ms)
{
    pthread_mutex_lock(&feed_mu);
    if (!feed_quitting && ms > 0) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += (time_t)(ms / 1000);
        until.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_sec += 1;
            until.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&feed_cv, &feed_mu, &until);
    }
    const int stop = feed_quitting;
    pthread_mutex_unlock(&feed_mu);
    return stop;
}

static void feed_mark_exited(int *flag)
{
    pthread_mutex_lock(&feed_mu);
    *flag = 1;
    pthread_cond_broadcast(&feed_cv);
    pthread_mutex_unlock(&feed_mu);
}

// The avatar's file stem: <id>_<hash>, or <id>_e<n> for Discord's default picture.
static int avatar_key(const chat_person *p, char *out, size_t cap)
{
    if (cap)
        out[0] = 0;
    const size_t id_len = strnlen(p->id, sizeof p->id);
    const size_t hash_len = strnlen(p->avatar, sizeof p->avatar);
    if (!id_len || id_len == sizeof p->id || hash_len == sizeof p->avatar || !cap)
        return 0;
    for (size_t i = 0; i < id_len; i++)
        if (p->id[i] < '0' || p->id[i] > '9')
            return 0;
    for (size_t i = 0; i < hash_len; i++) {
        const char c = p->avatar[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') || c == '_'))
            return 0;
    }
    int n;
    if (p->avatar[0])
        n = snprintf(out, cap, "%s_%s", p->id, p->avatar);
    else
        n = snprintf(out, cap, "%s_e%llu", p->id, (strtoull(p->id, NULL, 10) >> 22) % 6);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return 0;
    }
    return 1;
}

static int stop_service_at(const char *dir)
{
    char request_path[320], tmp[320], dst[320];
    if (!dir || !dir[0] ||
        snprintf(request_path, sizeof request_path, "%s/request.bin", dir) >= (int)sizeof request_path ||
        snprintf(tmp, sizeof tmp, "%s/stop.bin.tmp", dir) >= (int)sizeof tmp ||
        snprintf(dst, sizeof dst, "%s/stop.bin", dir) >= (int)sizeof dst)
        return -1;
    unsigned char request[24];
    size_t got = 0;
    if (!read_regular_file(request_path, request, sizeof request, &got, 0) || got != sizeof request)
        return -1;
    FILE *out = fopen(tmp, "wb");
    if (!out)
        return -1;
    const int ok = fwrite(request + 16, 1, 8, out) == 8;
    if (fclose(out) != 0 || !ok || rename(tmp, dst) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

static int write_line_unlocked(const char *dir, const char *line)
{
    if (!dir || !dir[0])
        return -1;
    char tmp[320], dst[320];
    if (snprintf(tmp, sizeof tmp, "%s/text.tmp", dir) >= (int)sizeof tmp ||
        snprintf(dst, sizeof dst, "%s/text.bin", dir) >= (int)sizeof dst)
        return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return -1;
    const int ok = fputs(line, f) >= 0;
    if (fclose(f) != 0 || !ok || rename(tmp, dst) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

static int write_line_live_to(const char *dir, const char *line)
{
    if (feed_quitting)
        return -1;
    pthread_mutex_lock(&feed_write_mu);
    const int rc = feed_quitting ? -1 : write_line_unlocked(dir, line);
    pthread_mutex_unlock(&feed_write_mu);
    return rc;
}

static void *idle_writer(void *arg)
{
    pthread_mutex_lock(&feed_write_mu);
    (void)write_line_unlocked(arg, IDLE_LINE);
    pthread_mutex_unlock(&feed_write_mu);
    free(arg);
    pthread_mutex_lock(&feed_mu);
    idle_pending = 0;
    pthread_cond_broadcast(&feed_cv);
    pthread_mutex_unlock(&feed_mu);
    return NULL;
}

static void idle_write_start(const char *dir)
{
    if (!dir || !dir[0])
        return;
    char *owned_dir = strdup(dir);
    if (!owned_dir)
        return;
    pthread_mutex_lock(&feed_mu);
    pthread_t tid;
    if (idle_pending || pthread_create(&tid, NULL, idle_writer, owned_dir) != 0)
        free(owned_dir);
    else {
        idle_pending = 1;
        pthread_detach(tid);
    }
    pthread_mutex_unlock(&feed_mu);
}
static pthread_mutex_t avatar_mu = PTHREAD_MUTEX_INITIALIZER;

// The pictures there are. Under avatar_mu. The one that was out of the feed longest makes way.
static struct {
    char key[TEXT_PICTURE_KEY];
    int width;
    uint64_t used;
} kept[512];
static uint64_t kept_clock;
static unsigned text_account; // counts sign-outs: a text of the account before is not kept
// Of the feed being built: text_account when it began, and whether the running overlay is an older one,
// which may not know pictures. Then its texts are sent as they are.
static unsigned feed_account;
static int feed_plain;

// Its width, or 0: there is none.
static int picture_kept(const char *key)
{
    for (int i = 0; i < (int)(sizeof kept / sizeof *kept); i++)
        if (strcmp(kept[i].key, key) == 0) {
            kept[i].used = ++kept_clock;
            return kept[i].width;
        }
    return 0;
}

// The mention that is open in the overlay, line by line. Under avatar_mu.
static struct {
    char key[TEXT_PICTURE_KEY], text[sizeof((overlay_mention *)0)->text];
    char lines[READER_LINES * TEXT_PICTURE_KEY + 1]; // a mark and a key for each
    int state; // 0 to draw, 1 ready, -1 failed
} reader_page;

static int reader_ready(const char *text, const char *key, char *out, int cap)
{
    int n = 0;
    pthread_mutex_lock(&avatar_mu);
    if (feed_plain || feed_account != text_account) {
        n = feed_plain ? -1 : 0;
        pthread_mutex_unlock(&avatar_mu);
        return n;
    }
    if (strcmp(reader_page.key, key) != 0) {
        snprintf(reader_page.key, sizeof reader_page.key, "%s", key);
        snprintf(reader_page.text, sizeof reader_page.text, "%s", text);
        reader_page.state = 0;
    }
    for (const char *line = reader_page.lines; reader_page.state > 0 && *line; line += TEXT_PICTURE_KEY) {
        char one[TEXT_PICTURE_KEY];
        snprintf(one, sizeof one, "%s", line + 1);
        if (!picture_kept(one))
            reader_page.state = 0;
    }
    if (reader_page.state > 0)
        n = snprintf(out, (size_t)cap, "%s", reader_page.lines);
    if (reader_page.state < 0 || n >= cap)
        n = -1;
    pthread_mutex_unlock(&avatar_mu);
    return n;
}
#endif

#ifdef __PROSPERO__
static int not_shown; // times the overlay could not show a picture that is there; from the third on it gets texts

static int speaking(cJSON *ids, const char *id)
{
    cJSON *v;
    cJSON_ArrayForEach(v, ids)
        if (cJSON_IsString(v) && strcmp(v->valuestring, id) == 0)
            return 1;
    return 0;
}

static void clock_text(char *out, size_t cap, long s)
{
    if (s >= 3600)
        snprintf(out, cap, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    else
        snprintf(out, cap, "%ld:%02ld", s / 60, s % 60);
}

static int discord_cdn(const char *host)
{
    return strcmp(host, "cdn.discordapp.com") == 0;
}

typedef struct {
    unsigned char *data;
    size_t n;
} grow_buffer;

static int to_memory(void *user, const void *data, size_t len)
{
    grow_buffer *b = user;
    unsigned char *more = realloc(b->data, b->n + len);
    if (!more)
        return 0;
    memcpy(more + b->n, data, len);
    b->data = more;
    b->n += len;
    return 1;
}

// Pictures that could not be fetched wait a minute. Under avatar_mu.
enum { FAILED = 512 }; // more than a minute of failed downloads
static char failed[FAILED][64];
static time_t failed_at[FAILED];
static int cooling(const char *key)
{
    for (int f = 0; f < FAILED; f++)
        if (strcmp(failed[f], key) == 0 && time(NULL) - failed_at[f] < 60)
            return 1;
    return 0;
}

static void picture_failed(const char *key)
{
    static int next;
    snprintf(failed[next], sizeof failed[next], "%s", key);
    failed_at[next] = time(NULL);
    next = (next + 1) % FAILED;
}

// One missing avatar per call (a download is a fraction of a second): fetched, cut round and
// kept under its key. Returns 0 when there was nothing to fetch.
static int fetch_avatars(const chat_person *people, int count, const char *kind)
{
    for (int i = 0; i < count; i++) {
        char key[64], path[160], url[200];
        if (!avatar_key(&people[i], key, sizeof key))
            continue;
        snprintf(path, sizeof path, OVERLAY_DIR "/av/%s.png", key);
        struct stat st;
        if (stat(path, &st) == 0)
            continue;
        pthread_mutex_lock(&avatar_mu);
        const int skip = cooling(key);
        pthread_mutex_unlock(&avatar_mu);
        if (skip)
            continue;
        if (people[i].avatar[0])
            snprintf(url, sizeof url, "https://cdn.discordapp.com/%s/%s/%s.png?size=%d", kind, people[i].id,
                     people[i].avatar, AVATAR_PX);
        else
            snprintf(url, sizeof url, "https://cdn.discordapp.com/embed/avatars/%s.png", strrchr(key, 'e') + 1);
        grow_buffer b = {0};
        int ok = http_get_url(url, discord_cdn, 2u << 20, to_memory, &b) == 200;
        char tmp[176];
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *out = ok ? fopen(tmp, "wb") : NULL;
        ok = out && png_circle(b.data, b.n, AVATAR_PX, out) == 0;
        if (out)
            ok = fclose(out) == 0 && ok;
        ok = ok && rename(tmp, path) == 0;
        free(b.data);
        if (!ok) {
            remove(tmp);
            pthread_mutex_lock(&avatar_mu);
            picture_failed(key);
            pthread_mutex_unlock(&avatar_mu);
            LOG("overlay: picture %s/%s not fetched", kind, key);
        }
        return 1; // one per call
    }
    return 0;
}

// The avatars the call shows, for avatar_thread: downloads stay off the feed's loop, which
// writes the beat every second (a slow download made the overlay think the core was gone).
static chat_person avatar_want[OVERLAY_PEOPLE];
static int avatar_count;
// The chat's and the mentions' authors, and a DM's person (chat_tick).
#define EXTRA_PEOPLE (OVERLAY_MSGS + OVERLAY_MENTIONS + 2)
static chat_person extra_want[EXTRA_PEOPLE];
static int extra_count;
// Pictures the Control Center menu asked for (overlay_picture), first come first served.
// What does not fit is asked for again a second later.
static struct {
    chat_person who; // avatar: the picture's hash
    const char *kind;
} wanted[64];
static int wanted_count;

// Only avatar_thread performs artwork I/O. Launch waits for a complete sync, up to 30 s.
static void sync_runtime_assets(void);
static atomic_int runtime_assets_ready;
static atomic_int painted_theme = -1; // the theme whose art is there; -1: this start has not looked yet
// What the overlay is told: a theme only once this core has painted all its art. The overlay
// looks for a picture once per theme, so a name given too early would keep the default's.
static int shown_theme(void)
{
    const int theme = atomic_load(&painted_theme);
    return theme < 0 ? 0 : theme;
}
static int launch_assets_ready(void)
{
    static atomic_uint_fast64_t waiting_since;
    static atomic_int warned;
    if (atomic_load(&runtime_assets_ready)) return 1;
    uint_fast64_t now = mono_ms(), start = 0;
    atomic_compare_exchange_strong(&waiting_since, &start, now);
    start = atomic_load(&waiting_since);
    if (now < start || now - start < 30000) return 0;
    if (!atomic_exchange(&warned, 1))
        LOG("overlay: artwork unavailable after 30 s; allowing launch");
    return 1;
}

// Texts to draw for the feed, for avatar_thread. Under avatar_mu. What does not fit is asked for again.
static struct {
    char key[TEXT_PICTURE_KEY], text[TEXT_PICTURE_BYTES + 1];
    int style;
} texts[32];
static int text_count;

static int picture_ready(const char *text, int style, const char *key)
{
    pthread_mutex_lock(&avatar_mu);
    if (feed_plain || feed_account != text_account) {
        pthread_mutex_unlock(&avatar_mu);
        return 0;
    }
    const int ready = picture_kept(key);
    int i = 0;
    while (i < text_count && strcmp(texts[i].key, key) != 0)
        i++;
    if (!ready && i == text_count && i < (int)(sizeof texts / sizeof *texts) && !cooling(key)) {
        snprintf(texts[i].key, sizeof texts[i].key, "%s", key);
        snprintf(texts[i].text, sizeof texts[i].text, "%s", text);
        texts[i].style = style;
        text_count++;
    }
    pthread_mutex_unlock(&avatar_mu);
    return ready;
}

// trim: as wide as the text. account: text_account when the text was taken. Returns the width, or 0.
static int make_picture(const char *text, const struct text_box *box, int rgb, int trim, const char *key, unsigned account)
{
    char path[160], tmp[176];
    snprintf(path, sizeof path, OVERLAY_DIR "/tx/%s.png", key);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *out = fopen(tmp, "wb");
    int width = box->w;
    int ok = out && text_picture_draw(text, box, rgb, app_asset("fonts"), out, trim ? &width : NULL) == 0;
    if (out)
        ok = fclose(out) == 0 && ok;
    pthread_mutex_lock(&avatar_mu);
    if (account != text_account) {
        remove(tmp);
        pthread_mutex_unlock(&avatar_mu);
        return 0;
    }
    if (ok) {
        int oldest = 0;
        for (int i = 1; i < (int)(sizeof kept / sizeof *kept); i++)
            if (kept[i].used < kept[oldest].used)
                oldest = i;
        if (kept[oldest].key[0]) {
            char old[160];
            snprintf(old, sizeof old, OVERLAY_DIR "/tx/%s.png", kept[oldest].key);
            remove(old);
            kept[oldest].key[0] = 0;
        }
        ok = rename(tmp, path) == 0;
        if (ok) {
            snprintf(kept[oldest].key, sizeof kept[oldest].key, "%s", key);
            kept[oldest].width = width;
            kept[oldest].used = ++kept_clock;
        }
    }
    if (!ok) {
        remove(tmp);
        picture_failed(key);
        LOG("overlay: a text picture could not be made");
    }
    pthread_mutex_unlock(&avatar_mu);
    return ok ? width : 0;
}

unsigned overlay_text_account(void)
{
    pthread_mutex_lock(&avatar_mu);
    const unsigned account = text_account;
    pthread_mutex_unlock(&avatar_mu);
    return account;
}

cJSON *overlay_text_pictures(unsigned account, const char *text, int size, int bold, int rgb, int width, int lines)
{
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; // two requests for one text
    static char line[MENU_TEXT_LINES][TEXT_PICTURE_BYTES + 1];
    const struct text_box box = {(short)width, (short)(size * 9 / 5), (short)size, (short)bold};
    char look[48], key[TEXT_PICTURE_KEY];
    snprintf(look, sizeof look, "menu %d %d %d %d ", size, bold, rgb, width);
    const uint64_t seed = text_picture_hash(14695981039346656037ull, look, sizeof look);
    cJSON *out = cJSON_CreateArray();
    pthread_mutex_lock(&mu);
    const int count = text_picture_wrap(text, &box, app_asset("fonts"), line, lines, 1);
    int ok = count > 0;
    for (int i = 0; ok && i < count; i++) {
        snprintf(key, sizeof key, "%016llx", (unsigned long long)text_picture_hash(seed, line[i], (size_t)-1));
        pthread_mutex_lock(&avatar_mu);
        int w = picture_kept(key);
        const int skip = !w && cooling(key);
        pthread_mutex_unlock(&avatar_mu);
        if (!w && !skip)
            w = make_picture(line[i], &box, rgb, 1, key, account);
        cJSON *one = cJSON_CreateObject();
        cJSON_AddStringToObject(one, "file", key);
        cJSON_AddNumberToObject(one, "width", w);
        cJSON_AddItemToArray(out, one);
        ok = w > 0;
    }
    pthread_mutex_unlock(&mu);
    if (!ok) {
        cJSON_Delete(out);
        out = NULL;
    }
    return out;
}

static void draw_reader(void)
{
    static char text[sizeof reader_page.text], lines[READER_LINES][TEXT_PICTURE_BYTES + 1], all[sizeof reader_page.lines];
    char page[TEXT_PICTURE_KEY], key[TEXT_PICTURE_KEY];
    pthread_mutex_lock(&avatar_mu);
    const int wanted = reader_page.key[0] && !reader_page.state;
    const unsigned account = text_account;
    memcpy(text, reader_page.text, sizeof text);
    memcpy(page, reader_page.key, sizeof page);
    pthread_mutex_unlock(&avatar_mu);
    if (!wanted)
        return;
    const int count = text_picture_wrap(text, &kTextBoxes[TEXT_READER], app_asset("fonts"), lines, READER_LINES, 0);
    int ok = count > 0, n = 0;
    for (int i = 0; ok && i < count && !feed_quitting; i++) {
        text_picture_key(lines[i], TEXT_READER, key);
        pthread_mutex_lock(&avatar_mu);
        const int there = picture_kept(key);
        pthread_mutex_unlock(&avatar_mu);
        ok = there || make_picture(lines[i], &kTextBoxes[TEXT_READER], 0xffffff, 0, key, account);
        n += snprintf(all + n, sizeof all - (size_t)n, "%c%s", TEXT_PICTURE_MARK, key);
    }
    pthread_mutex_lock(&avatar_mu);
    if (strcmp(reader_page.key, page) == 0) { // still the open one
        memcpy(reader_page.lines, all, sizeof all);
        reader_page.state = ok ? 1 : -1;
    }
    pthread_mutex_unlock(&avatar_mu);
}

static void draw_texts(void)
{
    for (;;) {
        char text[TEXT_PICTURE_BYTES + 1], key[TEXT_PICTURE_KEY];
        int style = 0;
        pthread_mutex_lock(&avatar_mu);
        const int left = text_count;
        const unsigned account = text_account;
        if (left) {
            memcpy(text, texts[0].text, sizeof text);
            memcpy(key, texts[0].key, sizeof key);
            style = texts[0].style;
        }
        pthread_mutex_unlock(&avatar_mu);
        if (!left || feed_quitting)
            break;
        make_picture(text, &kTextBoxes[style], 0xffffff, 0, key, account);
        pthread_mutex_lock(&avatar_mu);
        if (text_count > 0 && strcmp(texts[0].key, key) == 0) // else the account changed meanwhile
            memmove(texts, texts + 1, (size_t)--text_count * sizeof *texts);
        pthread_mutex_unlock(&avatar_mu);
    }
    draw_reader();
}

// Pictures of an earlier run: nothing counts them.
static void clear_texts(void)
{
    DIR *dir = opendir(OVERLAY_DIR "/tx");
    for (struct dirent *e; dir && (e = readdir(dir));) {
        char path[320];
        if (e->d_name[0] != '.' && snprintf(path, sizeof path, OVERLAY_DIR "/tx/%s", e->d_name) < (int)sizeof path)
            remove(path);
    }
    if (dir)
        closedir(dir);
}

static void *avatar_thread(void *arg)
{
    (void)arg;
    static chat_person people[OVERLAY_PEOPLE], extra[EXTRA_PEOPLE];
    mkdir(OVERLAY_DIR, 0755); // the menu can ask before the feed has made them
    mkdir(OVERLAY_DIR "/av", 0755);
    mkdir(OVERLAY_DIR "/tx", 0755);
    clear_texts();
    text_picture = picture_ready;
    reader_pictures = reader_ready;
    while (!feed_wait_ms(0)) {
        sync_runtime_assets();
        draw_texts();
        pthread_mutex_lock(&avatar_mu);
        const int count = avatar_count, more = extra_count;
        memcpy(people, avatar_want, sizeof people);
        memcpy(extra, extra_want, sizeof extra);
        pthread_mutex_unlock(&avatar_mu);
        fetch_avatars(people, count, "avatars");
        fetch_avatars(extra, more, "avatars");
        for (int fetched = 0; !fetched;) {
            chat_person one;
            pthread_mutex_lock(&avatar_mu);
            const int left = wanted_count;
            const char *kind = left ? wanted[0].kind : NULL;
            if (left) {
                one = wanted[0].who;
                memmove(wanted, wanted + 1, (size_t)--wanted_count * sizeof *wanted);
            }
            pthread_mutex_unlock(&avatar_mu);
            if (!left)
                break;
            fetched = fetch_avatars(&one, 1, kind);
        }
        if (feed_wait_ms(200))
            break;
    }
    feed_mark_exited(&avatar_exited);
    return NULL;
}

static void overlay_avatar(const chat_person *p, char *out, size_t cap)
{
    char path[160];
    struct stat sb;
    if (avatar_key(p, out, cap)) {
        snprintf(path, sizeof path, OVERLAY_DIR "/av/%s.png", out);
        if (stat(path, &sb) != 0)
            out[0] = 0;
    }
}

void overlay_picture(const char *kind, const char *id, const char *hash, char *out, size_t cap)
{
    static const char *const kinds[] = {"avatars", "icons", "channel-icons"};
    size_t k = 0;
    while (k < sizeof kinds / sizeof *kinds && strcmp(kinds[k], kind) != 0) k++;
    out[0] = 0;
    if (k == sizeof kinds / sizeof *kinds)
        return;
    kind = kinds[k]; // the queue keeps it after the caller's own text is gone
    chat_person p = {0};
    char key[64];
    snprintf(p.id, sizeof p.id, "%s", id);
    snprintf(p.avatar, sizeof p.avatar, "%s", hash);
    overlay_avatar(&p, out, cap);
    if (out[0] || !avatar_key(&p, key, sizeof key))
        return;
    pthread_mutex_lock(&avatar_mu);
    int i = 0;
    while (i < wanted_count && strcmp(wanted[i].who.id, p.id) != 0)
        i++;
    if (i == wanted_count && i < (int)(sizeof wanted / sizeof *wanted) && !cooling(key)) {
        wanted[i].who = p;
        wanted[i].kind = kind;
        wanted_count++;
    }
    pthread_mutex_unlock(&avatar_mu);
}

static overlay_roster cur_call; // compose to chat_tick, both on the feed thread

static int by_person_id(const void *a, const void *b)
{
    const overlay_member *left = a, *right = b;
    return strcmp(left->person.id, right->person.id);
}

// The input and output choices, from the headset's state (hs_state_json).
static void audio_now(cJSON *hs, char *out, int cap)
{
    usb_headset_device usb[32];
    const size_t usb_total = usb_headset_devices(usb, 32);
    const int usb_count = usb_total < 32 ? (int)usb_total : 32;
    cJSON *headset = cJSON_GetObjectItem(hs, "headset");
    const char *bt_name = cJSON_GetStringValue(cJSON_GetObjectItem(headset, "name"));
    const char *mic = cJSON_GetStringValue(cJSON_GetObjectItem(headset, "mic"));
    vau_route_status speaker, microphone;
    vau_routes(&speaker, &microphone);
    overlay_audio_field_policy(out, cap, cv_available(), bt_name,
        mic && strcmp(mic, "failed") && strcmp(mic, "console"), usb, usb_count, prefs_get("usb_headset"),
        prefs_get("speaker"), prefs_get("microphone"), prefs_get("usb_out_vid"), prefs_get("usb_out_pid"),
        prefs_get("usb_in_vid"), prefs_get("usb_in_pid"), speaker.effective, microphone.effective);
}

void overlay_audio_now(char *out, int cap)
{
    cJSON *hs = hs_state_json();
    audio_now(hs, out, cap);
    cJSON_Delete(hs);
}

static int outdated(void);

static void compose(char *line, int cap, time_t *live_since)
{
    const int older = outdated();
    pthread_mutex_lock(&avatar_mu);
    feed_account = text_account;
    feed_plain = older || not_shown >= 3;
    pthread_mutex_unlock(&avatar_mu);
    char *text = voice_state_json();
    cJSON *v = text ? cJSON_Parse(text) : NULL;
    free(text);
    const char *st = cJSON_GetStringValue(cJSON_GetObjectItem(v, "state"));
    const char *channel = cJSON_GetStringValue(cJSON_GetObjectItem(v, "channel"));
    const char state = !st ? '-' : strcmp(st, "connected") == 0 ? 'c'
                       : strcmp(st, "idle") == 0 || strcmp(st, "error") == 0 ? '-' : 'j';
    const char me = cJSON_IsTrue(cJSON_GetObjectItem(v, "deaf")) ? 'd'
                    : (cJSON_IsTrue(cJSON_GetObjectItem(v, "mute")) ||
                       cJSON_IsTrue(cJSON_GetObjectItem(v, "system_mute"))) ? 'm' : 'o';
    const double since = cJSON_GetNumberValue(cJSON_GetObjectItem(v, "since_ms"));
    chat_person people[OVERLAY_PEOPLE] = {0};
    overlay_person shown[MAX_PEOPLE];
    char call[64] = "";
    snprintf(cur_call.channel, sizeof cur_call.channel, "%s",
             state != '-' && channel && strlen(channel) < sizeof cur_call.channel ? channel : "");
    cur_call.since_ms = since > 0 ? (uint64_t)since : 0;
    const int others = state != '-' && channel ?
        chat_call_people(channel, call, sizeof call, cur_call.server, people + 1, OVERLAY_PEOPLE - 1, people) : 0;
    snprintf(cur_call.name, sizeof cur_call.name, "%s", call);
    const int first = people[0].id[0] ? 0 : 1;
    cur_call.count = others + 1 - first;
    int talking = 0, count = 0;
    for (int i = first; i <= others; i++) {
        overlay_member *m = cur_call.people + i - first;
        overlay_person *p = &m->person;
        snprintf(p->id, sizeof p->id, "%s", people[i].id);
        snprintf(p->name, sizeof p->name, "%s", people[i].name);
        overlay_avatar(&people[i], p->avatar, sizeof p->avatar);
        m->self = i == 0;
        p->flag = m->self ? (me == 'o' ? '-' : me) : people[i].deaf ? 'd' : people[i].muted ? 'm' : '-';
        const voice_person saved = voice_people_get(p->id);
        m->volume = saved.volume;
        m->muted = saved.muted;
        // text.bin still uses only the first eight others in voice-state order.
        if (!m->self && count < MAX_PEOPLE) {
            shown[count] = *p;
            if (speaking(cJSON_GetObjectItem(v, "speaking"), p->id)) {
                shown[count].flag = 't';
                talking = 1;
            }
            count++;
        }
    }
    // set_voice re-appends even a mic update. Keep self first and sort the rest only in chat.bin.
    qsort(cur_call.people + (1 - first), (size_t)others, sizeof cur_call.people[0], by_person_id);
    cJSON_Delete(v);
    pthread_mutex_lock(&avatar_mu);
    memcpy(avatar_want, people + first, sizeof(chat_person) * (size_t)cur_call.count);
    avatar_count = cur_call.count;
    pthread_mutex_unlock(&avatar_mu);

    char timer[16] = "";
    if (state == 'c' && since > 0)
        clock_text(timer, sizeof timer, (long)((double)time(NULL) - since / 1000.0));
    char live[16] = "";
    if (strcmp(stream_state(), "live") == 0) {
        const time_t now = time(NULL);
        if (!*live_since)
            *live_since = now;
        clock_text(live, sizeof live, (long)(now - *live_since));
    } else
        *live_since = 0;
    // Settings: 0 off, 1 while someone talks, 2 always (the UI still needs a talker).
    const int pref = prefs_get("overlay_glance");
    const int glance = overlay_glance_enabled(pref, talking);
    int w = 0, h = 0, fps = 0;
    bc_profile(&w, &h, &fps);
    char quality[24];
    snprintf(quality, sizeof quality, "%dp \xc2\xb7 %d fps", h, fps);
    // The quick settings' values by slot, the order discord_app.inc reads them in.
#define KEY(group, key, title, type, min, max, def, names, scale, unit, slot, where) [slot] = #key,
#define NO_KEY(...)
    static const char *const keys[] = {SETTINGS_MODEL(KEY, NO_KEY)};
    _Static_assert(sizeof keys / sizeof *keys == SETTINGS_SLOTS, "a slot is missing or used twice");
    char settings[96];
    int n = 0;
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        n += snprintf(settings + n, sizeof settings - (size_t)n, "%s%d", i ? "." : "",
                      strcmp(keys[i], "theme") ? prefs_get(keys[i]) : shown_theme());
    // Last, the language to show: always a real one, so the overlay needs no system call. Marked, so
    // an overlay from before the next setting still finds it.
    snprintf(settings + n, sizeof settings - (size_t)n, ".L%d", console_language());
    overlay_headset bt = {0};
    cJSON *hs = hs_state_json();
    bt.on = cJSON_IsTrue(cJSON_GetObjectItem(hs, "on"));
    if (bt.on && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(hs, "headset"), "airpods")))
        bt.on = 2; // AirPods connected: Call mode can offer High quality
    const char *addr = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(hs, "headset"), "addr"));
    snprintf(bt.connected, sizeof bt.connected, "%s", addr ? addr : "");
    cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(hs, "devices"))
        if (bt.count < 4 && cJSON_IsTrue(cJSON_GetObjectItem(d, "paired"))) {
            const char *a = cJSON_GetStringValue(cJSON_GetObjectItem(d, "addr")),
                       *nm = cJSON_GetStringValue(cJSON_GetObjectItem(d, "name"));
            snprintf(bt.addr[bt.count], sizeof bt.addr[0], "%s", a ? a : "");
            snprintf(bt.name[bt.count], sizeof bt.name[0], "%s", nm && nm[0] ? nm : "Headset");
            bt.count++;
        }
    char audio[OVERLAY_AUDIO_MAX];
    audio_now(hs, audio, sizeof audio);
    cJSON_Delete(hs);
    overlay_line(line, cap - 2, state, me, glance, live, live[0] ? stream_viewers() : 0, call, timer, quality, settings,
                 &bt, shown, count, older ? "" : audio);
    overlay_own_status(line, cap, chat_own_status());
    // The beat: a digit after the state ("3|c7|...") that changes every second, so the line is
    // rewritten while the core lives; the overlay goes inert when it stops (crash, kill).
    const size_t len = strlen(line);
    if (len >= 3 && len + 2 <= (size_t)cap) {
        memmove(line + 4, line + 3, len - 2);
        line[3] = (char)('0' + (mono_ms() / 1000) % 10);
    }
}

static int write_line(const char *line)
{
    return write_line_live_to(OVERLAY_DIR, line);
}
#endif

#if defined(__PROSPERO__) || defined(OVERLAY_ACCOUNT_TEST)
// ---- the Chat and Mentions tabs ------------------------------------------------------------
// One chat is shown: an Open chat's (until closed), else the call's own, else the channel the
// app showed last. Its latest messages are fetched on a thread when it changes, live ones come from the
// gateway (on_message); the mentions come from Discord's inbox once per account, then live. chat.bin has both.
static pthread_mutex_t chat_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t rooms_until; // renew only while Rooms is visible; a lost close cannot leave it running
static overlay_chat chat_state;              // chat_mu: msgs of chat_chan, and the mentions
static char chat_chan[24], loaded_focus[24]; // the channel the messages are of, the message they were fetched around
static char app_chan[24];                    // the channel the app showed last
static char open_chan[24], open_focus[24];   // Open chat's channel and message
static char call_chan[24];                   // current call channel, mirrored under chat_mu
static int open_rev; // Open chat commands so far (in the feed: a repeat of the same one still changes it)
static int fetch_busy;
static uint64_t fetch_seq;
static char fetch_chan[24], fetch_around[24];
static overlay_msg fetch_live[OVERLAY_MSGS];
static int fetch_nlive;
typedef struct fetch_change {
    struct fetch_change *next;
    char id[24], text[sizeof(((overlay_msg *)0)->text)];
    int deleted;
} fetch_change;
static fetch_change *fetch_changes;
static int fetch_changes_failed;

static void fetch_changes_clear(void)
{
    while (fetch_changes) {
        fetch_change *next = fetch_changes->next;
        free(fetch_changes);
        fetch_changes = next;
    }
    fetch_changes_failed = 0;
}

static void fetch_change_record(const char *id, const char *text)
{
    fetch_change *c;
    for (c = fetch_changes; c; c = c->next)
        if (strcmp(c->id, id) == 0)
            break;
    if (!c) {
        c = calloc(1, sizeof *c);
        if (!c) {
            fetch_changes_failed = 1; // Retry rather than install a snapshot missing gateway changes.
            return;
        }
        snprintf(c->id, sizeof c->id, "%s", id);
        c->next = fetch_changes;
        fetch_changes = c;
    }
    if (text)
        snprintf(c->text, sizeof c->text, "%s", text);
    else
        c->deleted = 1;
}

static int fetch_deleted(const char *id)
{
    for (fetch_change *c = fetch_changes; c; c = c->next)
        if (c->deleted && strcmp(c->id, id) == 0)
            return 1;
    return 0;
}

static char fail_chan[24];
static time_t fail_at;
static uint64_t account_gen = 1; // bumped on overlay_account_reset(): invalidates in-flight jobs and re-arms mentions
static uint64_t mentions_done_gen;
static uint64_t epoch_base; // this core's start: the overlay stays loaded and keeps drafts, the next core counts anew

static int account_epoch(uint64_t gen)
{
    return (int)((epoch_base + gen) % 2147483646) + 1;
}

static void current_chat_target_locked(const char **target, const char **around)
{
    *target = open_chan[0] ? open_chan : call_chan[0] ? call_chan : app_chan;
    *around = open_chan[0] ? open_focus : "";
}

// Called under chat_mu: call transitions only change the fallback, never an explicit choice.
static void chat_call_channel_locked(const char *channel)
{
    snprintf(call_chan, sizeof call_chan, "%s", channel);
}

static void chat_destination_title(char *out, size_t cap, const chat_place *place, const char *channel)
{
    if (!place)
        snprintf(out, cap, "Channel %s", channel);
    else
        snprintf(out, cap, "%s%s%s", place->dm || place->voice ? "" : "#", place->name, place->voice ? " (voice)" : ""); // PUI font has no emoji
}

static int msg_id_newer(const char *a, const char *b)
{
    return strtoull(a, NULL, 10) > strtoull(b, NULL, 10);
}

static void outgoing_drop_stale(uint64_t keep_gen);

void overlay_note_channel(const char *channel_id)
{
    if (!channel_id || strlen(channel_id) >= sizeof app_chan)
        return;
    pthread_mutex_lock(&chat_mu);
    if (strcmp(app_chan, channel_id) != 0) {
        snprintf(app_chan, sizeof app_chan, "%s", channel_id);
    }
    pthread_mutex_unlock(&chat_mu);
}

void overlay_account_reset(void)
{
    // Revoke the old token before new-generation jobs can start during controller handback.
    chat_set_token("");
    pthread_mutex_lock(&chat_mu);
    const uint64_t next_gen = ++account_gen;
    const int target_revision = chat_state.target_rev == 2147483647 ? 1 : chat_state.target_rev + 1;
    memset(&chat_state, 0, sizeof chat_state);
    rooms_until = 0;
    chat_state.target_rev = target_revision;
    chat_state.account_epoch = account_epoch(next_gen);
    chat_chan[0] = loaded_focus[0] = 0;
    app_chan[0] = 0;
    open_chan[0] = open_focus[0] = 0;
    call_chan[0] = 0;
    fail_chan[0] = 0;
    fail_at = 0;
    fetch_busy = 0;
    fetch_seq++;
    fetch_chan[0] = fetch_around[0] = 0;
    fetch_nlive = 0;
    fetch_changes_clear();
    open_rev++;
    pthread_mutex_unlock(&chat_mu);
    outgoing_drop_stale(next_gen);
#ifdef __PROSPERO__
    pthread_mutex_lock(&avatar_mu);
    avatar_count = wanted_count = 0;
    extra_count = 0;
    // The text pictures are parts of the old account's messages.
    text_account++;
    text_count = 0;
    memset(&reader_page, 0, sizeof reader_page);
    memset(kept, 0, sizeof kept);
    clear_texts();
    pthread_mutex_unlock(&avatar_mu);
#endif
}

// A message as the feed lists it. Not under chat_mu: it takes the chat's own lock.
static void to_msg(const chat_msg *m, overlay_msg *out)
{
    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", m->id);
    snprintf(out->author, sizeof out->author, "%s", m->author);
    snprintf(out->ahash, sizeof out->ahash, "%s", m->avatar);
    snprintf(out->name, sizeof out->name, "%s", m->name);
    plain_letters(m->text, out->text, sizeof out->text);
    out->at = m->at;
    out->mine = m->mine;
}

static void to_mention(const chat_msg *m, overlay_mention *out)
{
    memset(out, 0, sizeof *out);
    chat_place p;
    snprintf(out->id, sizeof out->id, "%s", m->id);
    snprintf(out->chan, sizeof out->chan, "%s", m->channel);
    snprintf(out->author, sizeof out->author, "%s", m->author);
    snprintf(out->ahash, sizeof out->ahash, "%s", m->avatar);
    snprintf(out->name, sizeof out->name, "%s", m->name);
    snprintf(out->text, sizeof out->text, "%.*s", (int)sizeof out->text - 1, m->text);
    out->at = m->at ? m->at : time(NULL);
    if (!chat_place_of(m->channel, &p))
        snprintf(out->place, sizeof out->place, "Mention");
    else if (p.dm) {
        snprintf(out->place, sizeof out->place, "Direct message");
        out->dm = 1;
    } else
        snprintf(out->place, sizeof out->place, "%s \xc2\xb7 %s%s%s", p.server, p.voice ? "" : "#", p.name, p.voice ? " (voice)" : "");
}

// The mention with this id got a new text, or was deleted (NULL). chat_mu held.
static void mention_change(const char *id, const char *text)
{
    for (int i = 0; i < chat_state.nmen; i++) {
        overlay_mention *m = chat_state.men + i;
        if (strcmp(m->id, id) != 0)
            continue;
        if (text) {
            snprintf(m->text, sizeof m->text, "%.*s", (int)sizeof m->text - 1, text);
            return;
        }
        memmove(m, m + 1, (size_t)(chat_state.nmen - i - 1) * sizeof *m);
        chat_state.nmen--;
        if (i < chat_state.unseen) // the newest are the unseen ones
            chat_state.unseen--;
        return;
    }
}

// A message event from the gateway (gateway thread).
static void on_message(const char *type, cJSON *d, int mention)
{
    if (strcmp(type, "READY") == 0) { // a new session: what was sent in between never comes, so load again
        pthread_mutex_lock(&chat_mu);
        chat_chan[0] = loaded_focus[0] = 0;
        fetch_busy = 0;
        fetch_seq++;
        fetch_chan[0] = fetch_around[0] = 0;
        fetch_nlive = 0;
        fetch_changes_clear();
        pthread_mutex_unlock(&chat_mu);
        return;
    }
    const char *chan = cJSON_GetStringValue(cJSON_GetObjectItem(d, "channel_id")),
               *id = cJSON_GetStringValue(cJSON_GetObjectItem(d, "id"));
    if (!chan || !id || strlen(id) >= sizeof(((overlay_msg *)0)->id))
        return;
    pthread_mutex_lock(&chat_mu);
    const uint64_t gen = account_gen;
    if (strcmp(type, "MESSAGE_DELETE") == 0) {
        mention_change(id, NULL);
        if (strcmp(chan, chat_chan) == 0)
            overlay_msg_remove(&chat_state, id);
        if (fetch_busy && strcmp(chan, fetch_chan) == 0) {
            fetch_change_record(id, NULL);
            for (int i = 0; i < fetch_nlive; i++)
                if (strcmp(fetch_live[i].id, id) == 0) {
                    memmove(fetch_live + i, fetch_live + i + 1, (size_t)(fetch_nlive - i - 1) * sizeof *fetch_live);
                    fetch_nlive--;
                    break;
                }
        }
        pthread_mutex_unlock(&chat_mu);
        return;
    }
    pthread_mutex_unlock(&chat_mu);
    chat_msg m;
    if (!cJSON_GetObjectItem(d, "content") || !chat_msg_read(d, &m))
        return; // an update without text (an embed arriving) changes nothing here
    overlay_msg om;
    overlay_mention men;
    to_msg(&m, &om);
    const int edit = strcmp(type, "MESSAGE_UPDATE") == 0;
    if (!edit && mention)
        to_mention(&m, &men);
    pthread_mutex_lock(&chat_mu);
    if (account_gen == gen) {
        if (edit)
            mention_change(m.id, m.text);
        if (strcmp(m.channel, chat_chan) == 0) {
            if (edit)
                overlay_msg_edit(&chat_state, om.id, om.text);
            else
                overlay_msg_add(&chat_state, &om);
        }
        if (fetch_busy && strcmp(m.channel, fetch_chan) == 0 && edit)
            fetch_change_record(om.id, om.text);
        if (fetch_busy && !fetch_around[0] && strcmp(m.channel, fetch_chan) == 0) {
            int found = 0;
            for (int i = 0; i < fetch_nlive; i++)
                if (strcmp(fetch_live[i].id, om.id) == 0) {
                    if (edit)
                        snprintf(fetch_live[i].text, sizeof fetch_live[i].text, "%s", om.text);
                    found = 1;
                    break;
                }
            if (!edit && !found) {
                if (fetch_nlive == OVERLAY_MSGS) {
                    memmove(fetch_live, fetch_live + 1, (size_t)(OVERLAY_MSGS - 1) * sizeof *fetch_live);
                    fetch_nlive--;
                }
                fetch_live[fetch_nlive++] = om;
            }
        }
        if (!edit && mention && overlay_mention_add(&chat_state, &men))
            chat_state.unseen++;
    }
    pthread_mutex_unlock(&chat_mu);
}

typedef struct {
    char chan[24], around[24];
    uint64_t gen, seq;
} fetch_job;

// The latest messages of a channel (around a message, for Open chat), off the feed loop.
static void *fetch_thread(void *arg)
{
    fetch_job job = *(fetch_job *)arg;
    free(arg);
    char token[256], path[160];
    chat_token(token, sizeof token);
    if (!token[0]) {
        pthread_mutex_lock(&chat_mu);
        if (job.gen == account_gen && (job.seq == 0 || job.seq == fetch_seq)) {
            fetch_busy = 0;
            fetch_chan[0] = fetch_around[0] = 0;
            fetch_nlive = 0;
            fetch_changes_clear();
        }
        pthread_mutex_unlock(&chat_mu);
        return NULL;
    }
    if (job.around[0])
        snprintf(path, sizeof path, "/channels/%s/messages?limit=%d&around=%s", job.chan, OVERLAY_MSGS, job.around);
    else
        snprintf(path, sizeof path, "/channels/%s/messages?limit=%d", job.chan, OVERLAY_MSGS);
    http_response r = http_request("GET", path, NULL, token);
    cJSON *list = r.status == 200 && r.body ? cJSON_Parse(r.body) : NULL;
    free(r.body);
    overlay_msg got[OVERLAY_MSGS]; // per-thread so an old-generation fetch cannot race a new one
    int n = 0;
    cJSON *one;
    cJSON_ArrayForEach(one, list) // newest first
    {
        chat_msg m;
        if (n < OVERLAY_MSGS && chat_msg_read(one, &m))
            to_msg(&m, &got[n++]);
    }
    const int ok = cJSON_IsArray(list);
    cJSON_Delete(list);
    pthread_mutex_lock(&chat_mu);
    if (job.gen == account_gen) {
        const char *want_chan = "", *want_around = "";
        current_chat_target_locked(&want_chan, &want_around);
        const int matches = (job.seq == 0 || job.seq == fetch_seq) &&
                            strcmp(job.chan, want_chan) == 0 && strcmp(job.around, want_around) == 0;
        if (matches) {
            if (ok && !fetch_changes_failed) {
                overlay_msg live[OVERLAY_MSGS];
                int nlive = 0;
                if (!job.around[0]) {
                    if (strcmp(chat_chan, job.chan) == 0) {
                        nlive = chat_state.nmsg < OVERLAY_MSGS ? chat_state.nmsg : OVERLAY_MSGS;
                        memcpy(live, chat_state.msgs, (size_t)nlive * sizeof *live);
                    } else if ((job.seq == 0 || job.seq == fetch_seq) && strcmp(fetch_chan, job.chan) == 0) {
                        nlive = fetch_nlive < OVERLAY_MSGS ? fetch_nlive : OVERLAY_MSGS;
                        memcpy(live, fetch_live, (size_t)nlive * sizeof *live);
                    }
                }
                chat_state.nmsg = 0;
                for (int i = n - 1; i >= 0; i--) // oldest first, the ids that came live meanwhile kept once
                    if (!fetch_deleted(got[i].id))
                        overlay_msg_add(&chat_state, &got[i]);
                const char *newest_got = n > 0 ? got[0].id : NULL;
                for (int i = 0; i < nlive; i++)
                    if (!fetch_deleted(live[i].id) && (!newest_got || msg_id_newer(live[i].id, newest_got)))
                        overlay_msg_add(&chat_state, &live[i]);
                for (fetch_change *c = fetch_changes; c; c = c->next)
                    if (!c->deleted)
                        overlay_msg_edit(&chat_state, c->id, c->text);
                snprintf(chat_chan, sizeof chat_chan, "%s", job.chan);
                snprintf(loaded_focus, sizeof loaded_focus, "%s", job.around);
            } else {
                snprintf(fail_chan, sizeof fail_chan, "%s", job.chan);
                fail_at = time(NULL);
                LOG("overlay: chat %s not fetched (%d)", job.chan, r.status);
            }
        }
        if (job.seq == 0 || job.seq == fetch_seq) {
            fetch_busy = 0;
            fetch_chan[0] = fetch_around[0] = 0;
            fetch_nlive = 0;
            fetch_changes_clear();
        }
    }
    pthread_mutex_unlock(&chat_mu);
    return NULL;
}

// One inbox mentions check for the current account generation.
// Returns 1 when done for this generation, 0 when not ready or switched mid-fetch, -1 on HTTP error.
static int mentions_step(uint64_t *checked_gen)
{
    char token[256], me[24];
    pthread_mutex_lock(&chat_mu);
    const uint64_t gen = account_gen;
    const int done = mentions_done_gen == gen;
    pthread_mutex_unlock(&chat_mu);
    if (checked_gen)
        *checked_gen = gen;
    if (done)
        return 1;
    if (!chat_me_id(me, sizeof me))
        return 0;
    chat_token(token, sizeof token);
    if (!token[0])
        return 0;
    http_response r = http_request("GET", "/users/@me/mentions?limit=25&roles=true&everyone=true", NULL, token);
    cJSON *list = r.status == 200 && r.body ? cJSON_Parse(r.body) : NULL;
    free(r.body);
    if (cJSON_IsArray(list)) {
        int stale = 0;
        cJSON *one;
        cJSON_ArrayForEach(one, list)
        {
            chat_msg m;
            overlay_mention men;
            if (!chat_msg_read(one, &m))
                continue;
            to_mention(&m, &men);
            pthread_mutex_lock(&chat_mu);
            if (account_gen != gen)
                stale = 1;
            else
                overlay_mention_add(&chat_state, &men); // not unseen: they were there before
            pthread_mutex_unlock(&chat_mu);
            if (stale)
                break;
        }
        cJSON_Delete(list);
        if (stale)
            return 0;
        pthread_mutex_lock(&chat_mu);
        if (account_gen == gen)
            mentions_done_gen = gen;
        else
            stale = 1;
        pthread_mutex_unlock(&chat_mu);
        return stale ? 0 : 1;
    }
    cJSON_Delete(list);
    LOG("overlay: mentions not fetched (%d)", r.status);
    return -1;
}

#ifdef __PROSPERO__
// The inbox, once per account (retried every 30 s until it comes): the mentions from before the core ran.
static void *mentions_thread(void *arg)
{
    (void)arg;
    while (!feed_wait_ms(5000)) {
        uint64_t gen = 0;
        if (mentions_step(&gen) < 0) {
            for (int i = 0; i < 25; i++) {
                if (feed_wait_ms(1000))
                    goto done;
                pthread_mutex_lock(&chat_mu);
                const int changed = account_gen != gen;
                pthread_mutex_unlock(&chat_mu);
                if (changed)
                    break;
            }
        }
    }
done:
    feed_mark_exited(&mentions_exited);
    return NULL;
}
#endif

// R20-16: bounded reader request; ID 0 retires the full-text record.
static void read_mention(const char *id)
{
    const size_t len = strlen(id);
    if (!len || len >= sizeof chat_state.reader_id || strspn(id, "0123456789") != len) return;
    pthread_mutex_lock(&chat_mu);
    snprintf(chat_state.reader_id, sizeof chat_state.reader_id, "%s", strcmp(id, "0") ? id : "");
    if (strcmp(id, "0")) { chat_state.unseen = 0; rooms_until = 0; }
    pthread_mutex_unlock(&chat_mu);
}

// Open chat (cmd.bin "chat <channel> <message>"): digits only, both.
static void open_chat(const char *what)
{
    char chan[32], msg[32];
    if (sscanf(what, "%31s %31s", chan, msg) != 2) {
        LOG("overlay: chat command not valid");
        return;
    }
    const size_t chan_len = strlen(chan), msg_len = strlen(msg);
    if (strspn(chan, "0123456789") != chan_len || strspn(msg, "0123456789") != msg_len ||
        chan_len >= sizeof open_chan || msg_len >= sizeof open_focus) {
        LOG("overlay: chat command not valid");
        return;
    }
    pthread_mutex_lock(&chat_mu);
    chat_state.reader_id[0] = 0;
    memcpy(open_chan, chan, chan_len + 1);
    memcpy(open_focus, msg, msg_len + 1);
    open_rev++;
    chat_state.unseen = 0; // Open chat is pressed on the Mentions tab: they were seen (a "seen" sent just before is overwritten in cmd.bin)
    fail_chan[0] = 0;
    pthread_mutex_unlock(&chat_mu);
}

// R20-17: fetch a bounded page outside chat_mu, reject stale account results.
static void targets_page(int offset)
{
    if (offset < 0 || offset > 100000 || offset % OVERLAY_TARGETS) return;
    char context[24], fallback[24], app_context[24];
    pthread_mutex_lock(&chat_mu);
    const uint64_t gen = account_gen;
    const char *target, *around;
    current_chat_target_locked(&target, &around);
    snprintf(context, sizeof context, "%s", target);
    snprintf(fallback, sizeof fallback, "%s", call_chan[0] ? call_chan : app_chan);
    snprintf(app_context, sizeof app_context, "%s", app_chan);
    pthread_mutex_unlock(&chat_mu);
    chat_place place;
    if (!chat_place_of(fallback, &place) || place.dm)
        snprintf(fallback, sizeof fallback, "%s", app_context);
    chat_target page[OVERLAY_TARGETS]; int total = 0;
    int n = chat_target_page(context, fallback, offset, page, OVERLAY_TARGETS, &total);
    if (offset >= total && offset) { // a deletion can invalidate the requested page
        offset = total ? ((total - 1) / OVERLAY_TARGETS) * OVERLAY_TARGETS : 0;
        n = chat_target_page(context, fallback, offset, page, OVERLAY_TARGETS, &total);
    }
    pthread_mutex_lock(&chat_mu);
    if (gen == account_gen) {
        chat_state.target_rev = chat_state.target_rev == 2147483647 ? 1 : chat_state.target_rev + 1;
        chat_state.targets_loaded = 1;
        chat_state.ntargets = n;
        chat_state.target_offset = offset;
        chat_state.target_total = total;
        for (int i = 0; i < n; i++) {
            chat_state.targets[i].readonly = page[i].readonly;
            snprintf(chat_state.targets[i].chan, sizeof chat_state.targets[i].chan, "%s", page[i].chan);
            snprintf(chat_state.targets[i].title, sizeof chat_state.targets[i].title, "%s", page[i].title);
            snprintf(chat_state.targets[i].sub, sizeof chat_state.targets[i].sub, "%s", page[i].sub);
        }
    }
    pthread_mutex_unlock(&chat_mu);
}
static void pick_target(const char *id)
{
    const size_t len = strlen(id);
    if (!len || len >= sizeof open_chan || strspn(id, "0123456789") != len) return;
    pthread_mutex_lock(&chat_mu);
    for (int i = 0; i < chat_state.ntargets; i++) {
        if (chat_state.targets[i].readonly || strcmp(id, chat_state.targets[i].chan)) continue;
        snprintf(open_chan, sizeof open_chan, "%s", id);
        open_focus[0] = fail_chan[0] = chat_state.reader_id[0] = 0;
        open_rev++;
        break;
    }
    pthread_mutex_unlock(&chat_mu);
}

// Square on the Chat tab: Open chat's choice ends; the call's chat, or the app's, shows again.
static void chat_back(void)
{
    pthread_mutex_lock(&chat_mu);
    open_chan[0] = open_focus[0] = chat_state.reader_id[0] = 0;
    open_rev++;
    fail_chan[0] = 0;
    pthread_mutex_unlock(&chat_mu);
}

static void mentions_seen(void)
{
    pthread_mutex_lock(&chat_mu);
    chat_state.unseen = 0;
    pthread_mutex_unlock(&chat_mu);
}
// A typed message, posted from its own thread: the feed writes the overlay's beat every second
// and a slow request must not stall it.
typedef struct {
    uint64_t gen;
    char token[256];
    char channel[32];
    char text[];
} outgoing;

static void send_failed(uint64_t gen, const char *channel, const char *reason, int status)
{
    pthread_mutex_lock(&chat_mu);
    if (gen == account_gen) {
        if (status)
            snprintf(chat_state.send_error, sizeof chat_state.send_error,
                     "Send failed: HTTP %d (channel %s)", status, channel);
        else
            snprintf(chat_state.send_error, sizeof chat_state.send_error,
                     "Send failed: %s (channel %s)", reason, channel);
    }
    pthread_mutex_unlock(&chat_mu);
}

static void *post_thread(void *arg)
{
    outgoing *m = arg;
    pthread_mutex_lock(&chat_mu);
    const int stale = m->gen != account_gen;
    pthread_mutex_unlock(&chat_mu);
    if (stale || !m->token[0]) {
        send_failed(m->gen, m->channel, "account changed", 0);
        free(m); return NULL;
    }
    char path[64];
    char *json = chat_message_json(m->channel, m->text, NULL, NULL, NULL);
    snprintf(path, sizeof path, "/channels/%s/messages", m->channel);
    http_response r = http_request("POST", path, json, m->token);
    LOG("overlay: message of %zu bytes to %s -> %d", strlen(m->text), m->channel, r.status);
    if (r.status < 200 || r.status >= 300)
        send_failed(m->gen, m->channel, "request failed", r.status);
    else { // a later success replaces an old failure
        pthread_mutex_lock(&chat_mu);
        if (m->gen == account_gen)
            chat_state.send_error[0] = 0;
        pthread_mutex_unlock(&chat_mu);
    }
    free(r.body);
    free(json);
    free(m);
    return NULL;
}

static outgoing *outgoing_new(const char *channel, const char *text)
{
    outgoing *m = malloc(sizeof *m + strlen(text) + 1);
    if (!m) return NULL;
    pthread_mutex_lock(&chat_mu);
    m->gen = account_gen;
    chat_token(m->token, sizeof m->token);
    pthread_mutex_unlock(&chat_mu);
    if (!m->token[0]) { free(m); return NULL; }
    snprintf(m->channel, sizeof m->channel, "%s", channel);
    strcpy(m->text, text);
    return m;
}

// Single persistent sender thread with a bounded queue: replaces per-message detached threads.
#define OVERLAY_POST_Q_CAP 16
static pthread_mutex_t post_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t post_cv = PTHREAD_COND_INITIALIZER;
static outgoing *post_q[OVERLAY_POST_Q_CAP];
static int post_head, post_count, post_stop, post_started, post_exited;
static pthread_t post_tid;

static int outgoing_enqueue(outgoing *m)
{
    if (!m)
        return -1;
    pthread_mutex_lock(&post_mu);
    if (post_stop || post_count >= OVERLAY_POST_Q_CAP) {
        const int stopping = post_stop;
        pthread_mutex_unlock(&post_mu);
        LOG("overlay: message dropped, %s", stopping ? "shutting down" : "send queue full");
        send_failed(m->gen, m->channel, stopping ? "shutting down" : "queue full", 0);
        free(m);
        return -1;
    }
    post_q[(post_head + post_count) % OVERLAY_POST_Q_CAP] = m;
    post_count++;
    pthread_cond_signal(&post_cv);
    pthread_mutex_unlock(&post_mu);
    return 0;
}

// The keyboard binds the displayed destination when opened. Never resolve it again here.
static void send_text(const char *text, const char *target)
{
    pthread_mutex_lock(&chat_mu);
    const uint64_t gen = account_gen;
    pthread_mutex_unlock(&chat_mu);
    const size_t n = target ? strlen(target) : 0;
    if (!n || n >= sizeof(((overlay_outbox *)0)->channel) || strspn(target, "0123456789") != n) {
        send_failed(gen, "?", "no destination", 0);
        return;
    }
    outgoing *m = outgoing_new(target, text);
    if (!m) {
        send_failed(gen, target, "cannot queue message", 0);
        return;
    }
    (void)outgoing_enqueue(m);
}

static void outgoing_drop_stale(uint64_t keep_gen)
{
    pthread_mutex_lock(&post_mu);
    int kept = 0;
    for (int i = 0; i < post_count; i++) {
        outgoing *m = post_q[(post_head + i) % OVERLAY_POST_Q_CAP];
        if (m->gen == keep_gen)
            post_q[(post_head + kept++) % OVERLAY_POST_Q_CAP] = m;
        else
            free(m);
    }
    post_count = kept;
    if (post_count == 0)
        post_head = 0;
    pthread_mutex_unlock(&post_mu);
}

static void *post_worker(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&post_mu);
        while (!post_stop && post_count == 0)
            pthread_cond_wait(&post_cv, &post_mu);
        if (post_stop) {
            for (int i = 0; i < post_count; i++) {
                outgoing *dropped = post_q[(post_head + i) % OVERLAY_POST_Q_CAP];
                send_failed(dropped->gen, dropped->channel, "shutting down", 0);
                free(dropped);
            }
            post_head = post_count = 0;
            post_exited = 1;
            pthread_cond_broadcast(&post_cv);
            pthread_mutex_unlock(&post_mu);
            return NULL;
        }
        outgoing *m = post_q[post_head];
        post_head = (post_head + 1) % OVERLAY_POST_Q_CAP;
        post_count--;
        pthread_mutex_unlock(&post_mu);
        post_thread(m);
    }
}

typedef int (*overlay_thread_create_fn)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
static overlay_thread_create_fn overlay_thread_create = pthread_create;

static void overlay_join_or_detach(pthread_t tid, int *started, int exited, const char *name)
{
    if (!*started)
        return;
    *started = 0;
    if (exited)
        pthread_join(tid, NULL);
    else {
        LOG("overlay: %s worker still running on shutdown; detaching", name);
        pthread_detach(tid);
    }
}

static void overlay_stop_workers(const char *dir)
{
    const uint64_t deadline = mono_ms() + 2000;
    pthread_mutex_lock(&feed_mu);
    feed_quitting = 1;
    pthread_cond_broadcast(&feed_cv);
    pthread_mutex_unlock(&feed_mu);

    pthread_mutex_lock(&post_mu);
    post_stop = 1;
    pthread_cond_broadcast(&post_cv);
    pthread_mutex_unlock(&post_mu);

    idle_write_start(dir);
    for (;;) {
        pthread_mutex_lock(&feed_mu);
        const int f_done = !feed_started || feed_exited;
        const int a_done = !avatar_started || avatar_exited;
        const int m_done = !mentions_started || mentions_exited;
        const int idle_done = !idle_pending;
        pthread_mutex_unlock(&feed_mu);
        pthread_mutex_lock(&post_mu);
        const int p_done = !post_started || post_exited;
        pthread_mutex_unlock(&post_mu);
        if ((f_done && a_done && m_done && p_done && idle_done) || mono_ms() >= deadline)
            break;
        usleep(10000);
    }

    pthread_mutex_lock(&feed_mu);
    const int f_exited = feed_exited, a_exited = avatar_exited, m_exited = mentions_exited;
    pthread_mutex_unlock(&feed_mu);
    pthread_mutex_lock(&post_mu);
    const int p_exited = post_exited;
    pthread_mutex_unlock(&post_mu);

    overlay_join_or_detach(feed_tid, &feed_started, f_exited, "feed");
    overlay_join_or_detach(post_tid, &post_started, p_exited, "post");
    overlay_join_or_detach(avatar_tid, &avatar_started, a_exited, "avatar");
    overlay_join_or_detach(mentions_tid, &mentions_started, m_exited, "mentions");
}

void overlay_shutdown(void)
{
    overlay_stop_workers(OVERLAY_DIR); // the overlay stays loaded; it hides until the core is back
}

static int overlay_start_workers(void *(*feed_fn)(void *), void *(*avatar_fn)(void *), void *(*mentions_fn)(void *))
{
    pthread_mutex_lock(&feed_mu);
    if (idle_pending) {
        pthread_mutex_unlock(&feed_mu);
        return -1;
    }
    feed_quitting = 0;
    feed_started = feed_exited = 0;
    avatar_started = avatar_exited = 0;
    mentions_started = mentions_exited = 0;
    pthread_mutex_unlock(&feed_mu);

    pthread_mutex_lock(&post_mu);
    post_stop = 0;
    post_started = post_exited = 0;
    pthread_mutex_unlock(&post_mu);

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return -1;
    pthread_attr_setstacksize(&attr, 256 * 1024);

    int ok = 1;
    if (overlay_thread_create(&feed_tid, &attr, feed_fn, NULL) == 0)
        feed_started = 1;
    else
        ok = 0;
    if (ok) {
        if (overlay_thread_create(&post_tid, &attr, post_worker, NULL) == 0)
            post_started = 1;
        else
            ok = 0;
    }
    if (ok) {
        if (overlay_thread_create(&avatar_tid, &attr, avatar_fn, NULL) == 0)
            avatar_started = 1;
        else
            ok = 0;
    }
    if (ok) {
        if (overlay_thread_create(&mentions_tid, &attr, mentions_fn, NULL) == 0)
            mentions_started = 1;
        else
            ok = 0;
    }
    pthread_attr_destroy(&attr);
    if (!ok) {
        LOG("overlay: worker startup failed; unwinding partial initialization");
        overlay_stop_workers(NULL);
        return -1;
    }
    chat_set_message_sink(on_message);
    return 0;
}

typedef struct {
    uint64_t started;
    uint64_t off_since;
    uint64_t down_since;
    uint64_t reload_at;
    uint64_t launch_retry_at;
    uint64_t stopped_gen;       // account_gen when stop_service() ran in this ShellUI session
    uint64_t reload_toggle_gen; // non-zero while a toggle-on-after-stop 5 s reload is armed
    int launched;
    int auto_reloaded;
    int gone; // the home screen process whose end was seen
    int seen; // it ran, whoever loaded it (a core before this one)
    uint64_t settle_until; // a home screen that started by itself takes nothing before
    uint64_t loaded_at;
    int quick_ends; // home screens in a row that ended soon after the overlay was loaded
    int hold; // the home screen is left alone, see overlay_hold()
    int held; // the sign-in page was open, and what waited for its end has not had its time yet
} overlay_lifecycle;

typedef struct {
    int (*launch)(void);
    void (*stop_service)(void);
    int (*reload)(void);
    int (*reload_result)(void);
    int (*running)(void);
    int (*outdated)(void);
    void (*notify)(const char *title, const char *body);
    int (*gone)(void); // the process of the last load when that has ended, else 0
    int (*menu_did)(uint64_t since); // the menu was sent after that and has not stayed: the end is its doing
    uint64_t (*clock)(void);
} overlay_lifecycle_ops;
#define OVERLAY_QUICK_MS 60000
#define OVERLAY_MAX_ENDS 2

// The system UI has started, and nexHEN is done with it.
#define SHELLUI_SETTLE_MS 15000

// While the sign-in page is open: the home screen's end would close the PS5's browser. And what waited for that comes
// at a time nobody expects: loading still goes on in a game or a call (2), reloads wait for its end. What is turned off
// and on in Settings does not wait for that.
static int overlay_hold(overlay_lifecycle *lc, uint64_t now, int signing_in, int (*busy)(void))
{
    if (signing_in)
        return lc->held = 1;
    if (now - lc->started >= 60000)
        lc->held = 0;
    return lc->held && !lc->stopped_gen && !lc->reload_toggle_gen && busy() ? 2 : 0;
}

static void overlay_lifecycle_step(overlay_lifecycle *lc, uint64_t now, uint64_t gen,
                                   int on, int autoload, int up, int reload_busy,
                                   const overlay_lifecycle_ops *ops)
{
    if (lc->hold) { // after the sign-in it goes on as at the start; a reload that was due is said again
        const uint64_t toggled = lc->reload_at ? lc->reload_toggle_gen : 0;
        if (now - lc->started < 60000 || (lc->reload_at && !toggled))
            lc->started = now;
        if (toggled) {
            lc->stopped_gen = toggled;
            lc->reload_toggle_gen = 0;
            lc->launched = 0;
        } else if (lc->reload_at)
            lc->auto_reloaded = 0;
        lc->reload_at = 0;
    }
    if (reload_busy) {
        lc->stopped_gen = 0;
        lc->reload_at = lc->loaded_at = 0;
        lc->quick_ends = 0; // asked for: a new try
    }
    const int result = !reload_busy && ops->reload_result ? ops->reload_result() : 0;
    if (result > 0) {
        lc->launched = 1;
        lc->loaded_at = now;
        lc->reload_toggle_gen = 0;
    } else if (result < 0) {
        lc->launched = lc->auto_reloaded = 0;
        if (lc->reload_toggle_gen)
            lc->stopped_gen = lc->reload_toggle_gen;
        lc->reload_toggle_gen = 0;
        lc->launch_retry_at = now + 10000;
    }
    // Account switch must not inherit a prior user's stop or pending toggle-on reload.
    if (lc->stopped_gen && lc->stopped_gen != gen)
        lc->stopped_gen = 0;
    if (lc->reload_toggle_gen && lc->reload_toggle_gen != gen) {
        lc->launched = 0;
        lc->reload_toggle_gen = 0;
        lc->reload_at = 0;
    }
    if (!on) {
        lc->launch_retry_at = lc->loaded_at = 0;
        lc->quick_ends = 0; // turning it on again is a new try
        if (lc->reload_at) {
            lc->reload_at = 0;
            if (lc->reload_toggle_gen) {
                lc->stopped_gen = lc->reload_toggle_gen;
                lc->reload_toggle_gen = 0;
                lc->launched = 0;
            }
        }
    }
    if (up || reload_busy)
        lc->seen = up && !reload_busy;
    // Its last beat counts for some seconds more: too long for a reload that is due and for the count.
    const int look = !up || lc->reload_at || (lc->loaded_at && now - lc->loaded_at < OVERLAY_QUICK_MS);
    const int gone = look && !reload_busy && ops->gone ? ops->gone() : 0;
    if (gone && gone != lc->gone) {
        // The home screen started again without us: a new one takes the overlay as it is, no reload.
        lc->gone = gone;
        lc->stopped_gen = 0;
        if (lc->loaded_at && now - lc->loaded_at >= OVERLAY_QUICK_MS)
            lc->quick_ends = 0;
        else if (lc->loaded_at && (!ops->menu_did || !ops->menu_did(lc->loaded_at)))
            lc->quick_ends++;
        lc->loaded_at = 0;
        if (lc->launched || lc->seen || lc->reload_at) {
            if (lc->quick_ends < OVERLAY_MAX_ENDS)
                LOG("overlay: the home screen restarted, loading the overlay again");
            else {
                LOG("overlay: the home screen ended soon after loading it, twice: not loading it again");
                if (ops->notify)
                    ops->notify("Dcord", "Overlay stopped. Press \"Reload overlay\" in Settings.");
            }
            lc->launched = lc->seen = 0;
            lc->reload_at = lc->reload_toggle_gen = 0; // done by that restart
            lc->auto_reloaded = 1;
            lc->settle_until = now + SHELLUI_SETTLE_MS;
        }
    }
    lc->off_since = on ? 0 : lc->off_since ? lc->off_since : now; // switched off for a second, not a reload's blip
    lc->down_since = up || reload_busy || lc->hold == 1 ? 0 : lc->down_since ? lc->down_since : now; // a reload is not down

    if (on && !up && !lc->hold && !reload_busy && !lc->reload_at && now >= lc->launch_retry_at && gen && lc->stopped_gen == gen) {
        // Stopped in this ShellUI session: parent.cpp enforces one attempt per ShellUI instance,
        // so turning Overlay back on triggers the existing reload path with its 5 s notice.
        lc->stopped_gen = 0;
        lc->launched = 1;
        lc->auto_reloaded = 1;
        lc->reload_toggle_gen = gen;
        lc->reload_at = now + 5000;
        LOG("overlay: stopped earlier in this session, reloading the home screen in 5 s");
        if (ops->notify)
            ops->notify("Dcord", "Reloading the home screen in 5 seconds to load the overlay.");
    } else if (on && !reload_busy && !lc->launched && lc->quick_ends < OVERLAY_MAX_ENDS && !lc->reload_at && lc->stopped_gen != gen &&
               lc->down_since && now >= lc->launch_retry_at && now >= lc->settle_until && now - lc->down_since > 3000) {
        if (ops->launch()) // one already running (a core before this one loaded it) is used as it is
            lc->launched = 1, lc->loaded_at = ops->clock ? ops->clock() : now; // sending it can take seconds
        else
            lc->launch_retry_at = now + 10000;
    } else if (!on && lc->off_since && now - lc->off_since > 1000 && up && !reload_busy) {
        ops->stop_service(); // switched off in Settings
        lc->launched = 0;
        lc->stopped_gen = ops->gone && ops->gone() ? 0 : gen; // only its last beat still counts: nothing to reload
    } else if (on && lc->launched && !lc->hold && !lc->auto_reloaded && !reload_busy && !lc->reload_at && autoload &&
               now >= lc->launch_retry_at && now - lc->started < 60000 && lc->down_since && now - lc->down_since > 10000) {
        // Load at start: only while this core starts (it outlives the app), and only after the
        // overlay stayed down for 10 s (the launch was refused: this home screen had one).
        lc->auto_reloaded = 1;
        lc->reload_at = now + 5000;
        LOG("overlay: not loaded at start, reloading the home screen in 5 s");
        if (ops->notify)
            ops->notify("Dcord", "Reloading the home screen in 5 seconds to load the overlay.");
    } else if (on && up && !lc->hold && !lc->auto_reloaded && !reload_busy && !lc->reload_at &&
               now >= lc->launch_retry_at && now - lc->started < 60000 && ops->outdated && ops->outdated()) {
        // An update came: the home screen still runs the old overlay. Reload it once, with notice.
        lc->auto_reloaded = 1;
        lc->reload_at = now + 5000;
        LOG("overlay: an older build is running, reloading the home screen in 5 s");
        if (ops->notify)
            ops->notify("Dcord", "Reloading the home screen in 5 seconds to update the overlay.");
    }
    if (lc->reload_at && now >= lc->reload_at) {
        lc->reload_at = 0;
        if (!ops->running() || (ops->outdated && ops->outdated())) {
            if (ops->reload() != 0) {
                lc->launched = lc->auto_reloaded = 0;
                lc->stopped_gen = lc->reload_toggle_gen;
                lc->reload_toggle_gen = 0;
                lc->launch_retry_at = now + 10000;
            }
        } else
            lc->reload_toggle_gen = 0;
    }
}

// The Control Center menu lives in the system UI like the overlay, but needs no reload to load:
// whenever it is not there (the PS5 or the home screen started again) it is loaded once more.
// Its loader counts every load it begins and only a menu that stayed clears the count, so a menu
// that takes the console down with it is not loaded a third time.
#define MENU_PROVEN_MS 30000
#define MENU_MAX_TRIES 2
#define MENU_NOTICE_MS 10000 // the new home screen is up after about 7 s and can show a notice
typedef struct {
    uint64_t down_since, up_since, next, reload_at;
    int tries, proven, silent;
    int reloads; // begun because of an older menu
    int checked; // whether the menu in the home screen is this app's
    uint64_t lost_at; // it was loaded and went: say that it comes back
    int gone; // the home screen process whose end was seen
} menu_lifecycle;

typedef struct {
    int (*launch)(void);
    int (*unproven)(void); // loads begun since the last one that stayed
    int (*clear)(void); // 0: try again
    int (*installed)(void); // the menu itself runs, not only its worker
    int (*gone)(void); // the process of the last load when that has ended, else 0
    void (*give_up)(void);
    int (*outdated)(void); // the loaded menu is from another build; -1: not known yet
    int (*reload)(void); // the home screen; 0: under way
    void (*notify)(const char *title, const char *body);
} menu_lifecycle_ops;

// wait: 1 the overlay goes first, 2 the sign-in page is open
static void menu_lifecycle_step(menu_lifecycle *m, uint64_t now, int on, int up, int wait, const menu_lifecycle_ops *ops)
{
    if (!on) {
        if (ops->unproven())
            ops->clear(); // turning it on again is a new try
        *m = (menu_lifecycle){0};
        return;
    }
    if (up) {
        m->down_since = 0;
        if (!m->up_since) {
            m->up_since = now;
            m->lost_at = 0;
            LOG("menu: loaded");
        }
        if (!m->proven && now - m->up_since >= MENU_PROVEN_MS) {
            if (!ops->installed()) { // its load keeps counting
                if (!m->silent)
                    LOG("menu: loaded, but it did not start (see menu-worker.log)");
                m->silent = 1;
            } else if (ops->clear()) {
                m->proven = 1;
                LOG("menu: stayed loaded");
            }
        }
        if (now - m->up_since >= 600000)
            m->tries = 0;
        if (wait == 2 && m->reload_at)
            m->reload_at = m->checked = 0; // said again after the sign-in
        // An update came: the home screen still runs the old menu. Reload it once, with notice. An
        // old overlay goes first (wait) and takes the menu along.
        const int old = m->checked || wait ? -1 : ops->outdated();
        if (old >= 0)
            m->checked = 1;
        if (old > 0) {
            m->reload_at = now + 5000;
            LOG("menu: an older build is running, reloading the home screen in 5 s");
            ops->notify("Dcord", "Reloading home screen in 5 seconds to update the menu.");
        }
        if (m->reload_at && now >= m->reload_at && !wait) {
            const int begun = ops->reload() == 0;
            m->reload_at = begun ? 0 : now + 10000;
            // It can still fail (wait lasts until its end): an old menu that is there after it gets one more.
            if (begun && ++m->reloads < 2)
                m->checked = 0;
        }
        return;
    }
    if (m->up_since) {
        LOG("menu: gone after %llu s, the home screen restarted", (unsigned long long)(now - m->up_since) / 1000);
        m->lost_at = now;
    }
    m->up_since = 0;
    m->proven = m->silent = 0;
    // Said before the wait for the overlay: until the menu is back nothing else shows that it comes.
    // Not when only its lock could not be read, and not while its loads are at their limit: a reload
    // that was asked for lifts that.
    if (m->lost_at && now - m->lost_at >= MENU_NOTICE_MS && ops->gone() && ops->unproven() < MENU_MAX_TRIES) {
        ops->notify("Dcord", "Control Center menu is coming back. Ready within a minute.");
        m->lost_at = 0;
    }
    if (wait) {
        m->down_since = 0;
        return;
    }
    const int gone = ops->gone();
    if (gone && gone != m->gone) { // a new home screen: the waits were for the one before
        m->gone = gone;
        m->next = m->down_since = m->reload_at = 0;
        m->tries = 0;
    }
    if (!m->down_since)
        m->down_since = now;
    if (now - m->down_since < SHELLUI_SETTLE_MS || now < m->next)
        return;
    const int unproven = ops->unproven();
    if (unproven >= MENU_MAX_TRIES) {
        ops->give_up();
        return;
    }
    // Longer and longer: the loader refuses a home screen that already had one.
    const int sent = ops->launch();
    if (sent)
        m->checked = 1; // it is this app's, noted or not
    LOG("menu: %s (try %d, %d not proven)", sent ? "loader sent" : "loader not sent, again in 10 s", m->tries + 1, unproven);
    m->next = now + (sent ? 60000ULL << (m->tries < 5 ? m->tries++ : 5) : 10000);
}

#endif

#ifdef __PROSPERO__
// Feed thread: follow the chat, roster and mentions, and refresh Rooms while
// requested. Write chat.bin only when its contents change.
static void chat_tick(char call_state)
{
    static overlay_chat snap; // bounded full-mention cache stays off the stack
    static char feed[OVERLAY_FEED_MAX], last[OVERLAY_FEED_MAX];
    static chat_person extra[EXTRA_PEOPLE];
    const time_t now = time(NULL);
    fetch_job *job = NULL;
    pthread_mutex_lock(&chat_mu);
    chat_call_channel_locked(cur_call.channel);
    const char *target = "", *around = "";
    current_chat_target_locked(&target, &around);
    if (!target[0]) {
        chat_chan[0] = loaded_focus[0] = 0;
        chat_state.nmsg = 0;
    } else if (!fetch_busy && (strcmp(target, chat_chan) != 0 || strcmp(around, loaded_focus) != 0) &&
               !(strcmp(target, fail_chan) == 0 && now - fail_at < 10) && (job = calloc(1, sizeof *job))) {
        snprintf(job->chan, sizeof job->chan, "%s", target);
        snprintf(job->around, sizeof job->around, "%s", around);
        job->gen = account_gen;
        job->seq = ++fetch_seq;
        snprintf(fetch_chan, sizeof fetch_chan, "%s", target);
        snprintf(fetch_around, sizeof fetch_around, "%s", around);
        fetch_nlive = 0;
        fetch_changes_clear();
        fetch_busy = 1;
    }
    memcpy(&snap, &chat_state, sizeof snap);
    snap.call = cur_call;
    snap.call_state = call_state;
    const int want_rooms = mono_ms() < rooms_until;
    const int focused = open_chan[0] && strcmp(open_chan, chat_chan) == 0;
    snprintf(snap.chan, sizeof snap.chan, "%s", chat_chan);
    snprintf(snap.focus, sizeof snap.focus, "%s", focused ? loaded_focus : "");
    snap.rev = open_rev;
    snprintf(snap.target, sizeof snap.target, "%s", target[0] ? target : "-");
    snap.account_epoch = account_epoch(account_gen);
    pthread_mutex_unlock(&chat_mu);
    if (job) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_t t;
        if (pthread_create(&t, &attr, fetch_thread, job) != 0) {
            const uint64_t gen = job->gen, seq = job->seq;
            free(job);
            pthread_mutex_lock(&chat_mu);
            if (gen == account_gen && seq == fetch_seq) {
                fetch_busy = 0;
                fetch_chan[0] = fetch_around[0] = 0;
                fetch_nlive = 0;
                fetch_changes_clear();
            }
            pthread_mutex_unlock(&chat_mu);
        }
        pthread_attr_destroy(&attr);
    }
    // The header: where this chat is. Avatars as far as the core has fetched them; the rest are wanted.
    chat_place p;
    int more = 0;
    snap.kind = '-';
    snap.clock24 = console_language() != LANGUAGE_ENGLISH;
    if (snap.chan[0]) {
        const int known = chat_place_of(snap.chan, &p);
        snap.kind = known && p.dm ? 'd' : 'c';
        chat_destination_title(snap.title, sizeof snap.title, known ? &p : NULL, snap.chan);
        if (known && p.dm) {
            snprintf(snap.sub, sizeof snap.sub, "Direct message");
        } else if (known) {
            snprintf(snap.sub, sizeof snap.sub, "%s", p.server);
        }
        if (known && p.dm && p.user[0]) {
            chat_person who = {0};
            snprintf(who.id, sizeof who.id, "%s", p.user);
            snprintf(who.avatar, sizeof who.avatar, "%s", p.avatar);
            extra[more++] = who;
            char key[64], path[160];
            struct stat sb;
            avatar_key(&who, key, sizeof key);
            snprintf(path, sizeof path, OVERLAY_DIR "/av/%s.png", key);
            snprintf(snap.icon, sizeof snap.icon, "%s", stat(path, &sb) == 0 ? key : "");
        }
    }
    for (int i = 0; i < snap.nmsg + snap.nmen; i++) {
        const int msg = i < snap.nmsg;
        const char *author = msg ? snap.msgs[i].author : snap.men[i - snap.nmsg].author,
                   *hash = msg ? snap.msgs[i].ahash : snap.men[i - snap.nmsg].ahash;
        char *shown = msg ? snap.msgs[i].avatar : snap.men[i - snap.nmsg].avatar;
        chat_person who = {0};
        snprintf(who.id, sizeof who.id, "%s", author);
        snprintf(who.avatar, sizeof who.avatar, "%s", hash);
        char key[64], path[160];
        struct stat sb;
        avatar_key(&who, key, sizeof key);
        snprintf(path, sizeof path, OVERLAY_DIR "/av/%s.png", key);
        snprintf(shown, 64, "%s", stat(path, &sb) == 0 ? key : "");
        if (!shown[0] && more < EXTRA_PEOPLE)
            extra[more++] = who;
    }
    pthread_mutex_lock(&avatar_mu);
    memcpy(extra_want, extra, sizeof(chat_person) * (size_t)more);
    extra_count = more;
    pthread_mutex_unlock(&avatar_mu);
    if (want_rooms) {
        snap.nrooms = chat_room_page(snap.call.channel, snap.room_focus, &snap.room_offset,
                                     snap.rooms, OVERLAY_ROOMS, &snap.room_total, &snap.room_live);
        snap.rooms_loaded = snap.nrooms >= 0;
    }
    overlay_chat_feed(feed, sizeof feed, &snap, now);
    pthread_mutex_lock(&feed_write_mu);
    const int wrote = !feed_quitting && strcmp(feed, last) != 0 && overlay_write_file(OVERLAY_DIR "/chat.bin", feed) == 0;
    pthread_mutex_unlock(&feed_write_mu);
    if (wrote)
        memcpy(last, feed, strlen(feed) + 1);
}

// The newest command from the overlay; 0 when there is none.
static uint64_t read_command(overlay_command *c)
{
    return overlay_read_command(OVERLAY_DIR "/cmd.bin", c->text, sizeof c->text);
}

// A press in the overlay's call panel.
static void run_command(const char *what)
{
    char *text = voice_state_json();
    cJSON *v = text ? cJSON_Parse(text) : NULL;
    free(text);
    const int mute = cJSON_IsTrue(cJSON_GetObjectItem(v, "mute")), deaf = cJSON_IsTrue(cJSON_GetObjectItem(v, "deaf"));
    const int system_mute = cJSON_IsTrue(cJSON_GetObjectItem(v, "system_mute"));
    char guild[21], channel[21];
    if (overlay_parse_join(what, guild, channel)) {
        const char *current = cJSON_GetStringValue(cJSON_GetObjectItem(v, "channel"));
        const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(v, "state"));
        const int here = state && strcmp(state, "idle") && strcmp(state, "error") &&
                         current && !strcmp(current, channel);
        const char *error = here ? NULL : web_join_room(guild, channel, 0);
        pthread_mutex_lock(&chat_mu);
        overlay_join_result(&chat_state, channel, error);
        snprintf(chat_state.room_focus, sizeof chat_state.room_focus, "%s", channel);
        rooms_until = mono_ms() + 25000;
        pthread_mutex_unlock(&chat_mu);
        cJSON_Delete(v);
        return;
    }
    cJSON_Delete(v);
    const char *why = "";
    int r = 0;
    if (strncmp(what, "person ", 7) == 0) {
        char me[24], id[21];
        int volume, muted;
        r = chat_me_id(me, sizeof me) && overlay_parse_person(what, me, id, &volume, &muted)
                ? voice_people_set(id, volume, muted, NULL) : -1;
    } else if (strcmp(what, "mute") == 0)
        r = deaf ? voice_set_flags(0, 0) : voice_set_flags(!(mute || system_mute), -1); // unmuting also undeafens
    else if (strcmp(what, "deafen") == 0)
        r = voice_set_flags(-1, !deaf);
    else if (strcmp(what, "golive") == 0)
        r = stream_golive(strcmp(stream_state(), "off") == 0 || strcmp(stream_state(), "error") == 0, &why);
    else if (strcmp(what, "leave") == 0) {
        voice_leave();
        stream_forget_error();
    }
    else if (strcmp(what, "seen") == 0)
        mentions_seen(); // the Mentions tab was opened
    else if (strncmp(what, "rooms ", 6) == 0) {
        const char *number = what + 6;
        const size_t digits = strspn(number, "0123456789");
        const char *focus = number + digits;
        if (*focus) {
            if (*focus++ != ' ' || !*focus || *focus == '0' || strlen(focus) > 20 ||
                strspn(focus, "0123456789") != strlen(focus)) return;
        }
        if (digits && digits <= 6) {
            pthread_mutex_lock(&chat_mu);
            snprintf(chat_state.room_focus, sizeof chat_state.room_focus, "%s", focus);
            chat_state.room_offset = atoi(number);
            chat_state.reader_id[0] = 0;
            rooms_until = mono_ms() + 10000;
            pthread_mutex_unlock(&chat_mu);
        }
    }
    else if (strncmp(what, "targets ", 8) == 0) { // R20-17
        const char *number = what + 8;
        if (*number && strlen(number) <= 6 && strspn(number, "0123456789") == strlen(number))
            targets_page(atoi(number));
    }
    else if (strncmp(what, "target ", 7) == 0)
        pick_target(what + 7);
    else if (strncmp(what, "read ", 5) == 0)
        read_mention(what + 5); // R20-16
    else if (strcmp(what, "chat back") == 0)
        chat_back(); // Square on the Chat tab: the call's chat (or the app's) again
    else if (strncmp(what, "chat ", 5) == 0)
        open_chat(what + 5); // a mention's Open chat
    else if (strncmp(what, "set ", 4) == 0) {
        // Only quick settings are writable through cmd.bin, and what Input and Output set.
        static const char *const allowed[] = {"speaker",     "microphone", "usb_out_vid",
                                              "usb_out_pid", "usb_in_vid", "usb_in_pid"};
        char key[32];
        int value = 0, known = 0;
        if (sscanf(what + 4, "%31s %d", key, &value) == 2) {
            for (size_t i = 0; i < sizeof allowed / sizeof *allowed; i++)
                known |= strcmp(key, allowed[i]) == 0;
            for (int i = 0; i < SETTINGS_COUNT; i++)
                known |= kSettingDefs[i].slot >= 0 && !(kSettingDefs[i].where & SETTING_KEEP) &&
                         strcmp(key, kSettingDefs[i].key) == 0;
        }
        r = known ? prefs_set(key, value) : -1;
        if (known && r == 0 && strcmp(key, "golive_quality") == 0)
            why = "from the next Go Live";
    } else if (strncmp(what, "plain ", 6) == 0) {
        // A picture the overlay could not show. Dropped here since: it is drawn again. Still kept:
        // pictures may not work on this console, and then the overlay gets the texts.
        // ponytail: until the core restarts; ask again after an overlay update if that ever matters.
        pthread_mutex_lock(&avatar_mu);
        r = picture_kept(what + 6) > 0;
        not_shown += r;
        if (not_shown >= 3)
            why = "texts instead of pictures from now on";
        pthread_mutex_unlock(&avatar_mu);
    } else if (strncmp(what, "bt connect ", 11) == 0)
        r = hs_connect(what + 11);
    else if (strcmp(what, "bt disconnect") == 0)
        r = hs_disconnect();
    else if (strcmp(what, "bt on") == 0 || strcmp(what, "bt off") == 0)
        r = hs_power(what[4] == 'n'); // Settings' switch, kept for the next start too
    else
        why = "unknown";
    LOG("overlay: %s -> %d %s", what, r, why);
}

static int legacy_running(void)
{
    return legacy_running_at("/data/discord-overlay-poc/parent.lock",
                             "/data/discord-overlay-poc/worker.lock");
}
// The loader of the last overlay is still there: it would refuse the next one, and nobody would know.
static int loader_running(void)
{
    return legacy_running_at(OVERLAY_DIR "/parent.lock", OVERLAY_DIR "/parent.lock");
}
static int running(void)
{
    return running_at(OVERLAY_DIR "/status.bin", mono_ms());
}

// Stop the running service (its token from request.bin), restart the system UI (the
// engine's rollback payload; the system brings it back) and load the service again.
// Asks the running service to stop (stop.bin = its token, from request.bin); its widgets
// go and the game keeps its controller.
static void stop_service(void)
{
    (void)stop_service_at(OVERLAY_DIR);
}

// The art of a theme, in art/t<id>: a folder each, as the overlay reloads a picture only
// when its path changes. 0 on success.
static int paint_theme(const char *artwork, int theme)
{
    char inks[APP_PATH_CAP + 40], folder[64];
    snprintf(inks, sizeof inks, "%s/ink", artwork);
    snprintf(folder, sizeof folder, OVERLAY_DIR "/art/t%d", theme);
    mkdir(folder, 0755);
    DIR *dir = opendir(inks);
    if (!dir) return -1;
    static unsigned char png[256 * 1024]; // the largest twin, a keyboard, is about 47 KB
    int painted = 0, ok = 1;
    for (struct dirent *entry; ok && (errno = 0, entry = readdir(dir));) {
        if (entry->d_name[0] == '.') continue;
        char src[APP_PATH_CAP + 512], dst[512], tmp[520];
        snprintf(src, sizeof src, "%s/%s", inks, entry->d_name);
        snprintf(dst, sizeof dst, "%s/%s", folder, entry->d_name);
        snprintf(tmp, sizeof tmp, "%s.new", dst);
        FILE *in = fopen(src, "rb");
        const size_t n = in ? fread(png, 1, sizeof png, in) : 0;
        if (in) fclose(in);
        FILE *out = n && n < sizeof png ? fopen(tmp, "wb") : NULL;
        ok = out && fchmod(fileno(out), 0644) == 0 && overlay_paint(png, n, theme, out) == 0;
        if (out && fclose(out)) ok = 0;
        if (ok && rename(tmp, dst)) ok = 0;
        if (!ok) unlink(tmp);
        painted += ok;
    }
    if (ok && errno) ok = 0; // the list was cut short
    closedir(dir);
    return ok && painted ? 0 : -1;
}

// Only the current theme's folder and the one before stay: the overlay may still show that.
static void drop_painted(int keep, int also)
{
    DIR *art = opendir(OVERLAY_DIR "/art");
    if (!art) return;
    for (struct dirent *entry; (entry = readdir(art));) {
        int theme, end = 0;
        if (sscanf(entry->d_name, "t%d%n", &theme, &end) != 1 || entry->d_name[end] || theme == keep || theme == also)
            continue;
        char folder[320];
        snprintf(folder, sizeof folder, OVERLAY_DIR "/art/%s", entry->d_name);
        DIR *dir = opendir(folder);
        if (!dir) continue;
        for (struct dirent *file; (file = readdir(dir));) {
            char path[600];
            snprintf(path, sizeof path, "%s/%s", folder, file->d_name);
            if (file->d_name[0] != '.') unlink(path);
        }
        closedir(dir);
        rmdir(folder);
    }
    closedir(art);
}

// Paints when the setting changed, and once after a start (an update can change the art).
static void sync_theme(const char *artwork, int moved)
{
    static int done = -1, failed = -1;
    const int theme = prefs_get("theme");
    if (theme == done && !moved) return;
    if (theme && paint_theme(artwork, theme)) {
        if (failed != theme) LOG("overlay: the art of theme %d could not be painted", theme);
        failed = theme;
        done = -1;
        if (atomic_load(&painted_theme) < 0) atomic_store(&painted_theme, 0);
        return; // tried again at the next sync
    }
    failed = -1;
    drop_painted(theme, atomic_exchange(&painted_theme, theme));
    done = theme;
}

// ShellUI can read /user/data/dcord even when the install mount is not visible.
// Copy artwork atomically; refresh changed files after app updates without restarting workers.
static void sync_runtime_assets(void)
{
    static uint64_t next;
    static char source_folder[APP_PATH_CAP];
    if (!prefs_loaded()) return; // the theme is not known yet; the feed waits for it too
    uint64_t now = mono_ms();
    if (now < next) return;
    next = now + 2000;
    app_path_refresh();
    if (!app_path_resolved()) return;
    char source[APP_PATH_CAP], artwork[APP_PATH_CAP + 32];
    snprintf(source, sizeof source, "%s", app_dir());
    int moved = strcmp(source_folder, source) != 0;
    snprintf(artwork, sizeof artwork, "%s/assets/overlay", source);
    mkdir(OVERLAY_DIR, 0755);
    mkdir(OVERLAY_DIR "/art", 0755);
    DIR *dir = opendir(artwork);
    if (!dir) return;
    int complete = 1, files = 0;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) { if (errno) complete = 0; break; }
        if (entry->d_name[0] == '.' || strchr(entry->d_name, '/')) continue;
        char src[APP_PATH_CAP + 512], dst[512], tmp[520];
        snprintf(src, sizeof src, "%s/%s", artwork, entry->d_name);
        snprintf(dst, sizeof dst, OVERLAY_DIR "/art/%s", entry->d_name);
        snprintf(tmp, sizeof tmp, "%s.new", dst);
        struct stat from, to;
        if (stat(src, &from)) { complete = 0; continue; }
        if (!S_ISREG(from.st_mode)) continue;
        files++;
        if (!moved && !stat(dst, &to) && to.st_size == from.st_size && to.st_mtime >= from.st_mtime) continue;
        FILE *in = fopen(src, "rb"), *out = in ? fopen(tmp, "wb") : NULL;
        int ok = in && out && fchmod(fileno(out), 0644) == 0;
        char buffer[8192];
        size_t n;
        while (ok && (n = fread(buffer, 1, sizeof buffer, in)))
            if (fwrite(buffer, 1, n, out) != n) ok = 0;
        if (in) { if (ferror(in)) ok = 0; fclose(in); }
        if (out && fclose(out)) ok = 0;
        if (ok && rename(tmp, dst)) ok = 0;
        if (!ok) { unlink(tmp); complete = 0; }
    }
    if (closedir(dir)) complete = 0;
    if (complete && files) {
        snprintf(source_folder, sizeof source_folder, "%s", source);
        sync_theme(artwork, moved);
        atomic_store(&runtime_assets_ready, 1);
    }
}

#define MENU_DIR "/data/dcord/menu"
// The worker holds this lock for as long as the system UI it is in runs.
static int menu_running(void)
{
    const int fd = open(MENU_DIR "/worker.lock", O_RDONLY);
    if (fd < 0)
        return 0; // not there or not ours to see: its loader refuses a second one
    const int busy = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    close(fd);
    return busy;
}
static int menu_unproven(void)
{
    int32_t n = 0;
    size_t got = 0;
    return read_regular_file(MENU_DIR "/loads.bin", &n, sizeof n, &got, 0) && got == sizeof n ? n : 0;
}
// status.bin and attempt.bin: control-center/src/protocol.hpp.
#define MENU_MAGIC 0x444350414E454C32ULL
static int menu_installed(void)
{
    struct { uint64_t signature, token, at_ms; int32_t state; } s;
    size_t got = 0;
    return read_regular_file(MENU_DIR "/status.bin", &s, sizeof s, &got, 0) && got == sizeof s &&
           s.signature == MENU_MAGIC && s.state == 2; // Reloaded
}
static int menu_gone(void)
{
    struct { uint64_t signature; int32_t pid, reserved; } a;
    size_t got = 0;
    if (!read_regular_file(MENU_DIR "/attempt.bin", &a, sizeof a, &got, 0) || got != sizeof a || a.signature != MENU_MAGIC || a.pid <= 0)
        return 0;
    return kill(a.pid, 0) != 0 && errno == ESRCH ? a.pid : 0;
}
// overlay/src/core/protocol.hpp's Attempt.
static int overlay_gone(void)
{
    struct { uint64_t signature, epoch, token; int32_t pid; uint32_t reserved; } a;
    size_t got = 0;
    if (!read_regular_file(OVERLAY_DIR "/attempt.bin", &a, sizeof a, &got, 0) || got != sizeof a || a.signature != OVERLAY_MAGIC || a.pid <= 0)
        return 0;
    return kill(a.pid, 0) != 0 && errno == ESRCH ? a.pid : 0;
}
static int menu_clear(void) { return unlink(MENU_DIR "/loads.bin") == 0 || errno == ENOENT; }

#include "overlay_launch.inc"

static int menu_did(uint64_t since)
{
    pthread_mutex_lock(&launch_mu);
    const int sent = menu_sent_at > since;
    pthread_mutex_unlock(&launch_mu);
    return sent && menu_unproven();
}

// The running overlay is from another build than the app's (an update came): its build id
// (request.bin, after the signature) against assets/dcord-overlay.build (the overlay Makefile's).
static int outdated(void)
{
    if (legacy_running())
        return 1;
    uint64_t running_build = 0;
    char want[24] = "";
    uint64_t head[2];
    size_t got = 0;
    if (read_regular_file(OVERLAY_DIR "/request.bin", head, sizeof head, &got, 0) &&
        got == sizeof head && head[0] == OVERLAY_MAGIC)
        running_build = head[1];
    if (read_regular_file(app_asset("dcord-overlay.build"), want, sizeof want - 1, &got, 0)) {
        want[got] = 0;
        char *nl = strpbrk(want, "\r\n");
        if (nl)
            *nl = 0;
    }
    const uint64_t bundled = strtoull(want, NULL, 16);
    return running_build && bundled && running_build != bundled;
}

static void menu_give_up(void)
{
    LOG("menu: did not stay loaded twice, turning it off (see menu-loader.log and menu-worker.log)");
    if (prefs_set("control_center", 0) == 0)
        notify_system("Dcord",
                      "The Control Center menu failed to load twice, so Dcord turned it off. You can turn it on in Dcord's "
                      "Settings, under Overlay.", NULL);
}
static void feed_notify(const char *title, const char *body)
{
    notify_system(title, body, NULL);
}

static void menu_tick(const overlay_lifecycle *lc)
{
    static uint64_t next;
    static menu_lifecycle m;
    static int was = -1;
    const uint64_t now = mono_ms();
    if (now < next)
        return;
    next = now + 2000;
    const int on = prefs_get("control_center") == 1;
    if (on != was) { // a loaded menu takes its icon away while this file is there
        mkdir(MENU_DIR, 0755);
        const int fd = on ? -1 : open(MENU_DIR "/off", O_WRONLY | O_CREAT, 0644);
        if (fd >= 0)
            close(fd);
        if (on ? unlink(MENU_DIR "/off") == 0 || errno == ENOENT : fd >= 0) {
            LOG("menu: turned %s", on ? "on" : "off");
            was = on;
        }
    }
    // The overlay goes first: it may reload the home screen at its start or for an update.
    int wait = launch_state(NULL) || lc->reload_at;
    if (!wait && prefs_get("overlay") == 1)
        wait = running() ? overlay_gone() || (!lc->auto_reloaded && now - lc->started < 60000 && outdated())
                         : now - lc->started < 60000 || (lc->quick_ends < OVERLAY_MAX_ENDS && lc->settle_until && now < lc->settle_until + 30000);
    const int menu_up = menu_running();
    if (lc->hold == 1 || (lc->hold && menu_up))
        wait = 2;
    static const menu_lifecycle_ops ops = {menu_launch, menu_unproven, menu_clear, menu_installed, menu_gone, menu_give_up,
                                           menu_outdated, home_reload, feed_notify};
    menu_lifecycle_step(&m, now, on, menu_up, wait, &ops);
}

const char *overlay_state(void)
{
    if (prefs_get("overlay") != 1)
        return "off";
    const int up = running(), legacy = legacy_running();
    const char *phase = launch_phase(up || legacy);
    if (phase)
        return phase;
    if (legacy)
        return "outdated";
    return up ? (outdated() ? "outdated" : "running") : "stopped";
}

static int game_or_call(void)
{
    char title[16];
    playing_title(title);
    return title[0] || voice_wanted();
}

static void *feed(void *arg)
{
    (void)arg;
    static char last[2048], line[2048];
    time_t live_since = 0;
    overlay_command c;
    uint64_t seen = read_command(&c); // one left from before this core ran is not new
    static char typed[OVERLAY_TEXT_MAX + 1];
    char typed_channel[24];
    uint64_t seen_typed = overlay_read_outbox(OVERLAY_DIR "/send.bin", typed, sizeof typed, typed_channel, sizeof typed_channel);
    // Nothing is decided on the defaults: overlay reads 0 until the user's settings load, and a
    // running overlay (from the core before) was stopped as if switched off (2026-11-05).
    while (!prefs_loaded()) {
        if (feed_wait_ms(200))
            goto done;
    }
    overlay_lifecycle lc = {.started = mono_ms()};
    static const overlay_lifecycle_ops ops = {
        .launch = launch,
        .stop_service = stop_service,
        .reload = overlay_reload,
        .reload_result = launch_reload_result,
        .running = running,
        .outdated = outdated,
        .notify = feed_notify,
        .gone = overlay_gone,
        .menu_did = menu_did,
        .clock = mono_ms,
    };
    mkdir(OVERLAY_DIR, 0755);
    mkdir(OVERLAY_DIR "/av", 0755);
    while (!feed_wait_ms(0)) {
        pthread_mutex_lock(&chat_mu);
        const uint64_t gen = account_gen;
        pthread_mutex_unlock(&chat_mu);
        lc.hold = overlay_hold(&lc, mono_ms(), browser_auth_active(), game_or_call);
        overlay_lifecycle_step(&lc, mono_ms(), gen, prefs_get("overlay") == 1,
                               prefs_get("overlay_load_on_start") == 1, running(), launch_state(NULL), &ops);
        menu_tick(&lc);
        // Apply edits before taking this tick's snapshot, including when the call has no chat.
        // Any other seq is a new command: the overlay's come from the console's uptime clock,
        // which starts over at a reboot (newer ones were smaller and were all ignored).
        const uint64_t seq = read_command(&c);
        if (seq && seq != seen) {
            seen = seq;
            run_command(c.text);
        }
        compose(line, sizeof line, &live_since);
        {
            static char state_was;
            if (line[2] != state_was) { // where a join's seconds go: the app logs its request, this its arrival
                state_was = line[2];
                LOG("overlay: call state %c (line %.40s)", line[2], line);
            }
        }
        chat_tick(line[2]);
        if (strcmp(line, last) != 0 && write_line(line) == 0)
            snprintf(last, sizeof last, "%s", line);
        const uint64_t typed_seq =
            overlay_read_outbox(OVERLAY_DIR "/send.bin", typed, sizeof typed, typed_channel, sizeof typed_channel);
        if (typed_seq && typed_seq != seen_typed) {
            seen_typed = typed_seq;
            send_text(typed, typed_channel);
        }
        if (feed_wait_ms(200)) // the overlay reads every 12 frames (200 ms)
            break;
    }
done:
    feed_mark_exited(&feed_exited);
    return NULL;
}

void overlay_init(void)
{
    struct timespec t; // milliseconds: no two starts are as close as the few account changes counted on top
    clock_gettime(CLOCK_REALTIME, &t);
    epoch_base = (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
    (void)overlay_start_workers(feed, avatar_thread, mentions_thread);
}
#else
void overlay_init(void)
{
}

#ifndef OVERLAY_ACCOUNT_TEST
void overlay_shutdown(void)
{
}
#endif

int overlay_reload(void)
{
    return -1;
}

#ifndef OVERLAY_ACCOUNT_TEST
void overlay_note_channel(const char *channel_id)
{
    (void)channel_id;
}

void overlay_account_reset(void)
{
    chat_set_token("");
}
#endif

void overlay_picture(const char *kind, const char *id, const char *hash, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s_%s", kind, id, hash); // for the tests: what would be fetched
}

unsigned overlay_text_account(void) { return 0; }

cJSON *overlay_text_pictures(unsigned account, const char *text, int size, int bold, int rgb, int width, int lines)
{
    (void)account;
    cJSON *out = cJSON_CreateArray(), *one = cJSON_CreateObject(); // for the tests: what would be drawn
    char look[96];
    snprintf(look, sizeof look, "%s/%d/%d/%06x/%d", text, size, bold, rgb, lines);
    cJSON_AddStringToObject(one, "file", look);
    cJSON_AddNumberToObject(one, "width", width);
    cJSON_AddItemToArray(out, one);
    return out;
}

void overlay_audio_now(char *out, int cap) // for the tests: no devices
{
    overlay_audio_field(out, cap, 0, "", 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
}

const char *overlay_state(void)
{
    return "off";
}
#endif
