// Chat state for the UI: guild/channel/DM lists from READY and recent message events.
// Thread-safe: the gateway thread writes, the web thread reads.
#pragma once
#include <cJSON.h>
#include <time.h>

void chat_set_token(const char *token);
unsigned chat_token(char *out, size_t cap); // a copy: "" once the session is reset; returns chat_session()
// The JSON body of a new message in channel_id (content, nonce, tts false, flags 0, mobile_network_type;
// nonce, sticker and reply_to optional, NULL to leave out). Caller frees. Shared by the web API and the overlay.
char *chat_message_json(const char *channel_id, const char *content, const char *nonce, const char *sticker,
                        const char *reply_to);
void chat_reset(void);        // the account is gone (another console user's is next)
unsigned chat_session(void);  // another number after each chat_reset

// Every gateway dispatch: READY builds the account, the rest keep it current
// (presence, voice states, read state, DMs) and feed the message event ring.
void chat_dispatch(const char *type, cJSON *d);

// {"me", "guilds", "dms", "users", "friends", "presence", "voice", "reads", "calls", "my_voice"}; caller frees
char *chat_tree_json(void); // with "version": chat_tree_version() when it was made
long chat_tree_version(void); // -1 before READY
// The account's id into out. 0 until READY: the "not signed in" check of the voice routes.
char chat_own_status(void); // your own Discord status: o, i(dle), d(nd), n (invisible); 0: not known
int chat_me_id(char *out, size_t cap);
int chat_premium_type(void); // READY user's premium_type; -1 if missing, malformed or reset
// 1 when a call exists in this DM (ringing or running), from the calls entries.
int chat_call_active(const char *channel_id);
// Rooms (Booskazed, discussion #60). A group has no guild. -1 before READY.
// The current channel comes first, then group calls by age and server rooms by occupancy.
typedef struct {
    char guild[21], chan[21], server[64], name[64], names[96], icon[40]; // icon: the server's or group's picture hash
    int count, ours, owned; // owned: in a server of yours
    int you, unnamed; // you: names starts with "You", which is you; unnamed: name is ours, not Discord's
} chat_room;
// Empty connectable voice channels follow in server/name order. Both counts are global.
// Offset moves only if the optional focused channel has moved outside the page.
int chat_room_page(const char *ours, const char *focus, int *offset, chat_room *out, int cap, int *total, int *live);
// Revalidate immediately before dispatch. Invoke only the supplied silent join, under
// the chat lock: it must not call back into chat.c.
int chat_join_room(const char *guild, const char *channel, void (*join)(const char *, const char *));
// The call in channel_id for the in-game overlay: its name (the room, a group DM's name, or
// the other person) into name, guild name or "" into server, us into self and up to max others into out.
// Returns how many others.
typedef struct {
    char id[24];
    char name[64];
    char avatar[40]; // the avatar hash, "" for Discord's default picture
    int muted, deaf; // self or server
    int streaming, video; // Go Live on, camera on (only from chat_room_people and chat_call_people)
} chat_person;
// Up to max people in a voice room or call, without you. Returns how many.
int chat_room_people(const char *channel_id, chat_person *out, int max);
// The friend a direct message is with. 0 when the channel is not one.
int chat_dm_friend(const char *channel_id, chat_person *out);
int chat_call_people(const char *channel_id, char *name, size_t name_cap, char server[64],
                     chat_person *out, int max, chat_person *self);
// Whose Go Live to watch: `user`, or without one the only person who is live. NULL with *why.
const chat_person *chat_pick_live(const chat_person *people, int n, const char *user, const char **why);
// Where a message worth an alert goes (not quiet, not muted), and a ring: who and where,
// what, the sender's avatar URL, urgent for a ring. main.c: app_alert (notify.h).
void chat_set_alert(void (*sink)(const char *context, const char *text, const char *icon, int urgent));
// Whether message text must stay off the screen now (a stream shows it): no alert and no app banner then.
void chat_set_private(int (*check)(void));
char *chat_events_json(long since, int wait_ms); // {"next":N, "events":[...]}; waits up to wait_ms for one; caller frees
#ifndef __PROSPERO__
// Host regression hook, called under the chat mutex immediately before a poll waits.
// The hook must not call chat functions. NULL disables it.
void chat_test_set_wait_hook(void (*hook)(void));
#endif

// Every new, edited or deleted message after the tree took it (gateway thread, no lock held; d is only
// valid during the call). mention: a new message that counts as a mention (we are mentioned, or a DM).
void chat_set_message_sink(void (*sink)(const char *type, cJSON *d, int mention));
// Where a channel is, for the in-game overlay: the server's name ("" for a DM), the channel's name (a DM:
// the other person, or the group's name), voice for a voice channel's own text chat, and for a one-to-one
// DM the person's id and avatar hash. 0 when the channel is not in the tree.
typedef struct {
    char server[64], name[64];
    int dm, voice;
    char user[24], avatar[40];
} chat_place;
int chat_place_of(const char *channel_id, chat_place *out);
// A message object (REST or gateway) as the overlay lists it: plain text (mentions as names), the sender,
// the time, and mine: it mentions the account (not our own message). 0 for what is not a plain message.
typedef struct {
    char id[24], channel[24], author[24], name[48], avatar[40], text[8192]; // R20-16: full standard Discord message (2000 Unicode characters)
    time_t at;
    int mine;
} chat_msg;
int chat_msg_read(cJSON *m, chat_msg *out);

// R20-17: bounded destination page. Current server's visible text channels,
// followed by eight most recent chats/DMs outside it. Returns rows copied.
typedef struct { char chan[24], title[72], sub[72]; int readonly; } chat_target;
int chat_target_page(const char *context, const char *fallback, int offset,
                     chat_target *out, int cap, int *total);

// Messages in the Control Center menu. Rows are JSON objects for the caller to finish: "kind", "art"
// and "icon" name the picture (overlay_picture's arguments). NULL before the account has arrived.
// {recent: chats newest first, unread ones before the rest, and server channels that mention you;
//  friends: online first; servers: your own first}.
cJSON *chat_menu_chats(void);
cJSON *chat_menu_channels(const char *guild_id); // the server's text channels, in Discord's order
int chat_menu_waiting(void);                     // how many messages wait: mentions and unread direct chats
// The channel's newest message ("" when it has none), and whether it is unread.
int chat_newest(const char *channel_id, char *out, size_t cap);
// The channel's last_message_id, "" without one. Discord counts up to it even when that message was
// deleted. Taken before a page is asked for, what is not newer is on the page or deleted: the later one
// of the two marks the channel read, the page's own newest would leave it unread for good.
void chat_last_id(const char *channel_id, char *out, size_t cap);
const char *chat_later_id(const char *a, const char *b);
// The id to acknowledge once message_id was shown, never one behind what is read; 0: nothing to send.
// flags: the read mark's flags as Discord's own app sends them, or -1 when Discord has them already.
int chat_read_upto(const char *channel_id, const char *message_id, char *out, size_t cap, int *flags);
// Another number after a message was edited or deleted in the channel chat_newest was last asked for.
unsigned chat_edits(void);
