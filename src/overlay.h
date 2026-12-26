// SPDX-License-Identifier: AGPL-3.0-or-later
// The in-game overlay's feed (overlay/, injected into the system UI): five times a second
// the call's state goes into its text channel as one short line (overlay/src/app/
// discord_app.inc has the format), and the call panel's presses come back as commands
// (cmd.bin). With Settings' overlay on, the core starts the overlay service through elfldr.
// Console only; the host build writes nothing.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "usb_headset.h"
#include "chat.h"
#include "cJSON.h"

void overlay_init(void);     // starts the feed thread; once, at startup
void overlay_shutdown(void); // the core is quitting: the overlay hides (it stays loaded)
// Settings: off, starting, running, stopped (needs a reload), reloading.
const char *overlay_state(void);
// Restart the system UI and load the overlay again (about 45 s, in the background). 0 when
// started; -1 when one runs already or the overlay is off.
int overlay_reload(void);

// One person in the call, as the overlay gets them. avatar: the round PNG's stem in the
// overlay's av/ folder, "" until it is there.
typedef struct {
    char id[24], avatar[64], name[64];
    char flag; // 't' talking, 'm' muted, 'd' deafened, '-'
} overlay_person;
// The line (overlay/src/app/discord_app.inc reads it), at most 2047 bytes; talking people
// first. live: the Go Live time ("" when off); quality: Go Live's ("720p · 30 fps").
// Exposed for the selftest.
// The paired headsets (up to four) and the connected one's address ("" when none). on: 0
// Bluetooth off, 1 on, 2 on with AirPods connected (Call mode only applies to those).
typedef struct {
    int on, count;
    char connected[18];
    char addr[4][18], name[4][40];
} overlay_headset;
// The file stem of a picture in OVERLAY_DIR/av, "" when there is none (yet): a missing one is
// fetched in the background. kind is Discord's folder for it: "avatars" (id: the user),
// "icons" (the server) or "channel-icons" (the group). hash "": a user's default picture.
void overlay_picture(const char *kind, const char *id, const char *hash, char *out, size_t cap);
// A text of the menu as pictures, one a line: [{"file", its stem in OVERLAY_DIR/tx, "width"}], drawn
// before this returns. They are size * 9 / 5 high. NULL: not possible.
enum { MENU_TEXT_LINES = 20 };
// account: overlay_text_account() when the request came; after a sign-out nothing is kept for it.
unsigned overlay_text_account(void);
cJSON *overlay_text_pictures(unsigned account, const char *text, int size, int bold, int rgb, int width, int lines);
// Whether the card mode allows a glance; independent of Go Live. Exposed for the selftest.
int overlay_glance_enabled(int mode, int talking);

// settings: the mini settings' values, dot-separated, in discord_app.inc's order.
// audio: overlay_audio_field()'s complete field, or "". Whole fields/people only; 0 if no header fits.
int overlay_line(char *out, int cap, char state, char me, int glance, const char *live, int viewers,
                 const char *call, const char *timer, const char *quality, const char *settings,
                 const overlay_headset *bt, const overlay_person *people, int count, const char *audio);
void overlay_own_status(char *line, int cap, char status); // adds it to a built line, see overlay.c

// Appended connected-device lists; names use percent-escaped UTF-8 bytes (ASCII wire).
// Effective directional owners name choice 0; NULL/unknown owners show plain Automatic.
// usb_policy matches prefs "usb_headset": 0 Automatic (unsupported only), 1 Always, 2 Manual, 3 Off.
int overlay_audio_field_policy(char *out, int cap, int controller, const char *bt_name, int bt_mic,
                               const usb_headset_device *usb, int count, int usb_policy, int speaker, int microphone,
                               int out_vid, int out_pid, int in_vid, int in_pid,
                               const char *output_owner, const char *input_owner);
// The same with everything as it is now; also the lists of the Control Center menu.
#define OVERLAY_AUDIO_MAX 1440
void overlay_audio_now(char *out, int cap);
int overlay_audio_field(char *out, int cap, int controller, const char *bt_name, int bt_mic,
                        const usb_headset_device *usb, int count, int speaker, int microphone, int out_vid, int out_pid, int in_vid, int in_pid,
                        const char *output_owner, const char *input_owner);

// cmd.bin (overlay/src/core/protocol.hpp Command): exact size + EOF check; returns seq (0 when missing/invalid).
uint64_t overlay_read_command(const char *path, char *text, size_t cap);
int overlay_parse_join(const char *command, char guild[21], char channel[21]);
int overlay_parse_person(const char *command, const char *me, char id[21], int *volume, int *muted);

