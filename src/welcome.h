// SPDX-License-Identifier: AGPL-3.0-or-later
// Who is new and who comes from an older version, for each console user: a small file of its own
// (DATA_DIR/welcome-<user>), not a setting, because an older core drops settings it does not know.
#pragma once
#include <stdint.h>

// The newest set of "What's new" pages. Raise it when an update has something to show.
#define WELCOME_PAGES 1

// known: this user had settings or a sign-in before now. version: this core's.
void welcome_load(const char *data_dir, int32_t user, int known, const char *version);
// "new", "upgrade" or "" (seen) for *user; NULL between two users (*user is -1). check: the system
// check is still to be shown for this version.
const char *welcome_state(int32_t *user, int *check);
// The app finished them, for that user. 0 when saved.
int welcome_seen(int32_t user, int pages, int check);
// Before the person's own choice of the overlay menu is saved: a first setting that is still waiting to be
// saved must not replace it later. 0 when that is certain. user: whose choice, -1 for whoever is there.
int welcome_menu_chosen(int32_t user);
