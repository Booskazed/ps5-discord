// SPDX-License-Identifier: AGPL-3.0-or-later
// The overlay's art in a theme's colours. ShellUI shows PNG files, so the core paints them:
// a twin in assets/overlay/ink holds, for each pixel, two inks (red and green), how much of
// the second (blue) and the alpha. overlay/tools/overlay_art.py draws them, and reads the
// inks' order from here.
#pragma once

#include <stddef.h>
#include <stdio.h>

// Saved in the art: add at the end, then draw the art again.
enum {
    OVERLAY_INK_OV_DOCK,
    OVERLAY_INK_OV_CARD,
    OVERLAY_INK_OV_TILE,
    OVERLAY_INK_ACCENT,
    OVERLAY_INK_OV_GLANCE_RING,
    OVERLAY_INK_OV_LEAVE,
    OVERLAY_INK_OV_GLANCE,
    OVERLAY_INK_OV_STRONG,
    OVERLAY_INK_OV_ON_ACCENT,
    OVERLAY_INK_OV_TEXT,
    OVERLAY_INK_OV_TABS,
    OVERLAY_INK_OV_FIELD,
    OVERLAY_INK_OV_OUTLINE,
    OVERLAY_INK_OV_CHIP,
    OVERLAY_INK_OV_MENTION,
    OVERLAY_INK_OV_KEY,
    OVERLAY_INK_OV_FKEY,
    OVERLAY_INK_OV_HINT,
    OVERLAY_INK_GLYPH,
    OVERLAY_INK_FIXED_WHITE,
    OVERLAY_INK_FIXED_CROSS,
    OVERLAY_INK_FIXED_CIRCLE,
    OVERLAY_INK_FIXED_TRIANGLE,
    OVERLAY_INK_FIXED_SQUARE,
    OVERLAY_INKS
};

// ink: a twin's PNG. Writes the piece in theme's colours to out. 0 on success.
int overlay_paint(const unsigned char *ink, size_t n, int theme, FILE *out);