// send.bin (overlay/src/core/protocol.hpp Outbox, up to 8192 bytes of text): the seq and the
// NUL-terminated text, 0 when the file is missing or not valid. cap must be at least 8193.
// channel (cap at least 24): the text chat's id as digits, "" for the call's own chat; a file with
// anything else there is not valid. Exposed for the selftest.
uint64_t overlay_read_outbox(const char *path, char *text, size_t cap, char *channel, size_t channel_cap);

// ---- the chat feed (chat.bin, overlay/src/app/discord_app.inc has the format) ----
#define OVERLAY_FEED_MAX 16384 // bytes; the overlay reads no more
#define OVERLAY_MSGS 20        // the chat's messages
#define OVERLAY_MENTIONS 10    // the mentions list
// L including the focused channel fits in 64 bytes, each R in 280.
// With full B (8218), C/U (2802), L/R (2290), J (108), compact N (1860),
// H/A (401) and P/T (723) that is 16402 with ten-digit counters. Real ones have six at most, which
// fits; past the limit B is left out. The selftest builds the largest feed.
#define OVERLAY_ROOMS 8
#define OVERLAY_PEOPLE 16
typedef struct {
    overlay_person person;
    int volume, muted, self;
} overlay_member;
typedef struct {
    char channel[24], server[64], name[64];
    uint64_t since_ms;
    int count;
    overlay_member people[OVERLAY_PEOPLE];
} overlay_roster;
typedef struct {
    char id[24], author[24], ahash[40], avatar[64], name[48], time[12], text[160];
    time_t at; // when set, the feed writes the time from it: "5:12 PM", 24 hours, or "3d"
    int mine; // mentions the account
} overlay_msg;
typedef struct {
    char id[24], chan[24], author[24], ahash[40], avatar[64], place[136], name[48], text[8192];
    time_t at;
    int dm; // a DM message: one entry per DM
} overlay_mention;
// R20-17: four destinations per protocol page.
#define OVERLAY_TARGETS 4
typedef struct { char chan[24], title[72], sub[72]; int readonly; } overlay_target;
typedef struct {
    char kind; // c a channel, d a DM, - none
    char chan[24], title[72], sub[72], icon[64], focus[24];
    char send_error[96]; // appended chat feed header field; latest core send failure
    int unseen;
    char target[24]; // desired destination, "-" when Automatic has no fallback
    int account_epoch; // account reset marker for transient worker state
    int rev; // Open chat commands so far: the feed changes with each, so the overlay hears of a repeat
    overlay_msg msgs[OVERLAY_MSGS];
    int clock24; // every language but English
    int nmsg; // oldest first
    overlay_mention men[OVERLAY_MENTIONS];
    int nmen; // newest first
    overlay_target targets[OVERLAY_TARGETS]; // R20-17
    int ntargets, target_offset, target_total, targets_loaded, target_rev;
    char reader_id[24]; // R20-16: full text for this mention, in one bounded B record
    overlay_roster call;
    chat_room rooms[OVERLAY_ROOMS];
    int nrooms, room_offset, room_total, room_live, rooms_loaded;
    uint64_t join_seq;
    char call_state, room_focus[21], join_channel[21], room_error[64];
} overlay_chat;
void overlay_join_result(overlay_chat *c, const char *channel, const char *error);
// The feed text, at most cap-1 (and OVERLAY_FEED_MAX) bytes: whole messages and mentions only, the oldest
// messages go first when it is too long. List text is cut at 120 bytes; B reader text at 8191.
// Control characters become spaces. P/T carry destinations, L/R a whole Rooms page and J the last join result.
// Returns its length.
int overlay_chat_feed(char *out, int cap, const overlay_chat *c, time_t now);
// "now", "2m", "1h", "3d": how long ago, for the mentions.
void overlay_age(char *out, size_t cap, long seconds);
// "6:14 PM".
void overlay_clock(char *out, size_t cap, const struct tm *tm);
// The mentions, newest first by time, at most OVERLAY_MENTIONS. Adds m (0 when its id is already there, or
// it is older than all ten); a DM message replaces that DM's entry. Returns 1 when added.
int overlay_mention_add(overlay_chat *c, const overlay_mention *m);
// The chat's messages: add at the end (0 when the id is there), update the text, remove by id. 1 when done.
int overlay_msg_add(overlay_chat *c, const overlay_msg *m);
int overlay_msg_edit(overlay_chat *c, const char *id, const char *text);
int overlay_msg_remove(overlay_chat *c, const char *id);
// Writes data to path atomically (path.tmp, then a rename). 0 when written.
int overlay_write_file(const char *path, const char *data);

// The channel the app showed last (api_messages): the Chat tab follows it when there is no call.
void overlay_note_channel(const char *channel_id);
// Console user / account switched: revoke the chat token, clear cached chat/mentions and in-flight jobs.
void overlay_account_reset(void);
