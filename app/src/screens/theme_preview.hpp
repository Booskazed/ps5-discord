// ps5-discord - The app's own screens in small, on a sample account: what a theme looks like.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "app/concept.hpp"
#include "screens/theme_picker.hpp"

#include <memory>
#include <optional>

namespace screens
{

// Drawn live rather than shipped as pictures, so it always shows this build and any theme.
class ThemePreview
{
  public:
    explicit ThemePreview(const Ink &ink);
    ~ThemePreview();
    // Every frame; nullopt frees the screens.
    void update(const std::optional<PreviewView> &view, float dt);
    void draw(const PreviewView &view, DrawList &list) const;

  private:
    struct Stage;
    const Ink &ink_;
    std::unique_ptr<Stage> stage_;
};

} // namespace screens
