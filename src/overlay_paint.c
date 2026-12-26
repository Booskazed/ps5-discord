// SPDX-License-Identifier: AGPL-3.0-or-later
#include "overlay_paint.h"

#include <stdint.h>
#include <stdlib.h>

#include "png_circle.h"
#include "themes.h"

int overlay_paint(const unsigned char *ink, size_t n, int theme, FILE *out)
{
    const uint32_t *role = theme_by_id(theme)->role;
#define ROLE(name) [OVERLAY_INK_##name] = role[THEME_##name]
    const uint32_t color[OVERLAY_INKS] = {
        ROLE(OV_DOCK), ROLE(OV_CARD), ROLE(OV_TILE), ROLE(ACCENT), ROLE(OV_GLANCE_RING), ROLE(OV_LEAVE),
        ROLE(OV_GLANCE), ROLE(OV_STRONG), ROLE(OV_ON_ACCENT), ROLE(OV_TEXT), ROLE(OV_TABS), ROLE(OV_FIELD),
        ROLE(OV_OUTLINE), ROLE(OV_CHIP), ROLE(OV_MENTION), ROLE(OV_KEY), ROLE(OV_FKEY), ROLE(OV_HINT),
        ROLE(GLYPH),
        // The controller's own colours, and white marks that no theme changes.
        [OVERLAY_INK_FIXED_WHITE] = 0xffffff, [OVERLAY_INK_FIXED_CROSS] = 0x7aa0ff,
        [OVERLAY_INK_FIXED_CIRCLE] = 0xff5c6e, [OVERLAY_INK_FIXED_TRIANGLE] = 0x6ed2a0,
        [OVERLAY_INK_FIXED_SQUARE] = 0xec8cc8,
    };
#undef ROLE
    unsigned char *px = NULL;
    int w = 0, h = 0;
    if (png_decode(ink, n, &px, &w, &h) != 0)
        return -1;
    int ok = 1;
    for (size_t i = 0; ok && i < (size_t)w * (size_t)h; i++) {
        unsigned char *p = px + i * 4;
        if (p[0] >= OVERLAY_INKS || p[1] >= OVERLAY_INKS) {
            ok = 0; // art from another build
            break;
        }
        const uint32_t a = color[p[0]], b = color[p[1]], part = p[2];
        for (int c = 0; c < 3; c++) {
            const int shift = 16 - 8 * c;
            p[c] = (unsigned char)(((a >> shift & 255) * (255 - part) + (b >> shift & 255) * part + 127) / 255);
        }
    }
    ok = ok && png_write(px, w, h, out) == 0;
    free(px);
    return ok ? 0 : -1;
}
