#include "chat.h"
#include "json_num.h"
#include "log.h"
#include "notify.h"
#include "plain_letters.h"
#include "prefs.h"

#include <pthread.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EVENT_RING 256

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t event_ready = PTHREAD_COND_INITIALIZER; // a new event, for long polls
static char token[256];
// The live account, served whole by /api/chat:
//   me, guilds[] (text channels with last_message_id, voice rooms), dms[],
//   users{id: user}, friends[ids], presence{id: {status, activity}},
//   voice{channel_id: [states]}, reads{channel_id: {last_read, mentions}},
//   calls{channel_id: {ringing[ids], message_id}} (DM calls in progress or ringing)
static cJSON *tree;
// Bumped on every change to tree (/api/chat?v= answers 304 while it holds), seeded from the
// clock at READY so a restarted core never repeats a number the app holds.
static long tree_version;
static time_t pruned; // when users was last cut down to the people still referenced
static char *events[EVENT_RING];
static long event_floor; // cursors before this belong to a previous account
static long next_event; // sequence number of the next event

#ifndef __PROSPERO__
static void (*test_wait_hook)(void);
void chat_test_set_wait_hook(void (*hook)(void))
{
    pthread_mutex_lock(&lock);
    test_wait_hook = hook;
    pthread_mutex_unlock(&lock);
}
#endif

void chat_set_token(const char *t)
{
    pthread_mutex_lock(&lock);
    snprintf(token, sizeof token, "%s", t);
    pthread_mutex_unlock(&lock);
}

static unsigned session, edits; // lock
static char edits_chan[32];     // the open chat of the Control Center menu
unsigned chat_session(void)
{
    pthread_mutex_lock(&lock);
    const unsigned n = session;
    pthread_mutex_unlock(&lock);
    return n;
}
unsigned chat_edits(void)
{
    pthread_mutex_lock(&lock);
    const unsigned n = edits;
    pthread_mutex_unlock(&lock);
    return n;
}

void chat_reset(void)
{
    pthread_mutex_lock(&lock);
    session++;
    cJSON_Delete(tree);
    tree = NULL;
    token[0] = 0;
    for (int i = 0; i < EVENT_RING; i++) {
        free(events[i]);
        events[i] = NULL;
    }
    event_floor = ++next_event; // invalidate even polls waiting at the old end
    pthread_cond_broadcast(&event_ready);
    pthread_mutex_unlock(&lock);
}

unsigned chat_token(char *out, size_t cap)
{
    pthread_mutex_lock(&lock); // chat_reset clears it from the main thread
    snprintf(out, cap, "%s", token);
    const unsigned n = session;
    pthread_mutex_unlock(&lock);
    return n;
}

int chat_premium_type(void)
{
    pthread_mutex_lock(&lock);
    const cJSON *v = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "me"), "premium_type");
    const int premium = cJSON_IsNumber(v) && v->valuedouble == v->valueint ? v->valueint : -1;
    pthread_mutex_unlock(&lock);
    return premium;
}

static void copy(cJSON *dst, cJSON *src, const char *key)
{
    cJSON *v = cJSON_GetObjectItem(src, key);
    cJSON_AddItemToObject(dst, key, v ? cJSON_Duplicate(v, 1) : cJSON_CreateNull());
}

static const char *str(cJSON *o, const char *key)
{
    return cJSON_GetStringValue(cJSON_GetObjectItem(o, key));
}

static cJSON *trim_user(cJSON *u)
{
    cJSON *o = cJSON_CreateObject();
    copy(o, u, "id");
    copy(o, u, "username");
    copy(o, u, "global_name");
    copy(o, u, "avatar");
    return o;
}

// Adds or refreshes a user in tree.users (lock held).
static void remember_user(cJSON *u)
{
    const char *id = str(u, "id");
    cJSON *users = cJSON_GetObjectItem(tree, "users");
    if (!id || !users)
        return;
    cJSON_DeleteItemFromObject(users, id);
    cJSON_AddItemToObject(users, id, trim_user(u));
}

static void set_presence(const char *user_id, const char *status, cJSON *activities)
{
    cJSON *presence = cJSON_GetObjectItem(tree, "presence");
    if (!user_id || !presence)
        return;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "status", status ? status : "offline");
    // The first "Playing" (type 0) activity names the game; custom status (type 4) is skipped.
    cJSON *a;
    cJSON_ArrayForEach(a, activities)
    {
        if ((int)json_int(a, "type", 0) == 0 && str(a, "name"))
        {
            cJSON_AddStringToObject(p, "activity", str(a, "name"));
            break;
        }
    }
    cJSON_DeleteItemFromObject(presence, user_id);
    cJSON_AddItemToObject(presence, user_id, p);
}

// Moves a user's voice state to channel_id (NULL: left voice). Lock held.
static void set_voice(cJSON *state)
{
    cJSON *voice = cJSON_GetObjectItem(tree, "voice");
    const char *user_id = str(state, "user_id");
    if (!voice || !user_id)
        return;
    cJSON *list;
    cJSON_ArrayForEach(list, voice)
    {
        for (int i = cJSON_GetArraySize(list) - 1; i >= 0; i--)
        {
            const char *uid = str(cJSON_GetArrayItem(list, i), "user_id");
            if (uid && strcmp(uid, user_id) == 0)
                cJSON_DeleteItemFromArray(list, i);
        }
    }
    const char *channel = str(state, "channel_id");
    cJSON *member = cJSON_GetObjectItem(state, "member");
    if (member && cJSON_GetObjectItem(member, "user"))
        remember_user(cJSON_GetObjectItem(member, "user"));
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    if (me && strcmp(me, user_id) == 0)
    {
        cJSON_DeleteItemFromObject(tree, "my_voice");
        cJSON_AddItemToObject(tree, "my_voice", channel ? cJSON_CreateString(channel) : cJSON_CreateNull());
    }
    if (!channel)
        return;
    list = cJSON_GetObjectItem(voice, channel);
    if (!list)
        list = cJSON_AddArrayToObject(voice, channel);
    cJSON *s = cJSON_CreateObject();
    copy(s, state, "user_id");
    copy(s, state, "guild_id");
    copy(s, state, "self_mute");
    copy(s, state, "self_deaf");
    copy(s, state, "mute");
    copy(s, state, "deaf");
    copy(s, state, "self_stream"); // Go Live
    copy(s, state, "self_video");  // camera
    cJSON_AddItemToArray(list, s);
}

// The text channel or DM with this id, wherever it lives. Lock held.
static cJSON *find_channel(const char *id)
{
    cJSON *g, *c;
    if (!id)
        return NULL;
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, "channels"))
            if (str(c, "id") && strcmp(str(c, "id"), id) == 0)
                return c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
        if (str(c, "id") && strcmp(str(c, "id"), id) == 0)
            return c;
    return NULL;
}

static cJSON *read_state(const char *channel_id)
{
    cJSON *reads = cJSON_GetObjectItem(tree, "reads");
    cJSON *r = cJSON_GetObjectItem(reads, channel_id);
    if (!r)
    {
        r = cJSON_AddObjectToObject(reads, channel_id);
        cJSON_AddNullToObject(r, "last_read");
        cJSON_AddNumberToObject(r, "mentions", 0);
    }
    return r;
}

static void set_string(cJSON *o, const char *key, const char *value)
{
    cJSON_DeleteItemFromObject(o, key);
    cJSON_AddItemToObject(o, key, value ? cJSON_CreateString(value) : cJSON_CreateNull());
}

// A channel's seats go (its call ended, or its server left or came anew), our own with them. Otherwise their Live and
// camera marks would stand there again with the next call.
static void drop_seats(const char *channel)
{
    const char *mine = str(tree, "my_voice");
    if (mine && strcmp(mine, channel) == 0)
        set_string(tree, "my_voice", NULL);
    cJSON_DeleteItemFromObject(cJSON_GetObjectItem(tree, "voice"), channel);
}

// Discord permission bits used here.
#define PERM_ADMINISTRATOR (1ull << 3)
#define PERM_VIEW_CHANNEL (1ull << 10)
#define PERM_SEND_MESSAGES (1ull << 11)
#define PERM_CONNECT (1ull << 20)

static uint64_t perm_bits(cJSON *o, const char *key)
{
    const char *v = str(o, key); // permissions are decimal strings (64-bit)
    return v ? strtoull(v, NULL, 10) : 0;
}

static int has_role(cJSON *roles, const char *id)
{
    cJSON *r;
    cJSON_ArrayForEach(r, roles)
        if (cJSON_IsString(r) && strcmp(r->valuestring, id) == 0)
            return 1;
    return 0;
}

// The account's guild-wide permissions: @everyone plus its roles (Discord's
// documented order). my_roles is the member's role id list.
static uint64_t guild_permissions(cJSON *g, const char *me, cJSON *my_roles)
{
    const char *gid = str(g, "id");
    cJSON *props = cJSON_GetObjectItem(g, "properties");
    const char *owner = str(props ? props : g, "owner_id");
    if (me && owner && strcmp(me, owner) == 0)
        return ~0ull;
    uint64_t p = 0;
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(g, "roles"))
    {
        const char *id = str(r, "id");
        if (id && gid && (strcmp(id, gid) == 0 || has_role(my_roles, id)))
            p |= perm_bits(r, "permissions");
    }
    return (p & PERM_ADMINISTRATOR) ? ~0ull : p;
}

// Channel overwrites on top: @everyone, then all roles together, then the member.
static uint64_t channel_permissions(uint64_t base, cJSON *c, const char *gid, const char *me, cJSON *my_roles)
{
    if (base == ~0ull)
        return base;
    uint64_t allow = 0, deny = 0;
    cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(c, "permission_overwrites"))
        if (gid && str(o, "id") && strcmp(str(o, "id"), gid) == 0)
            base = (base & ~perm_bits(o, "deny")) | perm_bits(o, "allow");
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(c, "permission_overwrites"))
    {
        const char *id = str(o, "id");
        int type = (int)json_int(o, "type", 0);
        if (id && type == 0 && strcmp(id, gid ? gid : "") != 0 && has_role(my_roles, id)) {
            allow |= perm_bits(o, "allow");
            deny |= perm_bits(o, "deny");
        }
    }
    base = (base & ~deny) | allow;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(c, "permission_overwrites"))
    {
        const char *id = str(o, "id");
        int type = (int)json_int(o, "type", 0);
        if (id && me && type == 1 && strcmp(id, me) == 0)
            base = (base & ~perm_bits(o, "deny")) | perm_bits(o, "allow");
    }
    return base;
}

// The member's roles in guild index i: merged_members runs parallel to guilds.
static cJSON *my_roles_in(cJSON *d, int i, const char *me)
{
    cJSON *m, *members = cJSON_GetArrayItem(cJSON_GetObjectItem(d, "merged_members"), i);
    cJSON_ArrayForEach(m, members)
        if (me && str(m, "user_id") && strcmp(str(m, "user_id"), me) == 0)
            return cJSON_GetObjectItem(m, "roles");
    return NULL;
}

