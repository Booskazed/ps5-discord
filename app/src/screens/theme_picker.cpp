// ps5-discord - The theme page.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/theme_picker.hpp"

#include "../../../src/settings_help_lookup.h"
#include "screens/style.hpp"
#include "ui/glyphs.hpp"

#include <algorithm>
#include <cstring>

namespace screens
{

using namespace style;
namespace ui = hui::ui;
namespace gfx = hui::gfx;
using hui::Action;
using hui::Direction;

namespace
{

// The names of the theme groups (src/themes.h) that need translating, for tools/i18n/gen.py.
[[maybe_unused]] constexpr const char *kGroups[] = {TN("Solid"), TN("Colour blends")};

constexpr float kFrameW = 1120.0f, kFrameH = kFrameW * 9.0f / 16.0f, kFrameY = 122.0f;

// One row of small pages, a wider gap between groups.
struct Strip
{
    float x, y, width; // the window it scrolls in
    float w, h, gap, group_gap;
};
constexpr Strip kStrip{kMargin, 858.0f, 1920.0f - 2 * kMargin, 150.0f, 90.0f, 18.0f, 54.0f};

constexpr Strip glance_strip(const Rect &panel)
{
    return {panel.x + 40.0f, panel.y + panel.h - 108.0f, panel.w - 80.0f, 116.0f, 68.0f, 14.0f, 36.0f};
}

const theme_data &theme_at(int position)
{
    return *theme_by_id(theme_in_order(position));
}

bool heads_group(int position)
{
    return position == 0 || std::strcmp(theme_at(position).group, theme_at(position - 1).group) != 0;
}

// Left edge of a swatch inside the scrolled content.
float offset_of(const Strip &strip, int position)
{
    float x = 0.0f;
    for (int i = 1; i <= position; ++i)
        x += strip.w + (heads_group(i) ? strip.group_gap : strip.gap);
    return x;
}

// Keeps the focused swatch in the middle, but no empty space at either end.
float scroll_for(const Strip &strip, int position)
{
    const float end = offset_of(strip, THEME_COUNT - 1) + strip.w - strip.width;
    return std::clamp(offset_of(strip, position) + strip.w * 0.5f - strip.width * 0.5f, 0.0f, std::max(0.0f, end));
}

int position_of(int id)
{
    for (int i = 0; i < THEME_COUNT; ++i)
        if (theme_in_order(i) == id)
            return i;
    return 0;
}

// The first theme of the group before or after this one's.
int group_step(int position, int direction)
{
    int first = position;
    while (!heads_group(first))
        --first;
    if (direction < 0)
    {
        for (first = std::max(0, first - 1); !heads_group(first);)
            --first;
        return first;
    }
    int next = position + 1;
    while (next < THEME_COUNT && !heads_group(next))
        ++next;
    return next < THEME_COUNT ? next : first;
}

// A small page: its ground, a card with a line of text, the accent.
void swatch(DrawList &list, const theme_data &t, const Rect &r, bool in_use)
{
    const float k = r.h / 90.0f;
    list.push_transform(k, 0.0f, 0.0f, r.x, r.y);
    const Rect page{0.0f, 0.0f, r.w / k, 90.0f};
    paint_swatch(list, t, page, 14.0f);
    const Rect card{16.0f, 18.0f, page.w * 0.5f, 54.0f};
    list.rounded_rect(card, 9.0f, Color::rgb(t.role[THEME_SURFACE]));
    list.rounded_rect({card.x + 11.0f, card.y + 14.0f, card.w - 26.0f, 7.0f}, 3.5f, Color::rgb(t.role[THEME_TEXT]));
    list.rounded_rect({card.x + 11.0f, card.y + 32.0f, card.w - 44.0f, 7.0f}, 3.5f, Color::rgb(t.role[THEME_DIM]));
    const float dot = page.w - 32.0f;
    list.circle(dot, page.cy(), 11.0f, Color::rgb(t.role[THEME_ACCENT]));
    list.bordered_rect(page, 14.0f, Color::rgb(0, 0.0f), 1.5f, kTrack);
    if (in_use)
        list.ring(dot, page.cy(), 17.0f, 3.0f, Color::rgb(t.role[THEME_TEXT]));
    list.pop_transform();
}

template <typename Each> void each_swatch(const Strip &strip, float scroll, Each each)
{
    for (int i = 0; i < THEME_COUNT; ++i)
    {
        const Rect r{strip.x + offset_of(strip, i) - scroll, strip.y, strip.w, strip.h};
        if (r.x < 1920.0f && r.x + r.w > 0.0f)
            each(i, r);
    }
}

} // namespace

void ThemePicker::open(int saved)
{
    open_ = true;
    above_ = false;
    at_ = position_of(pending_ < 0 ? saved : pending_); // an accepted one may still be on its way
    page_ = 0;
    scroll_.snap(scroll_for(kStrip, at_));
    slide_.snap(0.0f);
}

void ThemePicker::close()
{
    open_ = false;
}

int ThemePicker::chosen() const
{
    return theme_in_order(at_);
}

bool ThemePicker::update(const hui::InputFrame &input, float dt, bool reduced_motion, ui::Feedback &feedback)
{
    const int at = at_, page = page_;
    const bool above = above_;
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int step = input.nav == Direction::right ? 1 : -1;
        if (above_)
            page_ = std::clamp(page_ + step, 0, static_cast<int>(kPreviewPages.size()) - 1);
        else
            at_ = std::clamp(at_ + step, 0, THEME_COUNT - 1);
    }
    else if (input.nav == Direction::up || input.nav == Direction::down)
        above_ = input.nav == Direction::up;
    else if (input.is_pressed(Action::page_prev) || input.is_pressed(Action::page_next))
        at_ = group_step(at_, input.is_pressed(Action::page_next) ? 1 : -1);
    if (at_ != at || page_ != page || above_ != above)
        feedback.play(hui::audio::Cue::focus);
    else if (input.nav != Direction::none)
        feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);

    scroll_.target = scroll_for(kStrip, at_);
    slide_.target = static_cast<float>(page_);
    for (hui::tween::Spring *spring : {&scroll_, &slide_})
        if (reduced_motion)
            spring->snap(spring->target);
        else
            spring->update(dt, 16.0f);
    if (input.is_pressed(Action::confirm))
    {
        open_ = false;
        pending_ = chosen();
        waited_ = 0.0f;
        feedback.play(hui::audio::Cue::select);
        return true;
    }
    if (input.is_pressed(Action::back))
    {
        open_ = false;
        feedback.play(hui::audio::Cue::modal_close);
    }
    return false;
}

