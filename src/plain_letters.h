// SPDX-License-Identifier: AGPL-3.0-or-later
// People write names in Unicode's styled letters (bold, script, small capitals, boxed...).
// No font here or on the console has them, so they are drawn as the plain letter. Only for
// drawing: ids, sent text and stored names keep what Discord gave. C and C++.
#pragma once

#include <stddef.h>
#include <stdint.h>

// The plain letter or digit of a styled one, or the code point itself. 0: a decoration to leave out.
static inline uint32_t plain_letter(uint32_t c)
{
    // The key around an emoji digit, which would be an empty square, and hieroglyphs (𓆩name𓆪).
    if (c == 0x20e3 || (c >= 0x13000 && c <= 0x1345f))
        return 0;
    if (c >= 0x1d400 && c <= 0x1d6a3) { // mathematical alphabets: A-Z then a-z, 13 times
        const uint32_t i = (c - 0x1d400) % 52;
        return i < 26 ? 'A' + i : 'a' + i - 26;
    }
    if (c == 0x1d6a4 || c == 0x1d6a5)
        return c == 0x1d6a4 ? 'i' : 'j';
    if (c >= 0x1d7ce && c <= 0x1d7ff)
        return '0' + (c - 0x1d7ce) % 10;
    if (c >= 0x1f130 && c <= 0x1f149) // boxed
        return 'A' + c - 0x1f130;
    if (c >= 0x1f150 && c <= 0x1f169) // white on a disc
        return 'A' + c - 0x1f150;
    if (c >= 0x1f170 && c <= 0x1f189 && c != 0x1f170 && c != 0x1f171 && c != 0x1f17e && c != 0x1f17f)
        return 'A' + c - 0x1f170; // white on a box; A, B, O and P are emoji
    // The script, black-letter and double-struck letters Unicode had before the alphabets
    // above, the small capitals, and raised and lowered letters and digits.
    static const struct { uint16_t from; char to; } odd[] = {
        {0x0262, 'G'}, {0x026a, 'I'}, {0x0274, 'N'}, {0x0280, 'R'}, {0x028f, 'Y'}, {0x0299, 'B'}, {0x029c, 'H'},
        {0x029f, 'L'}, {0x02b0, 'h'}, {0x02b2, 'j'}, {0x02b3, 'r'}, {0x02b7, 'w'}, {0x02b8, 'y'}, {0x02e1, 'l'},
        {0x02e2, 's'}, {0x02e3, 'x'}, {0x1d00, 'A'}, {0x1d04, 'C'}, {0x1d05, 'D'}, {0x1d07, 'E'}, {0x1d0a, 'J'},
        {0x1d0b, 'K'}, {0x1d0d, 'M'}, {0x1d0f, 'O'}, {0x1d18, 'P'}, {0x1d1b, 'T'}, {0x1d1c, 'U'}, {0x1d20, 'V'},
        {0x1d21, 'W'}, {0x1d22, 'Z'}, {0x1d2c, 'A'}, {0x1d2e, 'B'}, {0x1d30, 'D'}, {0x1d31, 'E'}, {0x1d33, 'G'},
        {0x1d34, 'H'}, {0x1d35, 'I'}, {0x1d36, 'J'}, {0x1d37, 'K'}, {0x1d38, 'L'}, {0x1d39, 'M'}, {0x1d3a, 'N'},
        {0x1d3c, 'O'}, {0x1d3e, 'P'}, {0x1d3f, 'R'}, {0x1d40, 'T'}, {0x1d41, 'U'}, {0x1d42, 'W'}, {0x1d43, 'a'},
        {0x1d47, 'b'}, {0x1d48, 'd'}, {0x1d49, 'e'}, {0x1d4d, 'g'}, {0x1d4f, 'k'}, {0x1d50, 'm'}, {0x1d52, 'o'},
        {0x1d56, 'p'}, {0x1d57, 't'}, {0x1d58, 'u'}, {0x1d5b, 'v'}, {0x1d62, 'i'}, {0x1d63, 'r'}, {0x1d64, 'u'},
        {0x1d65, 'v'}, {0x1d9c, 'c'}, {0x1da0, 'f'}, {0x1dbb, 'z'}, {0x2070, '0'}, {0x2071, 'i'}, {0x2074, '4'},
        {0x2075, '5'}, {0x2076, '6'}, {0x2077, '7'}, {0x2078, '8'}, {0x2079, '9'}, {0x207f, 'n'}, {0x2080, '0'},
        {0x2081, '1'}, {0x2082, '2'}, {0x2083, '3'}, {0x2084, '4'}, {0x2085, '5'}, {0x2086, '6'}, {0x2087, '7'},
        {0x2088, '8'}, {0x2089, '9'}, {0x2090, 'a'}, {0x2091, 'e'}, {0x2092, 'o'}, {0x2093, 'x'}, {0x2095, 'h'},
        {0x2096, 'k'}, {0x2097, 'l'}, {0x2098, 'm'}, {0x2099, 'n'}, {0x209a, 'p'}, {0x209b, 's'}, {0x209c, 't'},
        {0x2102, 'C'}, {0x210a, 'g'}, {0x210b, 'H'}, {0x210c, 'H'}, {0x210d, 'H'}, {0x210e, 'h'}, {0x2110, 'I'},
        {0x2111, 'I'}, {0x2112, 'L'}, {0x2113, 'l'}, {0x2115, 'N'}, {0x2119, 'P'}, {0x211a, 'Q'}, {0x211b, 'R'},
        {0x211c, 'R'}, {0x211d, 'R'}, {0x2124, 'Z'}, {0x2128, 'Z'}, {0x212c, 'B'}, {0x212d, 'C'}, {0x212f, 'e'},
        {0x2130, 'E'}, {0x2131, 'F'}, {0x2133, 'M'}, {0x2134, 'o'}, {0xa730, 'F'}, {0xa731, 'S'}, {0xa7af, 'Q'},
    };
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++)
        if (odd[i].from == c)
            return (uint32_t)odd[i].to;
    return c;
}

