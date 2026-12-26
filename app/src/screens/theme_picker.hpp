// ps5-discord - The theme page: the app's own screens above, a strip of themes below. A theme
// is tried on as focus reaches it; Cross keeps it, Circle goes back to the saved one.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "core/input.hpp"
#include "core/tween.hpp"
#include "discord/model.hpp"
#include "screens/draw.hpp"

#include <array>

namespace screens
{

// The screens of the preview, in order; ThemePreview draws them.
inline constexpr std::array<const char *, 6> kPreviewPages{TN("Home"), TN("Servers"), TN("Server page"), TN("Text channel"), TN("Direct message"), TN("Voice channel")};

// Where the preview goes this frame: page 0 fills frame when page is 0, the others lie beside it.
struct PreviewView
{
    Rect clip, frame;
    float page = 0.0f;
    bool focused = false;
};

class ThemePicker
{
  public:
    void open(int saved);
    void close();
    bool is_open() const { return open_; }
    // True when Cross accepted the focused theme (chosen() is its id).
    bool update(const hui::InputFrame &input, float dt, bool reduced_motion, hui::ui::Feedback &feedback);
    int chosen() const;
    // The theme to wear now: the focused one while the page is up, the accepted one until
    // the snapshot has it, else the saved one. here: the settings are the screen in front.
    int worn(int saved, bool here, float dt);
    // title: heads the page in place of the theme's name; cancel labels Circle.
    void draw(DrawList &list, const Ink &ink, int saved, const char *title = nullptr, const char *cancel = T("Cancel")) const;
    PreviewView view() const;
    // The same page at a glance, inside the Appearance section before it is entered.
    static void draw_glance(DrawList &list, const Rect &panel, int saved);
    static PreviewView glance(const Rect &panel);
    // One theme as a small page, by its position in the picker.
    static void draw_swatch(DrawList &list, int position, const Rect &r);

  private:
    bool open_ = false;
    bool above_ = false;  // focus is on the preview, not the strip
    int at_ = 0;          // position in the picker's order
    int page_ = 0;        // the screen in the middle of the preview
    int pending_ = -1;    // accepted, not in the snapshot yet
    float waited_ = 0.0f; // since it was accepted
    hui::tween::Spring scroll_, slide_;
};

} // namespace screens
