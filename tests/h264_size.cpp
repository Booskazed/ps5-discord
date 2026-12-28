// SPDX-License-Identifier: AGPL-3.0-or-later
// The size in H.264 keyframes: headers as x264 and OpenH264 (Discord's own, Chrome's) write them.
#include "../app/src/core/h264_size.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    struct Case
    {
        std::vector<std::uint8_t> au;
        std::uint32_t w, h, coded_w, coded_h;
    };
    const Case cases[] = {
        {{0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0xd9, 0, 0x50, 5, 0xbb, 1, 0x10, 0, 0, 3, 0, 0x10, 0, 0, 3, 3, 0xc0, 0xf1, 0x83, 0x24, 0x80, 0, 0, 0, 1, 0x68, 0xcb},
         1280, 720, 1280, 720},
        {{0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0x8c, 0x68, 5, 0, 0x5b, 0xb0, 0x10, 0x1e, 0x11, 8, 0xd4, 0, 0, 0, 1, 0x68, 0xce}, 1280, 720, 1280, 720},
        {{0, 0, 0, 1, 0x67, 0x64, 0, 0x28, 0xac, 0xd9, 0x40, 0x78, 2, 0x27, 0xe5, 0xc0, 0x44, 0, 0, 3, 0, 4, 0, 0, 3, 0, 0xf0, 0x3c, 0x60, 0xc6, 0x58, 0, 0, 0, 1, 0x68},
         1920, 1080, 1920, 1088},
        {{0, 0, 1, 9, 0x10, 0, 0, 0, 1, 0x67, 0x64, 0x0c, 0x28, 0xac, 0x18, 0xd0, 0x0f, 0, 0x44, 0xfc, 0xb8, 8, 0x0f, 8, 0x84, 0x6a, 0, 0, 0, 1, 0x68}, 1920, 1080, 1920, 1088},
        {{0, 0, 0, 1, 0x67, 0x4d, 0x40, 0x20, 0xec, 0xa0, 0x2b, 3, 0x0f, 0x37, 0x80, 0x88, 0, 0, 3, 0, 8, 0, 0, 3, 1, 0xe0, 0x78, 0xc1, 0x8c, 0xb0, 0, 0, 0, 1, 0x68},
         1366, 768, 1376, 768},
        {{0, 0, 0, 1, 0x67, 0x64, 0, 0x20, 0xac, 0xd9, 0x40, 0xd8, 8, 0x7e, 0x22, 0x4c, 4, 0x40, 0, 0, 3, 0, 0x40, 0, 0, 0x0f, 3, 0xc6, 0x0c, 0x65, 0x80, 0, 0, 0, 1, 0x68},
         850, 1066, 864, 1072},
    };
    for (const Case &c : cases)
    {
        const auto s = hui::h264_size(c.au.data(), c.au.size());
        assert(s && s->w == c.w && s->h == c.h && s->coded_w == c.coded_w && s->coded_h == c.coded_h && !s->left && !s->top);
        assert(s->references >= 1 && s->references <= 4);
        // Cut short or damaged anywhere: no size, or some size within the limits, never a read outside.
        for (std::size_t n = 0; n < c.au.size(); ++n)
        {
            const std::vector<std::uint8_t> cut(c.au.begin(), c.au.begin() + static_cast<std::ptrdiff_t>(n));
            (void)hui::h264_size(cut.data(), cut.size());
            for (int bit = 0; bit < 8; ++bit)
            {
                std::vector<std::uint8_t> bad = c.au;
                bad[n] ^= static_cast<std::uint8_t>(1 << bit);
                if (const auto b = hui::h264_size(bad.data(), bad.size()))
                    assert(b->w && b->h && b->left + b->w <= b->coded_w && b->top + b->h <= b->coded_h && b->coded_w <= 8192 && b->coded_h <= 16384);
            }
        }
    }
    const std::uint8_t other[] = {0, 0, 0, 1, 0x65, 1, 2, 3, 4, 5};
    assert(!hui::h264_size(other, sizeof other) && !hui::h264_size(other, 0));
    puts("H.264 sizes: x264 and OpenH264 headers, cropped, cut short and damaged ones passed");
}