// Adds (or replaces) one guild channel in og, if this account can see it:
// text-like ones under "channels" (with can_send), voice and stage under "rooms".
static void put_channel(cJSON *og, cJSON *c)
{
    const char *id = str(c, "id");
    const char *lists[] = {"channels", "rooms"};
    for (int l = 0; l < 2; l++) {
        cJSON *list = cJSON_GetObjectItem(og, lists[l]), *e;
        int i = 0;
        cJSON_ArrayForEach(e, list)
        {
            if (id && str(e, "id") && strcmp(str(e, "id"), id) == 0) {
                cJSON_DeleteItemFromArray(list, i);
                break;
            }
            ++i;
        }
    }
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    const uint64_t base = perm_bits(og, "_base");
    const uint64_t perms = channel_permissions(base, c, str(og, "id"), me, cJSON_GetObjectItem(og, "_my_roles"));
    int type = (int)json_int(c, "type", 0);
    // ponytail: categories are kept regardless; their children carry their own overwrites.
    if (type != 4 && !(perms & PERM_VIEW_CHANNEL))
        return; // hidden from this account, as in the official client
    cJSON *oc = cJSON_CreateObject();
    copy(oc, c, "id");
    copy(oc, c, "name");
    copy(oc, c, "type");
    copy(oc, c, "position");
    copy(oc, c, "parent_id");
    if (type == 2 || type == 13) { // voice and stage
        cJSON_AddBoolToObject(oc, "can_connect", (perms & PERM_CONNECT) != 0);
        cJSON_AddItemToArray(cJSON_GetObjectItem(og, "rooms"), oc);
    } else if (type == 0 || type == 4 || type == 5) // text, category, announcement
    {
        copy(oc, c, "topic");
        copy(oc, c, "last_message_id");
        cJSON_AddBoolToObject(oc, "can_send", (perms & PERM_SEND_MESSAGES) != 0);
        cJSON_AddItemToArray(cJSON_GetObjectItem(og, "channels"), oc);
    }
    else
        cJSON_Delete(oc);
}

static cJSON *guild_of(const char *id)
{
    cJSON *g;
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
        if (id && str(g, "id") && strcmp(str(g, "id"), id) == 0)
            return g;
    return NULL;
}

// A guild's own emoji or stickers, trimmed: {id, name, animated, available} or
// {id, name, format_type, available}. Lock held.
static void put_emojis(cJSON *og, cJSON *src, const char *key)
{
    cJSON *list = cJSON_CreateArray(), *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(src, key))
    {
        cJSON *o = cJSON_CreateObject();
        copy(o, e, "id");
        copy(o, e, "name");
        copy(o, e, strcmp(key, "emojis") == 0 ? "animated" : "format_type");
        copy(o, e, "available");
        cJSON_AddItemToArray(list, o);
    }
    cJSON_DeleteItemFromObject(og, key);
    cJSON_AddItemToObject(og, key, list);
}

// One guild as the tree keeps it: visible channels (with can_send), rooms,
// and its voice states recorded. my_roles: the account's role ids there.
static cJSON *guild_tree(cJSON *g, const char *me, cJSON *my_roles)
{
    cJSON *c;
    const uint64_t base = guild_permissions(g, me, my_roles);
    cJSON *og = cJSON_CreateObject(), *props = cJSON_GetObjectItem(g, "properties");
    copy(og, g, "id");
    copy(og, props ? props : g, "name");
    copy(og, props ? props : g, "icon");
    copy(og, props ? props : g, "banner");
    copy(og, props ? props : g, "splash");
    copy(og, props ? props : g, "owner_id");
    copy(og, g, "member_count");
    copy(og, props ? props : g, "default_message_notifications"); // 0 all messages, 1 mentions
    put_emojis(og, cJSON_GetObjectItem(g, "emojis") ? g : props, "emojis");
    put_emojis(og, cJSON_GetObjectItem(g, "stickers") ? g : props, "stickers");
    cJSON_AddArrayToObject(og, "channels");
    cJSON_AddArrayToObject(og, "rooms");
    // Role names by id, so <@&id> in a message reads as the role.
    cJSON *names = cJSON_AddObjectToObject(og, "roles"), *role;
    cJSON_ArrayForEach(role, cJSON_GetObjectItem(g, "roles"))
        if (str(role, "id") && str(role, "name"))
            cJSON_AddStringToObject(names, str(role, "id"), str(role, "name"));
    // Kept for channel events later (CHANNEL_CREATE/UPDATE need the same inputs).
    char base_text[24];
    snprintf(base_text, sizeof base_text, "%llu", (unsigned long long)base);
    cJSON_AddStringToObject(og, "_base", base_text);
    cJSON_AddItemToObject(og, "_my_roles", my_roles ? cJSON_Duplicate(my_roles, 1) : cJSON_CreateArray());
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, "channels"))
        put_channel(og, c);
    cJSON *vs;
    cJSON_ArrayForEach(vs, cJSON_GetObjectItem(g, "voice_states"))
    {
        if (!cJSON_GetObjectItem(vs, "guild_id"))
            cJSON_AddItemToObject(vs, "guild_id", cJSON_Duplicate(cJSON_GetObjectItem(g, "id"), 1));
        set_voice(vs);
    }
    return og;
}

// GUILD_CREATE (joined or created a server, or opened a chat in one) and GUILD_DELETE (left it).
static void guild_changed(cJSON *d, int created)
{
    cJSON *guilds = cJSON_GetObjectItem(tree, "guilds"), *g;
    const char *id = str(d, "id");
    int i = 0;
    cJSON_ArrayForEach(g, guilds)
    {
        if (id && str(g, "id") && strcmp(str(g, "id"), id) == 0)
        {
            cJSON_DeleteItemFromArray(guilds, i);
            break;
        }
        ++i;
    }
    // Its voice seats too: a new copy of the server brings its own.
    cJSON *seats = cJSON_GetObjectItem(tree, "voice"), *next;
    for (cJSON *list = id && seats ? seats->child : NULL; list; list = next) {
        next = list->next;
        const char *gid = str(list->child, "guild_id");
        if (gid && strcmp(gid, id) == 0)
            drop_seats(list->string);
    }
    if (!created || cJSON_IsTrue(cJSON_GetObjectItem(d, "unavailable")))
        return;
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    cJSON *my_roles = NULL, *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(d, "members"))
        if (me && str(cJSON_GetObjectItem(m, "user"), "id") && strcmp(str(cJSON_GetObjectItem(m, "user"), "id"), me) == 0)
            my_roles = cJSON_GetObjectItem(m, "roles");
    cJSON_InsertItemInArray(guilds, i, guild_tree(d, me, my_roles)); // the same place, or the end when new
}

static void put_notify(cJSON *e);

// The account's own status, from READY's sessions and SESSIONS_REPLACE (lock): o, i, d, n or 0.
static char own_status;

static char status_letter(const char *s)
{
    if (!s)
        return 0;
    return !strcmp(s, "online") ? 'o' : !strcmp(s, "idle") ? 'i' : !strcmp(s, "dnd") ? 'd'
         : !strcmp(s, "invisible") || !strcmp(s, "offline") ? 'n' : 0;
}

static void set_own_status(cJSON *sessions)
{
    static const char rank[] = "niod"; // without Discord's own "all" sum, the strongest one counts
    char found = 0;
    cJSON *s;
    cJSON_ArrayForEach(s, sessions)
    {
        const char status = status_letter(str(s, "status")), *id = str(s, "session_id");
        if (!status)
            continue; // "unknown": a session that only follows the others, as Dcord's does
        if (id && strcmp(id, "all") == 0) {
            found = status;
            break;
        }
        if (!found || strchr(rank, status) > strchr(rank, found))
            found = status;
    }
    if (found)
        own_status = found;
    LOG("chat: %d sessions, own status %c", cJSON_GetArraySize(sessions), own_status ? own_status : '-');
}

static cJSON *by_id(cJSON *list, const char *id)
{
    cJSON *e;
    cJSON_ArrayForEach(e, list)
        if (id && str(e, "id") && strcmp(str(e, "id"), id) == 0)
            return e;
    return NULL;
}

// Keeps the read mark's flags Discord names; without any, the ones before still count.
static void put_flags(cJSON *r, cJSON *d)
{
    if (cJSON_IsNumber(cJSON_GetObjectItem(d, "flags"))) {
        cJSON_DeleteItemFromObject(r, "flags");
        copy(r, d, "flags");
    }
}

static void load_ready(cJSON *d)
{
    own_status = 0;
    set_own_status(cJSON_GetObjectItem(d, "sessions"));
    cJSON *t = cJSON_CreateObject(), *g, *c;
    tree = t; // remember_user and friends write here; the lock is held by the caller
    cJSON_AddItemToObject(t, "me", trim_user(cJSON_GetObjectItem(d, "user")));
    copy(cJSON_GetObjectItem(t, "me"), cJSON_GetObjectItem(d, "user"), "premium_type"); // Nitro: emoji from anywhere
    cJSON_AddObjectToObject(t, "users");
    cJSON_AddObjectToObject(t, "presence");
    cJSON_AddObjectToObject(t, "voice");
    cJSON_AddObjectToObject(t, "reads");
    cJSON_AddObjectToObject(t, "calls");
    cJSON_AddNullToObject(t, "my_voice");
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(d, "users"))
        remember_user(c);
    remember_user(cJSON_GetObjectItem(d, "user"));

    cJSON *guilds = cJSON_AddArrayToObject(t, "guilds");
    const char *me = str(cJSON_GetObjectItem(d, "user"), "id");
    int gi = -1;
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(d, "guilds"))
    {
        ++gi; // merged_members follows READY's guild order, unavailable ones included
        if (cJSON_IsTrue(cJSON_GetObjectItem(g, "unavailable")))
            continue; // only an id; GUILD_CREATE brings it when it is back
        cJSON_AddItemToArray(guilds, guild_tree(g, me, my_roles_in(d, gi, me)));
    }

    cJSON *dms = cJSON_AddArrayToObject(t, "dms");
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(d, "private_channels"))
    {
        cJSON *oc = cJSON_CreateObject();
        copy(oc, c, "id");
        copy(oc, c, "type");
        copy(oc, c, "last_message_id");
        copy(oc, c, "recipient_ids");
        copy(oc, c, "name"); // group DMs only
        copy(oc, c, "icon");
        cJSON_AddItemToArray(dms, oc);
    }

    cJSON *friends = cJSON_AddArrayToObject(t, "friends");
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(d, "relationships"))
    {
        if ((int)json_int(c, "type", 0) != 1) // 1 = friend
            continue;
        const char *id = str(c, "id");
        if (!id)
            id = str(cJSON_GetObjectItem(c, "user"), "id");
        if (cJSON_GetObjectItem(c, "user"))
            remember_user(cJSON_GetObjectItem(c, "user"));
        if (id)
            cJSON_AddItemToArray(friends, cJSON_CreateString(id));
    }

    // Discord's own notification settings: an object with entries (or, older, a bare list).
    cJSON_AddObjectToObject(t, "notify");
    cJSON *ugs = cJSON_GetObjectItem(d, "user_guild_settings");
    cJSON *entries = cJSON_IsArray(ugs) ? ugs : cJSON_GetObjectItem(ugs, "entries");
    cJSON_ArrayForEach(c, entries)
        put_notify(c);

    cJSON_ArrayForEach(c, cJSON_GetObjectItem(cJSON_GetObjectItem(d, "read_state"), "entries"))
    {
        const char *id = str(c, "id");
        if (!id)
            continue;
        cJSON *r = read_state(id);
        set_string(r, "last_read", str(c, "last_message_id"));
        cJSON_DeleteItemFromObject(r, "mentions");
        const int64_t count = json_int(c, "mention_count", 0);
        cJSON_AddNumberToObject(r, "mentions", count >= 0 && count <= INT_MAX ? (double)count : 0);
        put_flags(r, c);
    }
}