int ThemePicker::worn(int saved, bool here, float dt)
{
    waited_ += dt; // also while the page is open again: a refused choice must not come back after it
    if (open_ && here)
        return chosen();
    if (pending_ < 0)
        return saved;
    // A poll already on its way may still carry the old value, so hold on for a moment.
    if (waited_ > (saved == pending_ ? 1.5f : 5.0f))
    {
        pending_ = -1;
        return saved;
    }
    return pending_;
}

PreviewView ThemePicker::view() const
{
    return {{0.0f, 0.0f, 1920.0f, kStrip.y - 90.0f}, {(1920.0f - kFrameW) * 0.5f, kFrameY, kFrameW, kFrameH}, slide_.value, above_};
}

PreviewView ThemePicker::glance(const Rect &panel)
{
    const float top = panel.y + 156.0f, h = glance_strip(panel).y - 34.0f - top, w = h * 16.0f / 9.0f;
    return {{panel.x + 1.0f, panel.y, panel.w - 2.0f, panel.h}, {panel.cx() - w * 0.5f, top, w, h}, 0.0f, false};
}

void ThemePicker::draw_glance(DrawList &list, const Rect &panel, int saved)
{
    const Strip strip = glance_strip(panel);
    list.push_clip({strip.x, panel.y, strip.width, panel.h});
    each_swatch(strip, scroll_for(strip, position_of(saved)),
                [&](int i, const Rect &r) { swatch(list, theme_at(i), r, theme_in_order(i) == saved); });
    list.pop_clip();
}

