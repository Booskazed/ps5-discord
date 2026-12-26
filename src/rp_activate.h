// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stdint.h>

typedef enum {
    RP_ACT_OK, RP_ACT_ALREADY, RP_ACT_NO_USER, RP_ACT_AMBIGUOUS,
    RP_ACT_BUSY, RP_ACT_NOT_READY, RP_ACT_RESTORED, RP_ACT_NOT_RESTORED
} rp_activate_result;

rp_activate_result rp_activate_dummy(void);
rp_activate_result rp_enable_remote_play(void);
int rp_activate_restart_needed(void);
int rp_activate_remote_play_on(void); // 1 on, 0 off, -1 unknown

#ifndef __PROSPERO__
// Host only. No registry or persistence until the test supplies them.
void rp_activate_test_init(int (*access_reg)(long, void *, int, int), const char *marker_path,
                           int (*get)(int32_t, void *), int (*set)(int32_t, int32_t));
#endif