static void load_supplemental(cJSON *d)
{
    cJSON *p, *g, *vs;
    cJSON_ArrayForEach(p, cJSON_GetObjectItem(cJSON_GetObjectItem(d, "merged_presences"), "friends"))
        set_presence(str(p, "user_id"), str(p, "status"), cJSON_GetObjectItem(p, "activities"));
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(d, "guilds"))
    {
        cJSON_ArrayForEach(vs, cJSON_GetObjectItem(g, "voice_states"))
        {
            if (!cJSON_GetObjectItem(vs, "guild_id"))
                cJSON_AddItemToObject(vs, "guild_id", cJSON_Duplicate(cJSON_GetObjectItem(g, "id"), 1));
            set_voice(vs);
        }
    }
}

// Adds e to the event ring and wakes the long polls. Lock held; e stays the caller's.
static void store_event(cJSON *e)
{
    cJSON_AddNumberToObject(e, "seq", (double)next_event);
    char *s = cJSON_PrintUnformatted(e);
    free(events[next_event % EVENT_RING]);
    events[next_event % EVENT_RING] = s;
    next_event++;
    pthread_cond_broadcast(&event_ready);
}

static void push_event(const char *type, cJSON *d)
{
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "t", type);
    copy(e, d, "id");
    copy(e, d, "channel_id");
    copy(e, d, "guild_id");
    if (strncmp(type, "MESSAGE_REACTION_", 17) == 0) {
        copy(e, d, "message_id");
        copy(e, d, "user_id");
        cJSON *em = cJSON_GetObjectItem(d, "emoji");
        cJSON *oe = cJSON_AddObjectToObject(e, "emoji");
        copy(oe, em, "name");
        copy(oe, em, "id");
    }
    else if (strcmp(type, "MESSAGE_DELETE") != 0)
    {
        copy(e, d, "content");
        copy(e, d, "timestamp");
        copy(e, d, "edited_timestamp");
        copy(e, d, "nonce");
        copy(e, d, "attachments");
        copy(e, d, "mentions");
        copy(e, d, "referenced_message");
        copy(e, d, "type");
        copy(e, d, "sticker_items");
        if (cJSON_GetObjectItem(d, "notify")) { // MESSAGE_CREATE: worth a banner (message_created)
            copy(e, d, "notify");
            copy(e, d, "quiet");
        }
        copy(e, d, "reactions");
        copy(e, d, "message_snapshots");
        cJSON *embeds = cJSON_AddArrayToObject(e, "embeds"), *em; // titles only: embeds can be large
        cJSON_ArrayForEach(em, cJSON_GetObjectItem(d, "embeds"))
        {
            cJSON *t = cJSON_CreateObject();
            copy(t, em, "title");
            cJSON_AddItemToArray(embeds, t);
        }
        cJSON *a = cJSON_GetObjectItem(d, "author");
        if (a)
            cJSON_AddItemToObject(e, "author", trim_user(a));
    }
    store_event(e);
    cJSON_Delete(e);
}

// CALL_CREATE / CALL_UPDATE / CALL_DELETE. The calls entry holds who is ringing; the
// event tells the app to look (the app's ring screen does not wait for a tree refresh).
static void ring_alert(cJSON *d);

static int has_ringing(cJSON *call, const char *me)
{
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(call, "ringing"))
        if (me && cJSON_IsString(r) && strcmp(r->valuestring, me) == 0)
            return 1;
    return 0;
}

static void call_changed(cJSON *d, int gone)
{
    const char *cid = str(d, "channel_id");
    if (!cid)
        return;
    cJSON *calls = cJSON_GetObjectItem(tree, "calls");
    // The caller is kept while the ring message is the same one (CALL_UPDATE re-sends the call).
    char caller[24] = "";
    cJSON *old = cJSON_GetObjectItem(calls, cid);
    if (old && !gone && strcmp(str(old, "message_id") ? str(old, "message_id") : "", str(d, "message_id") ? str(d, "message_id") : "") == 0)
        snprintf(caller, sizeof caller, "%s", str(old, "caller") ? str(old, "caller") : "");
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    int was_ringing = old && has_ringing(old, me);
    if (!gone && !was_ringing && has_ringing(d, me))
        ring_alert(d);
    cJSON_DeleteItemFromObject(calls, cid);
    if (gone)
        drop_seats(cid);
    else {
        cJSON *c = cJSON_AddObjectToObject(calls, cid), *r, *vs;
        cJSON *ringing = cJSON_AddArrayToObject(c, "ringing");
        cJSON_ArrayForEach(r, cJSON_GetObjectItem(d, "ringing"))
            if (cJSON_IsString(r))
                cJSON_AddItemToArray(ringing, cJSON_CreateString(r->valuestring));
        set_string(c, "message_id", str(d, "message_id"));
        set_string(c, "caller", caller);
        cJSON_ArrayForEach(vs, cJSON_GetObjectItem(d, "voice_states"))
            set_voice(vs);
    }
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "t", "CALL");
    cJSON_AddStringToObject(e, "channel", cid);
    store_event(e);
    cJSON_Delete(e);
}

// ---- notifications ----------------------------------------------------------------
// Discord's own settings decide first (mutes, each server's "All messages / Only
// mentions / Nothing", @everyone and role mentions), then the app's (prefs.h).

static void (*alert_sink)(const char *context, const char *text, const char *icon, int urgent);
// Composed under the lock, sent after it (gateway thread only).
static char alert_title[160], alert_body[200], alert_icon[160];
static int alert_urgent;

void chat_set_alert(void (*sink)(const char *context, const char *text, const char *icon, int urgent))
{
    alert_sink = sink;
}

static int (*private_now)(void);

void chat_set_private(int (*check)(void))
{
    private_now = check;
}

// One user_guild_settings entry, by guild id ("@me" for DMs). Lock held.
static void put_notify(cJSON *e)
{
    cJSON *all = cJSON_GetObjectItem(tree, "notify");
    const char *key = str(e, "guild_id") ? str(e, "guild_id") : "@me";
    cJSON *o = cJSON_CreateObject();
    copy(o, e, "muted");
    copy(o, e, "mute_config");
    copy(o, e, "message_notifications");
    copy(o, e, "suppress_everyone");
    copy(o, e, "suppress_roles");
    copy(o, e, "channel_overrides");
    cJSON_DeleteItemFromObject(all, key);
    cJSON_AddItemToObject(all, key, o);
}

// Muted, and the mute has not run out ("until 8 AM" ends; "until I turn it back on" does not).
static int muted_now(cJSON *o)
{
    if (!cJSON_IsTrue(cJSON_GetObjectItem(o, "muted")))
        return 0;
    const char *end = str(cJSON_GetObjectItem(o, "mute_config"), "end_time");
    struct tm tm = {0};
    if (!end || sscanf(end, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
                       &tm.tm_sec) != 6)
        return 1;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return timegm(&tm) > time(NULL);
}

static cJSON *override_of(cJSON *entry, const char *channel)
{
    cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(entry, "channel_overrides"))
        if (channel && str(o, "channel_id") && strcmp(str(o, "channel_id"), channel) == 0)
            return o;
    return NULL;
}

static int has_id(cJSON *list, const char *id)
{
    cJSON *x;
    cJSON_ArrayForEach(x, list)
        if (id && cJSON_GetStringValue(x) && strcmp(cJSON_GetStringValue(x), id) == 0)
            return 1;
    return 0;
}

// The message mentions us as Discord counts it: by name, @everyone/@here (unless the server
// suppresses it for us), or one of our roles (unless suppressed).
static int mentions_me(cJSON *d, const char *me)
{
    cJSON *m, *e = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "notify"), str(d, "guild_id") ? str(d, "guild_id") : "");
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(d, "mentions"))
        if (me && str(m, "id") && strcmp(str(m, "id"), me) == 0)
            return 1;
    if (cJSON_IsTrue(cJSON_GetObjectItem(d, "mention_everyone")) && !cJSON_IsTrue(cJSON_GetObjectItem(e, "suppress_everyone")))
        return 1;
    if (!cJSON_IsTrue(cJSON_GetObjectItem(e, "suppress_roles")))
        cJSON_ArrayForEach(m, cJSON_GetObjectItem(d, "mention_roles"))
            if (has_id(cJSON_GetObjectItem(guild_of(str(d, "guild_id")), "_my_roles"), cJSON_GetStringValue(m)))
                return 1;
    return 0;
}

// A new message from someone else that counts as a mention: it mentions us, or it is a DM (the
// rule message_created counts mentions by). Lock held.
static int msg_counts_as_mention(cJSON *d)
{
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id"), *author = str(cJSON_GetObjectItem(d, "author"), "id");
    const int t = (int)json_int(d, "type", 0);
    if (!me || !author || strcmp(me, author) == 0 || (t != 0 && t != 19))
        return 0;
    return !str(d, "guild_id") || mentions_me(d, me);
}

// What a new message is worth: 0 nothing, 1 a server message, 2 a mention, 3 a DM.
// ponytail: a thread's parent channel is not looked up, so a muted channel's threads still alert.
static int notify_kind(cJSON *d, const char *me)
{
    int type = (int)json_int(d, "type", 0);
    if (type != 0 && type != 19) // plain messages and replies; not joins, pins, calls
        return 0;
    const char *channel = str(d, "channel_id"), *guild = str(d, "guild_id");
    cJSON *notify = cJSON_GetObjectItem(tree, "notify");
    if (!guild)
        return muted_now(override_of(cJSON_GetObjectItem(notify, "@me"), channel)) || !prefs_get("notify_dm") ? 0 : 3;
    cJSON *e = cJSON_GetObjectItem(notify, guild), *g = guild_of(guild), *c = find_channel(channel);
    cJSON *chain[3] = {override_of(e, channel), override_of(e, c ? str(c, "parent_id") : NULL), e};
    int level = 3; // 3: as the next one up says
    for (int i = 0; i < 3; i++) {
        if (muted_now(chain[i]))
            return 0;
        cJSON *n = cJSON_GetObjectItem(chain[i], "message_notifications");
        if (level == 3 && cJSON_IsNumber(n))
            level = n->valueint;
    }
    if (level == 3) {
        cJSON *n = cJSON_GetObjectItem(g, "default_message_notifications");
        level = cJSON_IsNumber(n) ? n->valueint : 1;
    }
    if (mentions_me(d, me))
        return level != 2 && prefs_get("notify_dm") ? 2 : 0;
    int server = prefs_get("notify_server"); // 0 off, 1 as set in Discord, 2 every message
    return server == 2 || (server == 1 && level == 0) ? 1 : 0;
}

