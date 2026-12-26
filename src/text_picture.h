// SPDX-License-Identifier: AGPL-3.0-or-later
// The PS5's own font, which the overlay's labels use, has no letters for many scripts (Malayalam,
// Hindi, Hebrew, Georgian...): they show as empty boxes. The core draws such a line with the app's
// fonts into a picture, and the feed carries the picture's name instead of the text. C and C++.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// A field that starts with this byte is a picture's name: OVERLAY_DIR/tx/<16 hex digits>.png.
// A mention's whole text (the reader) is a row of them, one for each line.
// The feed blanks control characters in people's text, so nothing they write can start with it.
#define TEXT_PICTURE_MARK '\x1f'
// U+200E. Before a short " +3" at the end of a text, it also keeps that when the text is cut.
#define TEXT_PICTURE_LTR "\xe2\x80\x8e"
enum { TEXT_PICTURE_KEY = 17, TEXT_PICTURE_BYTES = 480 }; // 16 digits and a NUL; what fits a line, and more

// The labels that can be a picture: their box and font size in the overlay's pixels.
enum text_style { TEXT_CHAT_NAME, TEXT_CHAT, TEXT_CHAT_MINE, TEXT_MENTION_NAME, TEXT_MENTION, TEXT_READER,
                  TEXT_PERSON, TEXT_ROOM, TEXT_SERVER, TEXT_PEOPLE, TEXT_CARD, TEXT_CALL, TEXT_STYLES };
struct text_box {
    short w, h, size, bold;
};
static const struct text_box kTextBoxes[TEXT_STYLES] = {
    {240, 40, 25, 1}, {387, 44, 24, 0}, {315, 44, 24, 0}, {250, 56, 25, 1}, {471, 38, 24, 0}, {471, 40, 22, 0}, // the reader's lines are 30 apart: low letters reach into the next
    // The Call tab's people, a room, its server and who is in it, the speaker card, the call's title.
    {280, 52, 27, 1}, {409, 56, 25, 1}, {360, 30, 19, 0}, {400, 38, 22, 0}, {160, 36, 21, 1}, {355, 50, 32, 1},
};

// Scripts the console's font lacks, seen on one console (2026-12-24, by drawing a line of each).
// Of the Arabic script it has Arabic's own letters but not all of Urdu's and Persian's.
static inline int text_no_font(uint32_t c)
{
    return (c >= 0x530 && c <= 0x5ff) || (c >= 0x66e && c <= 0x6ff) || (c >= 0x700 && c <= 0xdff) ||
           (c >= 0xe80 && c <= 0x10ff) || (c >= 0x1200 && c <= 0x1cff) || (c >= 0x2c00 && c <= 0x2dff) ||
           (c >= 0xa000 && c <= 0xabff);
}

static inline uint64_t text_picture_hash(uint64_t hash, const char *text, size_t n)
{
    for (size_t i = 0; i < n && text[i]; i++)
        hash = (hash ^ (unsigned char)text[i]) * 1099511628211ull;
    return hash;
}

// The text's name for this style. 0: the console can draw it, no picture is needed.
static inline int text_picture_key(const char *text, int style, char key[TEXT_PICTURE_KEY])
{
    const uint64_t hash = text_picture_hash(14695981039346656037ull ^ (uint64_t)(style + 1), text,
                                            style == TEXT_READER ? (size_t)-1 : TEXT_PICTURE_BYTES);
    int needed = 0;
    for (size_t i = 0; text[i] && (i < TEXT_PICTURE_BYTES || style == TEXT_READER); i++) {
        const unsigned char c = (unsigned char)text[i];
        // Every such script is within the three-byte sequences.
        if (c >= 0xc0 && c < 0xe0 && text[i + 1])
            needed |= text_no_font((c & 0x1fu) << 6 | ((unsigned char)text[i + 1] & 0x3fu));
        else if (c >= 0xe0 && c < 0xf0 && text[i + 1] && text[i + 2])
            needed |= text_no_font((c & 0xfu) << 12 | ((unsigned char)text[i + 1] & 0x3fu) << 6 | ((unsigned char)text[i + 2] & 0x3fu));
    }
    snprintf(key, TEXT_PICTURE_KEY, "%016llx", (unsigned long long)hash);
    return needed;
}

#ifdef __cplusplus
extern "C" {
#endif
// Draws one line, cut to the box with an ellipsis, as an RGBA PNG at twice the box's size, in one
// colour (0xrrggbb). width: when given, the picture ends with the text, and this gets its width in
// the box's pixels. fonts: the app's fonts folder; the rest come from the console's. 0 on success.
int text_picture_draw(const char *text, const struct text_box *box, int rgb, const char *fonts, FILE *out, int *width);
// Breaks a whole text into lines of the box. Returns how many. More than cap: the last one goes on
// with what follows when cut is set, or -1. -1 also when one is too long.
int text_picture_wrap(const char *text, const struct text_box *box, const char *fonts, char (*lines)[TEXT_PICTURE_BYTES + 1],
                      int cap, int cut);
#ifdef __cplusplus
}
#endif
