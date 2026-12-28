// ps5-discord - Where the tiles of a call stand: all as equals, or one large with the others beside it.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

#include "gfx/draw_list.hpp"

namespace screens
{

inline constexpr hui::gfx::Rect kTileArea{72.0f, 188.0f, 1776.0f, 680.0f};
inline constexpr float kTileGap = 32.0f;
inline constexpr float kSideTile = 392.0f;  // how wide the small ones beside a large one are at most
inline constexpr std::size_t kTilePage = 9; // on one page of the grid

// n (1..9) tiles of 16:9, as large as they go; rows centred, the last one too.
constexpr std::array<hui::gfx::Rect, kTilePage> tile_grid(std::size_t n, const hui::gfx::Rect &area)
{
    std::size_t cols = 1;
    float w = 0.0f;
    for (std::size_t c = 1; c <= n; ++c)
    {
        const std::size_t rows = (n + c - 1) / c;
        const float tw = std::min((area.w - kTileGap * static_cast<float>(c - 1)) / static_cast<float>(c),
                                  (area.h - kTileGap * static_cast<float>(rows - 1)) / static_cast<float>(rows) * 16.0f / 9.0f);
        if (tw > w + 1.0f) // about the same: fewer columns
            w = tw, cols = c;
    }
    std::array<hui::gfx::Rect, kTilePage> out{};
    const std::size_t rows = (n + cols - 1) / cols;
    const float h = w * 9.0f / 16.0f;
    const float top = area.y + (area.h - static_cast<float>(rows) * h - static_cast<float>(rows - 1) * kTileGap) * 0.5f;
    for (std::size_t i = 0; i < n && i < kTilePage; ++i)
    {
        const std::size_t row = i / cols, in_row = std::min(cols, n - row * cols);
        const float left = area.x + (area.w - static_cast<float>(in_row) * w - static_cast<float>(in_row - 1) * kTileGap) * 0.5f;
        out[i] = {left + static_cast<float>(i % cols) * (w + kTileGap), top + static_cast<float>(row) * (h + kTileGap), w, h};
    }
    return out;
}

// The large one first, then up to three small ones in a column beside it, as wide as lets three stand in the area.
// rest 0: the large one alone.
constexpr std::array<hui::gfx::Rect, 4> tile_side(const hui::gfx::Rect &area, std::size_t rest)
{
    const float side = std::min(kSideTile, (area.h - 2.0f * 12.0f) / 3.0f * 16.0f / 9.0f);
    const float column = rest ? side + kTileGap : 0.0f;
    const float w = std::min(area.w - column, area.h * 16.0f / 9.0f), h = w * 9.0f / 16.0f;
    const float left = area.x + (area.w - w - column) * 0.5f, top = area.y + (area.h - h) * 0.5f;
    std::array<hui::gfx::Rect, 4> out{};
    out[0] = {left, top, w, h};
    const float sh = side * 9.0f / 16.0f, step = sh + std::max((h - 3.0f * sh) * 0.5f, 12.0f);
    for (std::size_t i = 0; i < rest && i < 3; ++i)
        out[i + 1] = {left + w + kTileGap, top + static_cast<float>(i) * step, side, sh};
    return out;
}

// Where on its tile a picture stands, and which part of it: never stretched.
struct Fitted
{
    hui::gfx::Rect at, part;
};

// Fills the tile; a small one of the usual shape loses a sliver rather than wear dark bars. An upright phone would
// lose most of the face: that one is shown whole. aspect: as it stands on the screen, after turning.
constexpr Fitted picture_in(const hui::gfx::Rect &r, float aspect, bool camera, bool whole)
{
    if (!(aspect > 0.1f))
        aspect = 16.0f / 9.0f;
    const float shape = r.w / r.h, off = aspect / shape - 1.0f, near = r.w < 500.0f ? 0.12f : 0.06f;
    if ((camera && !whole && std::min(shape / aspect, aspect / shape) > 0.6f) || (off < near && off > -near))
    {
        const float w = std::min(1.0f, shape / aspect), h = std::min(1.0f, aspect / shape);
        return {r, {(1.0f - w) * 0.5f, (1.0f - h) * 0.5f, w, h}};
    }
    const float w = std::min(r.w, r.h * aspect), h = w / aspect;
    return {{r.x + (r.w - w) * 0.5f, r.y + (r.h - h) * 0.5f, w, h}, {0.0f, 0.0f, 1.0f, 1.0f}};
}

} // namespace screens