// Discord's markup as text: <@id> as @name, <@&id> as @role, <#id> as #channel, <:name:id> as :name:.
// mentions: the message's own list, for people the account tree does not hold.
static void plain_text(const char *in, cJSON *guild, cJSON *mentions, char *out, size_t cap)
{
    size_t n = 0;
    while (in && *in && n + 1 < cap) {
        const char *end = *in == '<' ? strchr(in, '>') : NULL;
        char tok[96], name[404] = ""; // a channel's name has up to 100 letters of 4 bytes
        if (end && end - in - 1 < (long)sizeof tok) {
            memcpy(tok, in + 1, (size_t)(end - in - 1));
            tok[end - in - 1] = 0;
            const char *u = NULL;
            if (tok[0] == '@' && tok[1] == '&')
                u = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(guild, "roles"), tok + 2));
            else if (tok[0] == '@') {
                const char *id = tok + (tok[1] == '!' ? 2 : 1);
                cJSON *who = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), id), *one;
                if (!who)
                    cJSON_ArrayForEach(one, mentions) // somebody new: the message itself has the name
                        if (str(one, "id") && strcmp(str(one, "id"), id) == 0) who = one;
                u = str(who, "global_name") ? str(who, "global_name") : str(who, "username");
                if (!u && *id && strspn(id, "0123456789") == strlen(id))
                    u = "unknown-user"; // as Discord shows it
            } else if (tok[0] == '#') {
                u = str(find_channel(tok + 1), "name");
                if (!u && tok[1] && strspn(tok + 1, "0123456789") == strlen(tok + 1))
                    u = "unknown"; // one they cannot see
            }
            if (u)
                snprintf(name, sizeof name, "%c%s", tok[0], u);
            else if (tok[0] == ':' || (tok[0] == 'a' && tok[1] == ':')) {
                const char *s = strchr(tok, ':') + 1, *t = strchr(s, ':');
                if (t)
                    snprintf(name, sizeof name, ":%.*s:", (int)(t - s), s);
            }
        }
        if (name[0]) {
            int w = snprintf(out + n, cap - n, "%s", name);
            n = w < 0 ? n : n + (size_t)w < cap ? n + (size_t)w : cap - 1;
            in = end + 1;
        } else
            out[n++] = *in++;
    }
    // R20-16: truncation at the bounded reader limit must keep complete UTF-8.
    if (n) {
        size_t start = n - 1;
        while (start && ((unsigned char)out[start] & 0xc0) == 0x80) start--;
        const unsigned char c = (unsigned char)out[start];
        const size_t bytes = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (n - start < bytes) n = start;
    }
    out[n] = 0;
}

// The PS5 alert: who and where, what, and the sender's avatar.
static void alert_text(cJSON *d)
{
    cJSON *author = cJSON_GetObjectItem(d, "author"), *g = guild_of(str(d, "guild_id"));
    const char *who = str(cJSON_GetObjectItem(d, "member"), "nick");
    if (!who)
        who = str(author, "global_name") ? str(author, "global_name") : str(author, "username");
    plain_text(str(d, "content"), g, cJSON_GetObjectItem(d, "mentions"), alert_body, sizeof alert_body);
    if (!alert_body[0])
        snprintf(alert_body, sizeof alert_body, "%s",
                 cJSON_GetArraySize(cJSON_GetObjectItem(d, "sticker_items")) > 0 ? "sent a sticker"
                                                                                : "sent an attachment");
    cJSON *c = find_channel(str(d, "channel_id"));
    if (g)
        snprintf(alert_title, sizeof alert_title, "%s · %s #%s", who ? who : "Someone",
                 str(g, "name") ? str(g, "name") : "a server", str(c, "name") ? str(c, "name") : "");
    else
        snprintf(alert_title, sizeof alert_title, "%s", who ? who : "Someone");
    plain_letters(alert_title, alert_title, sizeof alert_title); // the PS5 draws styled letters as squares
    plain_letters(alert_body, alert_body, sizeof alert_body);
    if (str(author, "id") && str(author, "avatar"))
        snprintf(alert_icon, sizeof alert_icon, "https://cdn.discordapp.com/avatars/%s/%s.png?size=128",
                 str(author, "id"), str(author, "avatar"));
    else
        snprintf(alert_icon, sizeof alert_icon, "https://cdn.discordapp.com/embed/avatars/0.png");
}

// A DM call starts ringing us: "Incoming call", who, their avatar; at once, quiet hours or not.
static void ring_alert(cJSON *d)
{
    if (!alert_sink)
        return;
    cJSON *dm = find_channel(str(d, "channel_id"));
    cJSON *ids = cJSON_GetObjectItem(dm, "recipient_ids");
    cJSON *who = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), cJSON_GetStringValue(cJSON_GetArrayItem(ids, 0)));
    const char *name = str(dm, "name");
    if (!name || !*name)
        name = str(who, "global_name") ? str(who, "global_name") : str(who, "username");
    snprintf(alert_title, sizeof alert_title, "Incoming call");
    snprintf(alert_body, sizeof alert_body, "%s is calling", name ? name : "Someone");
    if (cJSON_GetArraySize(ids) == 1 && str(who, "id") && str(who, "avatar"))
        snprintf(alert_icon, sizeof alert_icon, "https://cdn.discordapp.com/avatars/%s/%s.png?size=128", str(who, "id"),
                 str(who, "avatar"));
    else
        snprintf(alert_icon, sizeof alert_icon, "https://cdn.discordapp.com/embed/avatars/0.png");
    alert_urgent = 1;
}

static void message_created(cJSON *d)
{
    const char *channel_id = str(d, "channel_id");
    const char *id = str(d, "id");
    if (!channel_id || !id)
        return;
    // A call's ring message (type 3) names who started the call.
    cJSON *call = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "calls"), channel_id);
    if (call && (int)json_int(d, "type", 0) == 3 &&
        strcmp(str(call, "message_id") ? str(call, "message_id") : "", id) == 0) {
        const char *who = str(cJSON_GetObjectItem(d, "author"), "id");
        set_string(call, "caller", who ? who : "");
    }
    cJSON *c = find_channel(channel_id);
    if (c)
        set_string(c, "last_message_id", id);
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    const char *author = str(cJSON_GetObjectItem(d, "author"), "id");
    cJSON *r = read_state(channel_id);
    if (me && author && strcmp(me, author) == 0)
    {
        set_string(r, "last_read", id); // your own message reads the channel
        return;
    }
    const int t = (int)json_int(d, "type", 0); // 1, 2, 4-6: a group DM's members, name, icon, pins
    const int notice = t == 1 || t == 2 || (t >= 4 && t <= 6);
    if ((!str(d, "guild_id") && !notice) || mentions_me(d, me)) // every DM message counts, as in Discord
    {
        const double n = (double)json_int(r, "mentions", 0);
        cJSON_DeleteItemFromObject(r, "mentions");
        cJSON_AddNumberToObject(r, "mentions", n + 1);
    }
    // For the app's banner (notify, quiet) and, sent after the lock, the PS5 alert.
    const int kind = private_now && private_now() ? 0 : notify_kind(d, me), quiet = kind && notify_quiet_now();
    cJSON_AddNumberToObject(d, "notify", kind);
    cJSON_AddBoolToObject(d, "quiet", quiet);
    if (kind && !quiet && alert_sink)
        alert_text(d);
}

static int dm_listed(const char *id)
{
    cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
        if (id && str(c, "id") && strcmp(str(c, "id"), id) == 0)
            return 1;
    return 0;
}

static void (*msg_sink)(const char *type, cJSON *d, int mention);

void chat_set_message_sink(void (*sink)(const char *type, cJSON *d, int mention))
{
    msg_sink = sink;
}

