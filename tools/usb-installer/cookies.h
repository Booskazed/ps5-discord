// SPDX-License-Identifier: AGPL-3.0-or-later
// Signs the PS5 browser out of Discord, so Try browser login starts clean.
#pragma once

#include <stddef.h>

// dir: one user's /user/home/<id>/webkit/shell. Removes Discord's cookies and its saved
// page data; every other site keeps its own. Returns the rows removed (0 when there was
// nothing), or -1 when a database exists but could not be changed; why then names the file and
// SQLite's reason, never stored values.
int cookies_clear_discord(const char *dir, char *why, size_t cap);
