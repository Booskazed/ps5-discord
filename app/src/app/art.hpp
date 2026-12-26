// ps5-discord - Loads the shipped placeholder art (assets/art) into textures.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <string>

#include "../../../src/themes.h"
#include "app/concept.hpp"
#include "gfx/renderer.hpp"

namespace hui::app
{

// The emoji, and room for the stock pictures: Stock fills them in. Screens draw a flat
// placeholder where a texture is still 0.
ArtSet load_art(gfx::Renderer &renderer, const std::string &dir);

// The stock pictures of a theme: one large canvas, assets/art/canvas-<theme id>.webp, or for the
// default theme its paintings, assets/art/scene-00.jpg and avatar-00.jpg on. A few threads read
// them, each frame uploads one at most.
class Stock
{
  public:
    explicit Stock(std::string dir);
    ~Stock();
    // Every frame. True while pictures are on their way.
    bool follow(gfx::Renderer &renderer, const theme_data &theme, ArtSet &art);

  private:
    struct Job;
    std::string dir_;
    const theme_data *theme_ = nullptr;
    int next_ = 0;
    std::array<std::unique_ptr<Job>, 3> jobs_;
};

} // namespace hui::app