void chat_dispatch(const char *type, cJSON *d)
{
    if (strcmp(type, "MESSAGE_DELETE_BULK") == 0) { // the app and the overlay know single ones
        cJSON *id;
        cJSON_ArrayForEach(id, cJSON_GetObjectItem(d, "ids")) {
            cJSON *one = cJSON_CreateObject();
            cJSON_AddItemToObject(one, "id", cJSON_Duplicate(id, 1));
            copy(one, d, "channel_id");
            copy(one, d, "guild_id");
            chat_dispatch("MESSAGE_DELETE", one);
            cJSON_Delete(one);
        }
    }
    int changed = 1; // the tree changed (tree_version): not for typing, edits, reactions and the rest
    int mention = 0; // a new message that counts as a mention (see message_created)
    int new_session = 0;
    pthread_mutex_lock(&lock);
    if ((strcmp(type, "MESSAGE_UPDATE") == 0 || strncmp(type, "MESSAGE_DELETE", 14) == 0) && str(d, "channel_id") &&
        strcmp(str(d, "channel_id"), edits_chan) == 0)
        edits++;
    if (strcmp(type, "READY") == 0)
    {
        if (tree) { // a new session, not a resume: what was sent in between never comes
            event_floor = ++next_event;
            pthread_cond_broadcast(&event_ready);
            new_session = 1;
        }
        cJSON_Delete(tree);
        tree = NULL;
        load_ready(d);
        cJSON *call;
        cJSON_ArrayForEach(call, cJSON_GetObjectItem(d, "calls"))
            call_changed(call, 0);
        tree_version = (long)time(NULL) << 16;
    }
    else if (!tree)
    {
        // Nothing to update before READY.
    }
    else if (strcmp(type, "SESSIONS_REPLACE") == 0)
    {
        set_own_status(d);
        changed = 0;
    }
    else if (strcmp(type, "READY_SUPPLEMENTAL") == 0)
        load_supplemental(d);
    else if (strcmp(type, "PRESENCE_UPDATE") == 0 && !cJSON_GetObjectItem(d, "guild_id"))
        set_presence(str(cJSON_GetObjectItem(d, "user"), "id"), str(d, "status"), cJSON_GetObjectItem(d, "activities"));
    else if (strcmp(type, "VOICE_STATE_UPDATE") == 0)
        set_voice(d);
    else if (strcmp(type, "CALL_CREATE") == 0 || strcmp(type, "CALL_UPDATE") == 0)
        call_changed(d, 0);
    else if (strcmp(type, "CALL_DELETE") == 0)
        call_changed(d, 1);
    else if (strcmp(type, "GUILD_CREATE") == 0 || strcmp(type, "GUILD_DELETE") == 0)
        guild_changed(d, type[6] == 'C');
    else if ((strcmp(type, "CHANNEL_CREATE") == 0 || strcmp(type, "CHANNEL_UPDATE") == 0) && guild_of(str(d, "guild_id")))
        put_channel(guild_of(str(d, "guild_id")), d);
    else if (strcmp(type, "CHANNEL_DELETE") == 0 && guild_of(str(d, "guild_id")))
    {
        cJSON *gone = cJSON_Duplicate(d, 1); // same id, nothing visible: put_channel only removes
        cJSON_DeleteItemFromObject(gone, "permission_overwrites"); // replacing a missing key leaks
        cJSON_AddArrayToObject(gone, "permission_overwrites");
        cJSON_DeleteItemFromObject(gone, "type");
        cJSON_AddNumberToObject(gone, "type", 99);
        put_channel(guild_of(str(d, "guild_id")), gone);
        cJSON_Delete(gone);
    }
    // ponytail: role and member updates (permission changes) show after a reconnect.
    else if (strcmp(type, "MESSAGE_ACK") == 0 && str(d, "channel_id"))
    {
        cJSON *r = read_state(str(d, "channel_id"));
        set_string(r, "last_read", str(d, "message_id"));
        cJSON_DeleteItemFromObject(r, "mentions");
        cJSON_AddNumberToObject(r, "mentions", 0);
        put_flags(r, d);
    }
    else if (strcmp(type, "CHANNEL_CREATE") == 0 && (json_int(d, "type", 0) == 1 || json_int(d, "type", 0) == 3) &&
             !dm_listed(str(d, "id"))) // a DM (1) or group DM (3), once: Discord resends a known one
    {
        cJSON *oc = cJSON_CreateObject(), *r;
        copy(oc, d, "id");
        copy(oc, d, "type");
        copy(oc, d, "last_message_id");
        copy(oc, d, "name"); // group DMs only
        copy(oc, d, "icon");
        cJSON *ids = cJSON_AddArrayToObject(oc, "recipient_ids");
        cJSON_ArrayForEach(r, cJSON_GetObjectItem(d, "recipients"))
        {
            remember_user(r);
            cJSON_AddItemToArray(ids, cJSON_CreateString(str(r, "id") ? str(r, "id") : ""));
        }
        cJSON_AddItemToArray(cJSON_GetObjectItem(tree, "dms"), oc);
    }
    else if (strncmp(type, "MESSAGE_", 8) == 0 &&
             (strcmp(type + 8, "CREATE") == 0 || strcmp(type + 8, "UPDATE") == 0 || strcmp(type + 8, "DELETE") == 0 ||
              strcmp(type + 8, "REACTION_ADD") == 0 || strcmp(type + 8, "REACTION_REMOVE") == 0))
    {
        changed = strcmp(type, "MESSAGE_CREATE") == 0; // a new last message, unread counts
        if (changed) {
            message_created(d);
            mention = msg_counts_as_mention(d);
        }
        push_event(type, d);
    }
    else if (strcmp(type, "USER_GUILD_SETTINGS_UPDATE") == 0)
        put_notify(d);
    else if ((strcmp(type, "GUILD_EMOJIS_UPDATE") == 0 || strcmp(type, "GUILD_STICKERS_UPDATE") == 0) &&
             guild_of(str(d, "guild_id")))
        put_emojis(guild_of(str(d, "guild_id")), d, type[6] == 'E' ? "emojis" : "stickers");
    else
        changed = 0;
    if (tree && changed)
        tree_version++;
    pthread_mutex_unlock(&lock);
    if (alert_title[0]) {
        alert_sink(alert_title, alert_body, alert_icon, alert_urgent);
        alert_title[0] = 0;
        alert_urgent = 0;
    }
    if (msg_sink && strncmp(type, "MESSAGE_", 8) == 0 &&
        (strcmp(type + 8, "CREATE") == 0 || strcmp(type + 8, "UPDATE") == 0 || strcmp(type + 8, "DELETE") == 0))
        msg_sink(type, d, mention);
    if (msg_sink && new_session)
        msg_sink("READY", d, 0);
}

char chat_own_status(void)
{
    pthread_mutex_lock(&lock);
    const char c = tree ? own_status : 0;
    pthread_mutex_unlock(&lock);
    return c;
}

int chat_me_id(char *out, size_t cap)
{
    int ok = 0;
    pthread_mutex_lock(&lock);
    const char *id = tree ? str(cJSON_GetObjectItem(tree, "me"), "id") : NULL;
    if (id) {
        snprintf(out, cap, "%s", id);
        ok = 1;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

static cJSON *active_call(const char *channel_id)
{
    return cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "calls"), channel_id);
}

int chat_call_active(const char *channel_id)
{
    pthread_mutex_lock(&lock);
    int on = active_call(channel_id) != NULL;
    pthread_mutex_unlock(&lock);
    return on;
}

// Lock held. The name a person shows: their display name, else their username.
static const char *display_name(const char *user_id)
{
    cJSON *u = user_id ? cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), user_id) : NULL;
    return str(u, "global_name") ? str(u, "global_name") : str(u, "username") ? str(u, "username") : "Someone";
}

static int room_id(const char *s)
{
    return s && *s && *s != '0' && strlen(s) <= 20 && strspn(s, "0123456789") == strlen(s);
}

// Listing and dispatch use the same eligibility check under lock. Voice seats can
// outlive CALL_DELETE. Only an entry in calls makes a group joinable.
static int room_allowed(cJSON *guild, cJSON *channel, cJSON *seats, cJSON *call)
{
    const int type = (int)json_int(channel, "type", 0);
    if (!guild) return type == 3 && call;
    const char *gid = seats && seats->child ? str(seats->child, "guild_id") : NULL;
    return (!gid || !strcmp(gid, str(guild, "id"))) && cJSON_IsTrue(cJSON_GetObjectItem(channel, "can_connect")) &&
           (type == 2 || (type == 13 && seats && seats->child));
}

int chat_join_room(const char *guild, const char *channel, void (*join)(const char *, const char *))
{
    if (!room_id(channel) || (*guild && !room_id(guild))) return 0;
    pthread_mutex_lock(&lock);
    cJSON *g = *guild ? guild_of(guild) : NULL, *c;
    cJSON *seats = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "voice"), channel);
    int active = 0;
    cJSON_ArrayForEach(c, (*guild ? cJSON_GetObjectItem(g, "rooms") : cJSON_GetObjectItem(tree, "dms")))
        if (str(c, "id") && !strcmp(str(c, "id"), channel)) {
            active = room_allowed(g, c, seats, g ? NULL : active_call(channel));
            break;
        }
    // Still under the lock: a CALL_DELETE is then handled before the check, or after the join is
    // queued, where voice_check_live_join drops it.
    if (active) join(*guild ? guild : NULL, channel);
    pthread_mutex_unlock(&lock);
    return active;
}

typedef struct {
    cJSON *guild, *channel, *seats, *call;
    const char *id;
    uint64_t rank;
    int ours, live;
} room_ref;

static int room_by_id(const void *a, const void *b)
{
    const room_ref *x = a, *y = b;
    return strcmp(x->id, y->id);
}

static int room_compare(const char *a, const char *b)
{
    for (;;) {
        int x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y || !x) return x - y;
    }
}

static const char *room_title(cJSON *item, const char *fallback)
{
    const char *name = str(item, "name");
    return name && *name ? name : fallback;
}

static int room_order(const void *a, const void *b)
{
    const room_ref *x = a, *y = b;
    if (x->live != y->live) return y->live - x->live;
    if (!x->live) {
        int cmp = room_compare(room_title(x->guild, "Server"), room_title(y->guild, "Server"));
        if (!cmp) cmp = strcmp(str(x->guild, "id"), str(y->guild, "id"));
        if (!cmp) cmp = room_compare(room_title(x->channel, "Voice room"), room_title(y->channel, "Voice room"));
        return cmp ? cmp : room_by_id(a, b);
    }
    if (x->ours != y->ours) return y->ours - x->ours;
    if ((x->guild == NULL) != (y->guild == NULL)) return x->guild ? 1 : -1;
    if (x->rank != y->rank) return x->rank > y->rank ? -1 : 1;
    return room_by_id(a, b);
}

// Bound each name separately so a long first name cannot consume the whole line.
static void room_name(char *dst, size_t cap, const char *name, size_t limit)
{
    char plain[128];
    plain_letters(name, plain, sizeof plain);
    name = plain;
    size_t at = strlen(dst), n = strlen(name);
    if (n > limit) n = limit;
    while (n && ((unsigned char)name[n] & 0xc0) == 0x80) n--;
    if (at + n + (at ? 2 : 0) < cap) snprintf(dst + at, cap - at, "%s%.*s", at ? ", " : "", (int)n, name);
}

int chat_room_page(const char *ours, const char *focus, int *offset, chat_room *out, int cap, int *total, int *live)
{
    *total = *live = 0;
    pthread_mutex_lock(&lock);
    cJSON *guilds = cJSON_GetObjectItem(tree, "guilds"), *dms = cJSON_GetObjectItem(tree, "dms"), *g, *c;
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    // cJSON objects are linked lists. Index the channels once, then visit each
    // voice bucket and active call once, even on accounts with thousands of rooms.
    size_t size = cJSON_GetArraySize(dms);
    cJSON_ArrayForEach(g, guilds) size += cJSON_GetArraySize(cJSON_GetObjectItem(g, "rooms"));
    room_ref *list = size && size <= INT_MAX ? calloc(size, sizeof *list) : NULL;
    if (!me || (size && !list) || *offset < 0 || cap <= 0) {
        free(list);
        pthread_mutex_unlock(&lock);
        return -1;
    }
    int count = 0;
    cJSON_ArrayForEach(g, guilds)
        if (room_id(str(g, "id")))
            cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, "rooms"))
                if (room_id(str(c, "id")))
                    list[count++] = (room_ref){.guild = g, .channel = c, .id = str(c, "id")};
    cJSON_ArrayForEach(c, dms)
        if (json_int(c, "type", 0) == 3 && room_id(str(c, "id")))
            list[count++] = (room_ref){.channel = c, .id = str(c, "id")};
    if (count > 1) qsort(list, (size_t)count, sizeof *list, room_by_id);
    for (int calls = 0; count && calls <= 1; calls++) {
        cJSON *entry;
        cJSON_ArrayForEach(entry, cJSON_GetObjectItem(tree, calls ? "calls" : "voice")) {
            if (!room_id(entry->string)) continue;
            room_ref key = {.id = entry->string};
            room_ref *r = bsearch(&key, list, (size_t)count, sizeof *list, room_by_id);
            if (!r) continue;
            if (calls) r->call = entry;
            else r->seats = entry;
        }
    }
    int n = 0;
    for (int i = 0; i < count; i++) {
        room_ref *r = list + i;
        if (!room_allowed(r->guild, r->channel, r->seats, r->call)) continue;
        const char *msg = str(r->call, "message_id");
        r->rank = r->guild ? (uint64_t)cJSON_GetArraySize(r->seats) : msg ? strtoull(msg, NULL, 10) : 0;
        r->live = !r->guild || r->rank;
        r->ours = !strcmp(r->id, ours);
        *live += r->live;
        list[n++] = *r;
    }
    if (n > 1) qsort(list, (size_t)n, sizeof *list, room_order);
    *total = n;
    int copied = 0;
    // Reordering can move the selected channel outside the window (especially
    // when joining pins it first). Keep three rows of overlap between pages.
    const int step = cap > 3 ? cap - 3 : 1;
    if (focus && *focus)
        for (int i = 0; i < n; i++)
            if (!strcmp(list[i].id, focus) && (i < *offset || i - *offset >= cap)) {
                *offset = i < cap ? 0 : (1 + (i - cap) / step) * step;
                break;
            }
    for (int i = *offset; i < n && copied < cap; i++) {
        room_ref *r = list + i;
        chat_room *row = out + copied++;
        memset(row, 0, sizeof *row);
        row->ours = r->ours;
        const char *name = str(r->channel, "name");
        if (r->guild) strcpy(row->guild, str(r->guild, "id"));
        const char *icon = str(r->guild ? r->guild : r->channel, "icon");
        snprintf(row->icon, sizeof row->icon, "%s", icon && strlen(icon) < sizeof row->icon ? icon : "");
        row->owned = r->guild && str(r->guild, "owner_id") && !strcmp(str(r->guild, "owner_id"), me);
        strcpy(row->chan, r->id);
        room_name(row->server, sizeof row->server, r->guild ? room_title(r->guild, "Server") : "Group call", 63);
        if (name && *name) room_name(row->name, sizeof row->name, name, 63);
        cJSON *v;
        if (!row->name[0])
            cJSON_ArrayForEach(v, cJSON_GetObjectItem(r->channel, "recipient_ids"))
                if (cJSON_IsString(v) && strcmp(v->valuestring, me))
                    room_name(row->name, sizeof row->name, display_name(v->valuestring), 30);
        if (!row->name[0]) {
            row->unnamed = 1;
            strcpy(row->name, r->guild ? "Voice room" : "Group call");
        }
        // The first three; you before the others.
        cJSON_ArrayForEach(v, r->seats)
            if (row->count++ < 3 && str(v, "user_id") && !strcmp(str(v, "user_id"), me)) {
                row->you = 1;
                room_name(row->names, sizeof row->names, "You", 30);
            }
        int seat = 0;
        cJSON_ArrayForEach(v, r->seats)
            if (seat++ < 3 && !(str(v, "user_id") && !strcmp(str(v, "user_id"), me)))
                room_name(row->names, sizeof row->names, display_name(str(v, "user_id")), 30);
        // CALL_CREATE may precede the caller's voice state. Zero is reserved for Other.
        if (!r->guild && !row->count) row->count = 1;
    }
    free(list);
    pthread_mutex_unlock(&lock);
    return copied;
}

