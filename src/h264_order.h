// SPDX-License-Identifier: AGPL-3.0-or-later
// A decoder that is not told that pictures come in order keeps back as many as the size allows (six pictures
// of a phone's camera, 0.2 s). Calls never send pictures out of order, so the parameter set may say so.
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define H264_ORDER_MORE 64 // the picture may grow by this much
// One whole picture (Annex B). Writes it with "no reordering" in its sequence parameter sets and returns the new length; 0 when there
// is nothing to change: no parameter set, one that says so already or cannot be read, no room.
// *mixed starts at 0 for each stream and becomes 1 for good with the first B slice: this sender does reorder, nothing is changed any more.
size_t h264_in_order(const uint8_t *au, size_t n, uint8_t *out, size_t cap, int *mixed);
// Width and height in a sequence parameter set (one NAL unit without its start code); 0 when it cannot be read.
int h264_shown_size(const uint8_t *nal, size_t n, uint32_t size[2]);
#ifdef __cplusplus
}
#endif
