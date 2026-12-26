// SPDX-License-Identifier: AGPL-3.0-or-later
// The user's settings that live on the console, one file per console user ("key value"
// a line), so they outlast the app and the core. Each key is a small integer in a range.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <cJSON.h>

typedef struct {
    const char *key;
    int value;
} pref_update;

// The console user's settings (DATA_DIR/prefs-<user>); before the first, the defaults.
void prefs_load(const char *data_dir, int32_t user);
int prefs_get_for(int32_t user, const char *key); // the default unless that user's settings are loaded
int prefs_found(void);  // that user had a settings file when they were loaded
int prefs_loaded(void); // 0 until a console user's settings were loaded: values are the defaults
int prefs_get(const char *key);                  // the default when never set
int prefs_set(const char *key, int value);       // 0 when known and in range; saved at once
int prefs_valid(const char *key, int value);
// Validate every entry before changing or saving any. Returns 0 on success,
// -1 on invalid key/range, -2 when preferences are not loaded or save failed, or when they are no
// longer those of user (-1: whoever they belong to).
int prefs_set_many(int32_t user, const pref_update *updates, size_t count);
cJSON *prefs_json(void);                         // every key and its value, and whose they are as "user" (-1: nobody's yet)

// RAM-only overlay preview. Any explicit overlay write/user load invalidates it.
uint64_t prefs_overlay_preview(void);
// route is NULL (cancel), "speaker" or "microphone" (commit if still owned).
int prefs_overlay_finish(uint64_t token, const char *route);

// Shared with voice_people. The reader takes ownership of fd; -1 when it could not read it all.
int prefs_read_lines(int fd, void (*parse)(const char *, void *), void *ctx);
int prefs_save_file(const char *path, const char *buf, size_t len);