static void person_of(const char *id, chat_person *p) // under lock
{
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", id);
    plain_letters(display_name(id), p->name, sizeof p->name);
    const char *avatar = str(cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), id), "avatar");
    snprintf(p->avatar, sizeof p->avatar, "%s", avatar ? avatar : "");
}

static int seated(const char *channel_id, const char *me, chat_person *out, int max) // under lock
{
    int n = 0;
    cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "voice"), channel_id))
    {
        const char *id = str(s, "user_id");
        if (!id || (me && strcmp(id, me) == 0) || n >= max)
            continue;
        person_of(id, out + n);
        out[n].muted = cJSON_IsTrue(cJSON_GetObjectItem(s, "self_mute")) || cJSON_IsTrue(cJSON_GetObjectItem(s, "mute"));
        out[n].deaf = cJSON_IsTrue(cJSON_GetObjectItem(s, "self_deaf")) || cJSON_IsTrue(cJSON_GetObjectItem(s, "deaf"));
        out[n].streaming = cJSON_IsTrue(cJSON_GetObjectItem(s, "self_stream"));
        out[n].video = cJSON_IsTrue(cJSON_GetObjectItem(s, "self_video"));
        n++;
    }
    return n;
}

int chat_room_people(const char *channel_id, chat_person *out, int max)
{
    pthread_mutex_lock(&lock);
    const int n = tree ? seated(channel_id, str(cJSON_GetObjectItem(tree, "me"), "id"), out, max) : 0;
    pthread_mutex_unlock(&lock);
    return n;
}

int chat_dm_friend(const char *channel_id, chat_person *out)
{
    int found = 0;
    cJSON *c;
    pthread_mutex_lock(&lock);
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
    {
        const char *id = cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(c, "recipient_ids"), 0));
        if (id && json_int(c, "type", 0) == 1 && str(c, "id") && strcmp(str(c, "id"), channel_id) == 0) {
            person_of(id, out);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return found;
}

const chat_person *chat_pick_live(const chat_person *people, int n, const char *user, const char **why)
{
    const chat_person *found = NULL;
    int live = 0;
    for (int i = 0; i < n; i++)
        if (people[i].streaming && (!user || strcmp(people[i].id, user) == 0))
            found = people + i, live++;
    if (live == 1)
        return found;
    *why = user ? "This person isn't live." : live ? "Choose whose stream to watch." : "Nobody in the call is live.";
    return NULL;
}

int chat_call_people(const char *channel_id, char *name, size_t name_cap, char server[64],
                     chat_person *out, int max, chat_person *self)
{
    int n = 0;
    name[0] = server[0] = 0;
    memset(self, 0, sizeof *self);
    pthread_mutex_lock(&lock);
    if (!tree || !channel_id) {
        pthread_mutex_unlock(&lock);
        return 0;
    }
    cJSON *user = cJSON_GetObjectItem(tree, "me");
    const char *me = str(user, "id");
    if (me) { // READY can precede our own voice state.
        snprintf(self->id, sizeof self->id, "%s", me);
        plain_letters(display_name(me), self->name, sizeof self->name);
        snprintf(self->avatar, sizeof self->avatar, "%s", str(user, "avatar") ? str(user, "avatar") : "");
    }
    cJSON *g, *c;
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, "rooms"))
            if (str(c, "id") && strcmp(str(c, "id"), channel_id) == 0) {
                room_name(name, name_cap, room_title(c, ""), name_cap - 1);
                room_name(server, 64, room_title(g, ""), 63);
            }
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
    {
        if (!str(c, "id") || strcmp(str(c, "id"), channel_id) != 0)
            continue;
        cJSON *r, *all = cJSON_GetObjectItem(c, "recipient_ids");
        if (*room_title(c, ""))
            room_name(name, name_cap, room_title(c, ""), name_cap - 1);
        else // a friend, or a group without a title: everybody in it, as in Rooms
            cJSON_ArrayForEach(r, all)
                if (cJSON_IsString(r) && (!me || strcmp(r->valuestring, me)))
                    room_name(name, name_cap, display_name(r->valuestring), cJSON_GetArraySize(all) > 1 ? 30 : name_cap - 1);
        if (!name[0])
            room_name(name, name_cap, display_name(NULL), name_cap - 1);
    }
    n = seated(channel_id, me, out, max);
    pthread_mutex_unlock(&lock);
    return n;
}

static int listed(cJSON *array, const char *id)
{
    cJSON *v;
    cJSON_ArrayForEach(v, array)
        if (cJSON_IsString(v) && strcmp(v->valuestring, id) == 0)
            return 1;
    return 0;
}

// Lock held. users gains everyone seen (authors, voice, presence) and would only grow: keep
// me, friends, DM recipients, people in voice and ringing calls. Messages carry their
// author themselves, so the app needs no others.
static void prune_users(void)
{
    cJSON *users = cJSON_GetObjectItem(tree, "users"), *dms = cJSON_GetObjectItem(tree, "dms");
    cJSON *voice = cJSON_GetObjectItem(tree, "voice"), *calls = cJSON_GetObjectItem(tree, "calls");
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    cJSON *u = users ? users->child : NULL;
    while (u) {
        cJSON *next = u->next, *x, *y;
        const char *id = u->string;
        int keep = !id || (me && strcmp(id, me) == 0) || listed(cJSON_GetObjectItem(tree, "friends"), id);
        cJSON_ArrayForEach(x, dms)
            keep = keep || listed(cJSON_GetObjectItem(x, "recipient_ids"), id);
        cJSON_ArrayForEach(x, voice)
            cJSON_ArrayForEach(y, x)
                keep = keep || (str(y, "user_id") && strcmp(str(y, "user_id"), id) == 0);
        cJSON_ArrayForEach(x, calls)
            keep = keep || listed(cJSON_GetObjectItem(x, "ringing"), id);
        if (!keep)
            cJSON_Delete(cJSON_DetachItemViaPointer(users, u));
        u = next;
    }
}

long chat_tree_version(void)
{
    pthread_mutex_lock(&lock);
    long v = tree ? tree_version : -1;
    pthread_mutex_unlock(&lock);
    return v;
}

char *chat_tree_json(void)
{
    pthread_mutex_lock(&lock);
    char *s = NULL;
    if (tree) {
        if (time(NULL) - pruned >= 60) { // ponytail: a full scan, once a minute at most
            prune_users();
            pruned = time(NULL);
        }
        cJSON_DeleteItemFromObject(tree, "version");
        cJSON_AddNumberToObject(tree, "version", (double)tree_version);
        s = cJSON_PrintUnformatted(tree);
    }
    pthread_mutex_unlock(&lock);
    return s;
}

char *chat_events_json(long since, int wait_ms)
{
    pthread_mutex_lock(&lock);
    // Long poll: with nothing new, wait for the next event (or the time limit).
    // A cursor past the end (the core restarted) answers at once so the app resyncs.
    if (wait_ms > 0 && since == next_event) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += wait_ms / 1000;
        until.tv_nsec += (long)(wait_ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_sec++;
            until.tv_nsec -= 1000000000L;
        }
        while (since == next_event) {
#ifndef __PROSPERO__
            if (test_wait_hook) test_wait_hook();
#endif
            if (pthread_cond_timedwait(&event_ready, &lock, &until) != 0)
                break;
        }
    }
    long first = next_event > EVENT_RING ? next_event - EVENT_RING : 0;
    if (first < event_floor) first = event_floor;
    int gap = since < first; // the app missed events (suspended in a game): it reloads
    if (gap)
        since = first;
    size_t cap = 64;
    for (long i = since; i < next_event; i++)
        cap += strlen(events[i % EVENT_RING]) + 1;
    char *out = malloc(cap);
    if (out)
    {
        size_t n = (size_t)snprintf(out, cap, "{\"next\":%ld,%s\"events\":[", next_event, gap ? "\"gap\":true," : "");
        for (long i = since; i < next_event; i++)
            n += (size_t)snprintf(out + n, cap - n, "%s%s", i > since ? "," : "", events[i % EVENT_RING]);
        snprintf(out + n, cap - n, "]}");
    }
    pthread_mutex_unlock(&lock);
    return out;
}

char *chat_message_json(const char *channel_id, const char *content, const char *nonce, const char *sticker,
                        const char *reply_to)
{
    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "mobile_network_type", "unknown");
    cJSON_AddStringToObject(out, "content", content ? content : "");
    if (nonce)
        cJSON_AddStringToObject(out, "nonce", nonce);
    cJSON_AddFalseToObject(out, "tts");
    cJSON_AddNumberToObject(out, "flags", 0);
    if (sticker)
        cJSON_AddItemToArray(cJSON_AddArrayToObject(out, "sticker_ids"), cJSON_CreateString(sticker));
    if (reply_to) {
        cJSON *ref = cJSON_AddObjectToObject(out, "message_reference");
        cJSON_AddStringToObject(ref, "channel_id", channel_id);
        cJSON_AddStringToObject(ref, "message_id", reply_to);
    }
    char *json = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    return json;
}

