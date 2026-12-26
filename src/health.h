// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Start a fresh detached run unless one is already running.
void health_start(void);
// Snapshot as malloc-owned JSON; starts the first run lazily. Caller frees.
char *health_json(const char *voice_error);