void ThemePicker::draw_swatch(DrawList &list, int position, const Rect &r)
{
    swatch(list, theme_at(position), r, false);
}

void ThemePicker::draw(DrawList &list, const Ink &ink, int saved, const char *title, const char *cancel) const
{
    const theme_data &focused = theme_at(at_);
    paint_page(list);
    const float name_w = ui::text(list, ink.fonts.display, title ? title : focused.name, kMargin, kTitleBaseline, kTitleSize, kText);
    const std::string kind = theme_in_order(at_) == saved ? T("In use") : focused.light ? T("Light theme") : T("Dark theme");
    ui::text(list, ink.fonts.regular, title ? std::string(focused.name) + " · " + kind : kind, kMargin + name_w + 28.0f, kTitleBaseline,
             26.0f, kDim);

    // The name of the screen in the preview, and where Left and Right lead.
    const float cy = kFrameY + kFrameH + 34.0f;
    const char *page = T(kPreviewPages[static_cast<std::size_t>(page_)]);
    const float half = ink.fonts.semibold.measure(page, 24.0f) * 0.5f;
    ui::text(list, ink.fonts.semibold, page, 960.0f, cy + 8.0f, 24.0f, above_ ? kText : kDim, gfx::Align::center);
    if (page_ > 0)
        list.triangle({960.0f - half - 38.0f, cy - 7.0f, 14.0f, 14.0f}, above_ ? kAccentInk : kFaint, 0.0f, -1.5708f);
    if (page_ + 1 < static_cast<int>(kPreviewPages.size()))
        list.triangle({960.0f + half + 24.0f, cy - 7.0f, 14.0f, 14.0f}, above_ ? kAccentInk : kFaint, 0.0f, 1.5708f);

    each_swatch(kStrip, scroll_.value, [&](int i, const Rect &r) {
        const theme_data &t = theme_at(i);
        swatch(list, t, r, theme_in_order(i) == saved);
        ui::text(list, ink.fonts.regular, fit(ink.fonts.regular, t.name, 21.0f, r.w + 8.0f), r.cx(), r.y + r.h + 32.0f, 21.0f,
                 i == at_ ? kText : kDim, gfx::Align::center);
        if (i == at_)
            focus_outline(list, r.inset(-7.0f), 21.0f, above_ ? 0.35f : 1.0f);
    });
    // Each group's name stays in sight for as long as one of its themes does.
    for (int i = 0; i < THEME_COUNT;)
    {
        int last = i;
        while (last + 1 < THEME_COUNT && !heads_group(last + 1))
            ++last;
        const char *name = T(theme_at(i).group);
        const float end = kStrip.x + offset_of(kStrip, last) + kStrip.w - scroll_.value - ink.fonts.semibold.measure(name, 22.0f);
        const float x = std::min(std::max(kStrip.x, kStrip.x + offset_of(kStrip, i) - scroll_.value), end);
        if (x < 1920.0f && end > 0.0f)
            ui::text(list, ink.fonts.semibold, name, x, kStrip.y - 20.0f, 22.0f, kDim);
        i = last + 1;
    }

    const ui::Hint hints[] = {{ui::Button::l1, T("Switch group"), ui::Button::r1}, {ui::Button::cross, T("Keep theme")}, {ui::Button::circle, cancel}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    const float room = 1920.0f - 2.0f * kMargin - 48.0f -
                       ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 3, 1920.0f - kMargin, true, layout);
    const char *english = setting_help_text("theme"), *about = T(english);
    const float size = fit_size(ink.fonts.regular, about, 22.0f, room);
    ui::text(list, ink.fonts.regular, fit(ink.fonts.regular, about, size, room), kMargin, kHintsBaseline + 8.0f, size, kDim);
}

} // namespace screens
