// SPDX-License-Identifier: AGPL-3.0-or-later
// Encoder health: caller owns locking, clock, capture and persistence ordering.
#pragma once
#include <stdint.h>

enum encoder_state { ENCODER_NONE, ENCODER_WORKS, ENCODER_FAILED };
enum encoder_result { ENCODER_OK, ENCODER_REFUSED, ENCODER_STUCK, ENCODER_UNKNOWN };
typedef struct {
    uint32_t firmware;
    uint64_t key;
    enum encoder_state state;
    unsigned refusals, manual, stuck_current, refused_current;
    uint64_t last_refusal;
} encoder_check;

void encoder_check_init(encoder_check *s, uint32_t firmware, uint64_t key);
// Invalidate layout-dependent evidence; retain firmware-valid success and live-run jam safety.
int encoder_check_refresh(encoder_check *s, uint64_t key);
// Each codec has its own built-in candidates and first matching download.
typedef struct { uint64_t h264, h265; } encoder_keys;
encoder_keys encoder_check_keys(uint32_t firmware, const char *layouts_path);
// A usable Remote Play pairing settles a pending refusal unless we have seen a picture.
int encoder_check_paired(encoder_check *s);
// Missing/corrupt files leave fresh state. No capture calls or threads in this module.
int encoder_check_load(encoder_check *s, const char *path);
int encoder_check_save(const encoder_check *s, const char *path);
const char *encoder_check_status(const encoder_check *s);
int encoder_check_again(encoder_check *s);
void encoder_check_result(encoder_check *s, enum encoder_result result, uint64_t now);