int chat_place_of(const char *channel_id, chat_place *out)
{
    memset(out, 0, sizeof *out);
    int found = 0;
    pthread_mutex_lock(&lock);
    if (tree && channel_id) {
        cJSON *g, *c;
        cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
            for (int pass = 0; pass < 2 && !found; pass++)
                cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, pass ? "rooms" : "channels"))
                    if (str(c, "id") && strcmp(str(c, "id"), channel_id) == 0 && !found) {
                        snprintf(out->server, sizeof out->server, "%s", str(g, "name") ? str(g, "name") : "");
                        snprintf(out->name, sizeof out->name, "%s", str(c, "name") ? str(c, "name") : "");
                        out->voice = pass;
                        found = 1;
                    }
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
            if (!found && str(c, "id") && strcmp(str(c, "id"), channel_id) == 0) {
                cJSON *ids = cJSON_GetObjectItem(c, "recipient_ids");
                const char *first = cJSON_GetStringValue(cJSON_GetArrayItem(ids, 0));
                plain_letters(str(c, "name") && *str(c, "name") ? str(c, "name") : display_name(first), out->name, sizeof out->name);
                out->dm = 1;
                if (cJSON_GetArraySize(ids) == 1 && first) {
                    cJSON *u = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), first);
                    snprintf(out->user, sizeof out->user, "%s", first);
                    snprintf(out->avatar, sizeof out->avatar, "%s", str(u, "avatar") ? str(u, "avatar") : "");
                }
                found = 1;
            }
    }
    pthread_mutex_unlock(&lock);
    return found;
}

// R20-17: tree already filters invisible channels. Page without serializing the tree.
static int target_text(cJSON *c)
{
    const int type = (int)json_int(c, "type", 0);
    return type == 0 || type == 5;
}
static int target_channel_id(cJSON *c)
{
    const char *id = str(c, "id");
    return id && *id && strlen(id) < sizeof(((chat_target *)0)->chan) &&
           strspn(id, "0123456789") == strlen(id);
}
static int id_newer(const char *x, const char *y)
{
    if (!x) x = "";
    if (!y) y = "";
    return strlen(x) != strlen(y) ? strlen(x) > strlen(y) : strcmp(x, y) > 0;
}
static int target_newer(cJSON *a, cJSON *b)
{
    return id_newer(str(a, "last_message_id"), str(b, "last_message_id"));
}
int chat_target_page(const char *context, const char *fallback, int offset,
                     chat_target *out, int cap, int *total)
{
    *total = 0;
    if (offset < 0 || cap <= 0) return 0;
    pthread_mutex_lock(&lock);
    cJSON *guild = NULL, *g, *c;
    const char *contexts[2] = {context, fallback};
    for (int i = 0; i < 2 && !guild; i++)
        cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
            for (int pass = 0; pass < 2; pass++)
                cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, pass ? "rooms" : "channels"))
                    if (contexts[i] && str(c, "id") && !strcmp(str(c, "id"), contexts[i])) guild = g;
    // Only eight recent entries retained; no heap allocation or unbounded output.
    cJSON *recent[8] = {0}, *owners[8] = {0};
    int nr = 0;
    for (int pass = 0; pass < 2; pass++) {
        cJSON *lists = pass ? cJSON_GetObjectItem(tree, "guilds") : NULL;
        g = pass ? (lists ? lists->child : NULL) : NULL;
        do {
            cJSON_ArrayForEach(c, cJSON_GetObjectItem(pass ? g : tree, pass ? "channels" : "dms")) {
                if (!target_channel_id(c) || (pass && (g == guild || !target_text(c) ||
                    !cJSON_IsTrue(cJSON_GetObjectItem(c, "can_send"))))) continue;
                if (pass && !str(c, "last_message_id")) continue;
                int at = 0;
                while (at < nr && !target_newer(c, recent[at])) at++;
                if (at >= 8) continue;
                if (nr < 8) nr++;
                for (int j = nr - 1; j > at; j--) { recent[j] = recent[j-1]; owners[j] = owners[j-1]; }
                recent[at] = c; owners[at] = pass ? g : NULL;
            }
            if (g) g = g->next;
        } while (pass && g);
    }
    int n = 0, index = 0;
    // Walk server channels, then the bounded recent list; copy only requested page.
    for (int pass = 0; pass < 2; pass++) {
        int r = 0;
        c = pass ? (nr ? recent[0] : NULL) : cJSON_GetObjectItem(guild, "channels");
        if (!pass) c = c ? c->child : NULL;
        while (c) {
            cJSON *owner = pass ? owners[r] : guild;
            if (target_channel_id(c) && (pass || target_text(c))) {
                if (index >= offset && n < cap) {
                    chat_target *t = out + n++;
                    snprintf(t->chan, sizeof t->chan, "%s", str(c, "id") ? str(c, "id") : "");
                    const char *name = str(c, "name");
                    if (!owner && (!name || !*name))
                        name = display_name(cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(c, "recipient_ids"), 0)));
                    snprintf(t->title, sizeof t->title, "%s%s", owner ? "#" : "", name ? name : "Chat");
                    t->readonly = owner && !cJSON_IsTrue(cJSON_GetObjectItem(c, "can_send"));
                    snprintf(t->sub, sizeof t->sub, "%s%s", t->readonly ? "Read only - " : "", owner ? (str(owner, "name") ? str(owner, "name") : "Server") : "Direct message");
                }
                index++;
            }
            c = pass ? (++r < nr ? recent[r] : NULL) : c->next;
        }
    }
    *total = index;
    pthread_mutex_unlock(&lock);
    return n;
}

// Unread as the app counts it (client.cpp read_of): something newer than the last one read.
static int unread_chat(cJSON *c, int *mentions)
{
    cJSON *r = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "reads"), str(c, "id") ? str(c, "id") : "");
    *mentions = r ? (int)json_int(r, "mentions", 0) : 0;
    return r && str(c, "last_message_id") && id_newer(str(c, "last_message_id"), str(r, "last_read"));
}

// A name for the Control Center menu, whose font has no styled letters either.
static void add_plain(cJSON *o, const char *key, const char *name)
{
    char plain[512]; // a channel's 100 characters of up to 4 bytes
    plain_letters(name ? name : "", plain, sizeof plain);
    cJSON_AddStringToObject(o, key, plain);
}

static cJSON *menu_row(const char *id, const char *name, const char *kind, const char *art, const char *icon)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", id ? id : "");
    add_plain(o, "name", name);
    cJSON_AddStringToObject(o, "kind", kind);
    cJSON_AddStringToObject(o, "art", art ? art : "");
    cJSON_AddStringToObject(o, "icon", icon ? icon : "");
    return o;
}

static void menu_unread(cJSON *o, int unread, int mentions)
{
    cJSON_AddBoolToObject(o, "unread", unread);
    cJSON_AddNumberToObject(o, "mentions", mentions);
}

// A server's channel, or a direct chat (guild NULL).
static cJSON *menu_chat(cJSON *guild, cJSON *c)
{
    char name[128] = "";
    const char *title = str(c, "name");
    cJSON *ids = cJSON_GetObjectItem(c, "recipient_ids"), *id, *o;
    const char *friend = cJSON_GetStringValue(cJSON_GetArrayItem(ids, 0));
    const int group = json_int(c, "type", 0) == 3;
    if (!guild && (!title || !*title)) {
        cJSON_ArrayForEach(id, ids)
            if (cJSON_GetStringValue(id)) room_name(name, sizeof name, display_name(cJSON_GetStringValue(id)), 24);
        title = *name ? name : "Direct message";
    }
    if (guild)
        o = menu_row(str(c, "id"), title, "icons", str(guild, "id"), str(guild, "icon"));
    else if (group)
        o = menu_row(str(c, "id"), title, "channel-icons", str(c, "id"), str(c, "icon"));
    else
        o = menu_row(str(c, "id"), title, "avatars", friend,
                     str(cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), friend ? friend : ""), "avatar"));
    cJSON_AddStringToObject(o, "guild", guild && str(guild, "id") ? str(guild, "id") : "");
    add_plain(o, "server", guild ? room_title(guild, "Server") : group ? "Group" : "");
    cJSON_AddStringToObject(o, "user", !guild && !group && friend ? friend : "");
    cJSON_AddBoolToObject(o, "can_send", !guild || cJSON_IsTrue(cJSON_GetObjectItem(c, "can_send")));
    int mentions;
    const int unread = unread_chat(c, &mentions);
    menu_unread(o, unread, mentions);
    return o;
}

typedef struct { cJSON *guild, *c; int waiting; } menu_ref;
static int menu_ref_order(const void *a, const void *b)
{
    const menu_ref *x = a, *y = b;
    if (x->waiting != y->waiting) return y->waiting - x->waiting;
    return target_newer(x->c, y->c) ? -1 : target_newer(y->c, x->c) ? 1 : 0;
}

// Direct chats, and server channels that mention you. Returns how many messages wait for you:
// the sum of the red numbers, and one for an unread chat without a number; muted direct chats are left out.
#define MENU_RECENT 8 // and every unread one
static int menu_recent(cJSON *out)
{
    size_t cap = (size_t)cJSON_GetArraySize(cJSON_GetObjectItem(tree, "dms")), n = 0;
    cJSON *g, *c;
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds")) cap += (size_t)cJSON_GetArraySize(cJSON_GetObjectItem(g, "channels"));
    menu_ref *all = malloc((cap ? cap : 1) * sizeof *all);
    if (!all) return 0;
    int waiting = 0, mentions;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
        if (target_channel_id(c) && str(c, "last_message_id")) {
            all[n] = (menu_ref){NULL, c, unread_chat(c, &mentions)};
            if (all[n++].waiting && !muted_now(override_of(cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "notify"), "@me"), str(c, "id")))) waiting += mentions > 0 ? mentions : 1;
        }
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, "channels"))
            if (target_channel_id(c) && target_text(c) && (unread_chat(c, &mentions), mentions > 0)) {
                all[n++] = (menu_ref){g, c, 1};
                waiting += mentions;
            }
    qsort(all, n, sizeof *all, menu_ref_order);
    for (size_t i = 0; out && i < n && (i < MENU_RECENT || all[i].waiting); i++)
        cJSON_AddItemToArray(out, menu_chat(all[i].guild, all[i].c));
    free(all);
    return waiting;
}

int chat_menu_waiting(void)
{
    pthread_mutex_lock(&lock);
    const int n = tree ? menu_recent(NULL) : 0;
    pthread_mutex_unlock(&lock);
    return n;
}

static int name_order(const void *a, const void *b) // rows: "rank", the higher first, then by name
{
    cJSON *x = *(cJSON *const *)a, *y = *(cJSON *const *)b;
    const int64_t rx = json_int(x, "rank", 0), ry = json_int(y, "rank", 0);
    if (rx != ry) return rx > ry ? -1 : 1;
    const int cmp = room_compare(str(x, "name"), str(y, "name"));
    return cmp ? cmp : strcmp(str(x, "id"), str(y, "id"));
}

