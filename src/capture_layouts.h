// SPDX-License-Identifier: AGPL-3.0-or-later
// The app ships capture/layouts.json; a newer one comes from GitHub in the background and wins.
// Validates every firmware profile and writes CAP_LAYOUTS_BIN_FILE atomically for dcord-capture.elf to consume.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "capture_layout_def.h"

#define CAP_LAYOUTS_DEFAULT_URL "https://raw.githubusercontent.com/abhi245y/dcord/main/capture/layouts.json"

#define CAP_LAYOUTS_ASSET "capture-layouts.json" // in the app's assets

typedef int (*capture_layouts_fetcher)(const char *url, char **out_body, size_t *out_len);

void capture_layouts_init(const char *bin_path);
void capture_layouts_refresh_async(void);
int capture_layouts_sync_now(void);
int capture_layouts_has_hevc(uint32_t fw);

int capture_layouts_parse_json(const char *json, size_t len,
                               cap_layout_profile *out, uint32_t max_profiles,
                               uint32_t *out_count);
int capture_layouts_write_bin(const char *path,
                              const cap_layout_profile *profiles, uint32_t count);

void capture_layouts_set_test_hooks(const char *bin_path, const char *url,
                                    capture_layouts_fetcher fetcher);
