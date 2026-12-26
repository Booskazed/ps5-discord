// SPDX-License-Identifier: AGPL-3.0-or-later
// Local playback overrides for the current console user, keyed by Discord user id.
#pragma once
#include <stdint.h>

#include <cJSON.h>

typedef struct {
    int volume, muted;
} voice_person;

void voice_people_load(const char *data_dir, int32_t user); // called by prefs_load
voice_person voice_people_get(const char *id); // defaults to 100, 0
// Supply volume (0..200), muted (0/1), or both. -1 keeps the current field.
// 0 writes the saved values to result if non-NULL. -1 invalid, -2 storage, -3 full.
int voice_people_set(const char *id, int volume, int muted, voice_person *result);
cJSON *voice_people_json(void); // non-default overrides only