// Copies UTF-8 text with its styled letters made plain, cut between letters at cap. Never longer
// than the text, so out may be the text itself. Broken bytes are copied as they are. A text of
// nothing but decorations stays as it is: a name is never empty.
static inline void plain_letters(const char *in, char *out, size_t cap)
{
    const char *const text = in;
    size_t n = 0;
    while (*in) {
        const unsigned char *b = (const unsigned char *)in;
        const int len = b[0] >= 0xf8 ? 1 : b[0] >= 0xf0 ? 4 : b[0] >= 0xe0 ? 3 : b[0] >= 0xc0 ? 2 : 1;
        uint32_t c = len == 4 ? b[0] & 7u : len == 3 ? b[0] & 15u : b[0] & 31u;
        int whole = len > 1;
        for (int i = 1; whole && i < len; i++) {
            if ((b[i] & 0xc0) != 0x80)
                whole = 0; // also the end of the text
            else
                c = c << 6 | (b[i] & 0x3fu);
        }
        if (c < (len == 4 ? 0x10000u : len == 3 ? 0x800u : 0x80u))
            whole = 0; // too long a form of a shorter letter
        const uint32_t plain = whole ? plain_letter(c) : c;
        const int from = whole ? len : 1, to = !whole || plain == c ? from : plain != 0;
        if (n + (size_t)to >= cap)
            break;
        if (whole && plain != c) {
            if (plain)
                out[n++] = (char)plain;
        } else
            for (int i = 0; i < from; i++)
                out[n++] = in[i];
        in += from;
    }
    if (n == 0 && in != text && *in == 0) { // out is untouched, also when it is the text
        while (text[n] && n + 1 < cap) {
            out[n] = text[n];
            n++;
        }
        while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80)
            n--; // not inside a letter
    }
    if (cap)
        out[n] = 0;
}
