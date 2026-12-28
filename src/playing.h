// The game in front on this console, for Discord's "Playing ..." (gateway.c sends it).
#pragma once
#include <stddef.h>

// Discord application whose image proxy shows game covers, and whose icon shows when a
// game has none. "" = name only, no pictures.
#define PLAYING_APP_ID "1565829739241807882" // the project's, on discord.com/developers (unverified: no bot)

// Running Big App's title, or "" for none, Dcord, system apps or a failed query.
// Returns 1 when that app is Dcord itself (open or suspended, not closed).
// No metadata lookup or shared cache; safe outside the gateway thread.
int playing_title(char title[16]);
// Does the running Big App have focus? 1 yes, 0 no, -1 if unknown.
int playing_game_focused(void);
// Parse the running app's kernel info. 0 for a game, 1 for Dcord (empty title),
// -1 for another app or no usable title. Focus status starts with the focused app ID.
int playing_app_info_title(const void *raw, size_t len, int app_id, char title[16]);
int playing_focus_status(int app_id, const int status[4]);
// The running game's title and name (empty name when metadata is missing), and the line under it
// ("" for none): the user's customDetails for that title, or what PS5SX2 is doing.
// For PS5SX2 games, title becomes "PS2:<serial>" and name becomes the PS2 game title.
// Never waits: a thread reads the user's file and asks the emulator, and its findings are there at
// a later call. Gateway thread only: it keeps the last title's name.
void playing_now(char title[16], char *name, size_t cap, char *detail, size_t dcap);
// The account stopped sharing or signed out: nothing found so far is shown again, and a lookup
// under way downloads no list. Any thread.
void playing_forget(void);
// The game's cover as a Discord asset ("mp:external/..."), or "" while it is looked up (a
// thread of its own: PS2 serial covers or the user's /data/dcord/homebrew_metadata.json first, else
// Discord's game catalog and prosperopatches.com or orbispatches.com in the order of the pref
// game_cover_source, else Sony's store page named by the console's param file, else the
// community's homebrew list, downloaded at most once a day and only for a title nobody knows; images go
// through Discord's proxy) or when there is none. Kept for the last 4 titles asked about;
// when the pref changes, the old cover stays until the new one is there.
// A lookup that failed for a passing reason is repeated a few times.
void playing_cover(const char *title, const char *token, char *out, size_t cap);
// The two replies, read (for the tests): the lookup's icon URL, Discord's asset path.
int playing_icon_url(const char *lookup_json, char *out, size_t cap);
int playing_asset(const char *assets_json, char *out, size_t cap);
// The game's square icon (first image with role MASTER, on Sony's image host) in a store
// concept page. 0 when found.
int playing_store_icon(const char *page, char *out, size_t cap);
// Streaming Discord catalog lookup. Zero-initialize with .name set (kept alive during
// feeding). Feed returns 0 once matched; URL returns 0 when found and it fits in out.
// Objects that cannot fit with a NUL in the 64 KiB buffer are skipped.
typedef struct {
    const char *name;
    char object[65536], id[32], hash[33];
    char bare[32]; // the first entry of that name without an icon
    size_t used, depth;
    int started, string, escape, collecting, oversized;
} playing_catalog;
int playing_catalog_feed(playing_catalog *c, const void *data, size_t len);
int playing_catalog_url(const playing_catalog *c, char *out, size_t cap);
// The reply of /applications/<bare>/rpc: takes the icon the list does not have. 0 when it did.
int playing_catalog_icon(playing_catalog *c, const char *app_json);
// Sony's concept id (the store's game page) from dir/<title>/param.json. 0 when found.
int playing_concept_id(const char *dir, const char *title, char out[16]);
// A title's name from the console's metadata folder: dir/<title>/param.json (PS5), else
// param.sfo (PS4). English when there is one, else the title's own language. 0 when found.
int playing_title_name(const char *dir, const char *title, char *name, size_t cap);