static cJSON *sorted(cJSON *list, int (*order)(const void *, const void *))
{
    const int n = cJSON_GetArraySize(list);
    cJSON **all = malloc((size_t)(n ? n : 1) * sizeof *all), *out = cJSON_CreateArray();
    if (!all) {
        cJSON_Delete(out);
        return list;
    }
    for (int i = 0; i < n; i++) all[i] = cJSON_DetachItemFromArray(list, 0);
    qsort(all, (size_t)n, sizeof *all, order);
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(out, all[i]);
    free(all);
    cJSON_Delete(list);
    return out;
}

cJSON *chat_menu_chats(void)
{
    pthread_mutex_lock(&lock);
    if (!tree) {
        pthread_mutex_unlock(&lock);
        return NULL;
    }
    cJSON *o = cJSON_CreateObject(), *list = cJSON_CreateArray(), *x, *c;
    menu_recent(cJSON_AddArrayToObject(o, "recent"));
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(tree, "friends"))
    {
        const char *id = cJSON_GetStringValue(x), *dm = "";
        if (!id) continue;
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(tree, "dms"))
            if (json_int(c, "type", 0) == 1 && str(c, "id") &&
                has_id(cJSON_GetObjectItem(c, "recipient_ids"), id)) dm = str(c, "id");
        cJSON *p = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "presence"), id);
        const char *status = str(p, "status"), *game = str(p, "activity");
        const int online = status && strcmp(status, "offline") != 0 && strcmp(status, "invisible") != 0;
        cJSON *f = menu_row(id, display_name(id), "avatars", id,
                            str(cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), id), "avatar"));
        cJSON_AddStringToObject(f, "chat", dm); // "" until the first message
        cJSON_AddStringToObject(f, "status", online ? status : "offline");
        add_plain(f, "game", online ? game : NULL);
        cJSON_AddNumberToObject(f, "rank", online);
        cJSON_AddItemToArray(list, f);
    }
    cJSON_AddItemToObject(o, "friends", sorted(list, name_order));
    list = cJSON_CreateArray();
    const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(tree, "guilds"))
    {
        cJSON *notify = cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "notify"), str(x, "id") ? str(x, "id") : "");
        int channels = 0, unread = 0, mentions = 0;
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(x, "channels"))
        {
            int m;
            if (!target_channel_id(c) || !target_text(c)) continue;
            channels++;
            const int fresh = unread_chat(c, &m);
            mentions += m;
            // Muted channels do not light up their server, as in Discord.
            unread |= fresh && !muted_now(override_of(notify, str(c, "id"))) && !muted_now(override_of(notify, str(c, "parent_id")));
        }
        if (!channels) continue;
        cJSON *s = menu_row(str(x, "id"), room_title(x, "Server"), "icons", str(x, "id"), str(x, "icon"));
        cJSON_AddNumberToObject(s, "channels", channels);
        cJSON_AddNumberToObject(s, "rank", me && str(x, "owner_id") && strcmp(me, str(x, "owner_id")) == 0);
        menu_unread(s, unread && !muted_now(notify), mentions);
        cJSON_AddItemToArray(list, s);
    }
    cJSON_AddItemToObject(o, "servers", sorted(list, name_order));
    pthread_mutex_unlock(&lock);
    return o;
}

static int channel_order(const void *a, const void *b) // category, then place in it
{
    cJSON *x = *(cJSON *const *)a, *y = *(cJSON *const *)b;
    const char *const keys[] = {"group", "place"};
    for (int i = 0; i < 2; i++) {
        const int64_t p = json_int(x, keys[i], 0), q = json_int(y, keys[i], 0);
        if (p != q) return p < q ? -1 : 1;
    }
    return id_newer(str(x, "id"), str(y, "id")) - id_newer(str(y, "id"), str(x, "id")); // Discord's tie break: the older first
}

cJSON *chat_menu_channels(const char *guild_id)
{
    cJSON *list = cJSON_CreateArray(), *c, *k;
    pthread_mutex_lock(&lock);
    cJSON *guild = tree ? guild_of(guild_id) : NULL, *all = cJSON_GetObjectItem(guild, "channels");
    cJSON_ArrayForEach(c, all)
    {
        if (!target_channel_id(c) || !target_text(c)) continue;
        cJSON *o = menu_chat(guild, c), *category = NULL;
        cJSON_ArrayForEach(k, all)
            if (json_int(k, "type", 0) == 4 && str(k, "id") && str(c, "parent_id") && !strcmp(str(k, "id"), str(c, "parent_id")))
                category = k;
        add_plain(o, "category", str(category, "name"));
        cJSON_AddNumberToObject(o, "group", category ? (double)json_int(category, "position", 0) : -1);
        cJSON_AddNumberToObject(o, "place", (double)json_int(c, "position", 0));
        cJSON_AddItemToArray(list, o);
    }
    pthread_mutex_unlock(&lock);
    return sorted(list, channel_order);
}

int chat_newest(const char *channel_id, char *out, size_t cap)
{
    int mentions, unread = 0;
    out[0] = 0;
    pthread_mutex_lock(&lock);
    if (strcmp(edits_chan, channel_id) != 0) {
        snprintf(edits_chan, sizeof edits_chan, "%s", channel_id);
        edits++; // what changed while another one was watched is not known
    }
    cJSON *c = tree ? find_channel(channel_id) : NULL;
    if (c) {
        snprintf(out, cap, "%s", str(c, "last_message_id") ? str(c, "last_message_id") : "");
        unread = unread_chat(c, &mentions) || mentions > 0;
    }
    pthread_mutex_unlock(&lock);
    return unread;
}

// Without chat_newest's watch: the app loads many channels ahead.
void chat_last_id(const char *channel_id, char *out, size_t cap)
{
    pthread_mutex_lock(&lock);
    const char *last = tree ? str(find_channel(channel_id), "last_message_id") : NULL;
    snprintf(out, cap, "%s", last ? last : "");
    pthread_mutex_unlock(&lock);
}

const char *chat_later_id(const char *a, const char *b) { return id_newer(a, b) ? a : b ? b : ""; }

int chat_read_upto(const char *channel_id, const char *message_id, char *out, size_t cap, int *flags)
{
    pthread_mutex_lock(&lock);
    cJSON *g;
    int ours = 0; // 1: a server's channel; none for a direct chat
    cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
        if (by_id(cJSON_GetObjectItem(g, "channels"), channel_id) || by_id(cJSON_GetObjectItem(g, "rooms"), channel_id))
            ours = 1;
    cJSON *r = tree ? cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "reads"), channel_id) : NULL;
    const char *read = r ? str(r, "last_read") : NULL;
    const int newer = !r || id_newer(message_id, read);
    snprintf(out, cap, "%s", newer ? message_id : read);
    const int unread = newer || json_int(r, "mentions", 0) > 0;
    const int kept = (int)json_int(r, "flags", 0); // other bits stay as they are
    *flags = (kept | ours) != kept ? kept | ours : -1;
    pthread_mutex_unlock(&lock);
    return unread;
}

// "2026-11-06T18:14:03.123000+00:00" as seconds since the epoch; 0 when it is not one.
static time_t iso_time(const char *s)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return timegm(&tm); // Discord's timestamps are UTC (an offset of +00:00)
}

int chat_msg_read(cJSON *m, chat_msg *out)
{
    memset(out, 0, sizeof *out);
    const char *id = str(m, "id"), *channel = str(m, "channel_id"), *at = str(m, "timestamp");
    cJSON *author = cJSON_GetObjectItem(m, "author");
    const int type = (int)json_int(m, "type", 0);
    if (!id || !channel || !str(author, "id") || (type != 0 && type != 19) || strlen(id) >= sizeof out->id ||
        strlen(channel) >= sizeof out->channel || strlen(str(author, "id")) >= sizeof out->author)
        return 0;
    snprintf(out->id, sizeof out->id, "%s", id);
    snprintf(out->channel, sizeof out->channel, "%s", channel);
    snprintf(out->author, sizeof out->author, "%s", str(author, "id"));
    const char *name = str(cJSON_GetObjectItem(m, "member"), "nick");
    if (!name)
        name = str(author, "global_name") ? str(author, "global_name") : str(author, "username");
    plain_letters(name ? name : "Someone", out->name, sizeof out->name);
    snprintf(out->avatar, sizeof out->avatar, "%s", str(author, "avatar") ? str(author, "avatar") : "");
    out->at = iso_time(at);
    pthread_mutex_lock(&lock);
    if (tree) {
        const char *guild = str(m, "guild_id");
        char own[24] = "";
        if (!guild) { // REST messages carry no server: the channel's tells
            cJSON *g, *c;
            cJSON_ArrayForEach(g, cJSON_GetObjectItem(tree, "guilds"))
                for (int pass = 0; pass < 2; pass++) // text channels, then voice rooms (their own text chat)
                    cJSON_ArrayForEach(c, cJSON_GetObjectItem(g, pass ? "rooms" : "channels"))
                        if (str(c, "id") && strcmp(str(c, "id"), channel) == 0 && str(g, "id"))
                            snprintf(own, sizeof own, "%s", str(g, "id"));
            guild = own[0] ? own : NULL;
            if (guild) // the checks below (roles, suppressed mentions) read it from the message
                cJSON_AddStringToObject(m, "guild_id", guild);
        }
        const char *me = str(cJSON_GetObjectItem(tree, "me"), "id");
        out->mine = me && strcmp(me, str(author, "id")) != 0 && mentions_me(m, me);
        // Our own mention is the "@you" chip, not part of the text.
        char *content = strdup(str(m, "content") ? str(m, "content") : "");
        char tag[40];
        for (int form = 0; content && out->mine && form < 2; form++) {
            snprintf(tag, sizeof tag, form ? "<@!%s>" : "<@%s>", me);
            for (char *at; (at = strstr(content, tag));) {
                const size_t cut = strlen(tag) + (at[strlen(tag)] == ' '); // and the space after it
                memmove(at, at + cut, strlen(at + cut) + 1);
            }
        }
        plain_text(content, guild_of(guild), cJSON_GetObjectItem(m, "mentions"), out->text, sizeof out->text);
        free(content);
    } else
        snprintf(out->text, sizeof out->text, "%s", str(m, "content") ? str(m, "content") : "");
    pthread_mutex_unlock(&lock);
    plain_letters(out->text, out->text, sizeof out->text);
    if (!out->text[0])
        snprintf(out->text, sizeof out->text, "%s",
                 cJSON_GetArraySize(cJSON_GetObjectItem(m, "sticker_items")) > 0 ? "Sticker"
                 : cJSON_GetArraySize(cJSON_GetObjectItem(m, "attachments")) > 0 ? "Attachment"
                 : cJSON_GetArraySize(cJSON_GetObjectItem(m, "embeds")) > 0 ? "Embed"
                 : out->mine ? "Mention" : "Message");
    return 1;
}
