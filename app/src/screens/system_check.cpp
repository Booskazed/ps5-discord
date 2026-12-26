// ps5-discord - System check, in the same quiet world as sign-in.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/system_check.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "core/i18n.hpp"
#include "screens/style.hpp"
#include "ui/components/overlay.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

namespace
{
using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;

constexpr float kLeft = 104.0f;
constexpr float kWidth = 1712.0f;
constexpr float kTop = 208.0f;
constexpr float kViewHeight = 672.0f;
constexpr float kRowWidth = kWidth - 24.0f; // the scroll bar has the rest
constexpr float kDetailX = 432.0f;          // from the row's left edge

ui::StatusKind kind_of(discord::HealthStatus status)
{
    switch (status)
    {
    case discord::HealthStatus::ok:
        return ui::StatusKind::success;
    case discord::HealthStatus::block:
        return ui::StatusKind::danger;
    case discord::HealthStatus::warn:
        return ui::StatusKind::warning;
    default:
        return ui::StatusKind::info;
    }
}

struct Row
{
    const discord::HealthCheck *check;
    std::vector<std::string> title, detail;
    Rect box; // before scrolling
};

// A check with something to say gets the full width; the others go two to a line.
std::vector<Row> layout(const Ink &ink, const discord::Health &health)
{
    std::vector<Row> rows;
    float y = kTop;
    bool right = false; // the next short row goes beside the last one
    for (const auto &check : health.checks) // problems already come first
    {
        const bool wide = !check.detail.empty();
        const float width = wide ? kRowWidth : (kRowWidth - 24.0f) / 2.0f;
        if (right && wide)
        {
            y += 74.0f;
            right = false;
        }
        Row row{&check,
                ink.fonts.semibold.font->wrap(T(discord::health_check_title(check.id)), 30.0f,
                                              (wide ? kDetailX : width) - 104.0f),
                {},
                {kLeft + (right ? width + 24.0f : 0.0f), y, width, 64.0f}};
        if (wide)
        {
            row.detail = ink.fonts.regular.font->wrap(T(check.detail), 26.0f, width - kDetailX - 32.0f);
            row.box.h = std::max(88.0f, 32.0f + 34.0f * static_cast<float>(std::max(row.title.size(), row.detail.size())));
            y += row.box.h + 12.0f;
        }
        else
        {
            if (right) y += 74.0f;
            right = !right;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

float max_scroll(const std::vector<Row> &rows)
{
    return rows.empty() ? 0.0f : std::max(0.0f, rows.back().box.y + rows.back().box.h - kTop - kViewHeight);
}

bool can_continue(const discord::Health &health)
{
    return !discord::blocks(health) && !discord::checks_running(health);
}
} // namespace

void SystemCheck::enter()
{
    focus_ = 0;
    could_continue_ = false;
    scroll_ = time_ = 0.0f;
}

SystemCheck::Action SystemCheck::update(const discord::Health &health, const hui::InputFrame &input,
                                        float dt, ui::Feedback &feedback, bool setup)
{
    time_ += dt;
    const bool proceed = can_continue(health);
    // A press on the frame the checks pass was aimed at Check again, still focused on screen.
    const bool jumped = proceed && !could_continue_;
    if (focus_ == 2 && (!setup || !proceed)) // a press now was aimed at the button that left
    {
        focus_ = proceed ? 1 : 0;
        could_continue_ = proceed;
        return Action::none;
    }
    if (!proceed)
        focus_ = 0;
    else if (jumped)
    {
        focus_ = 1; // checks just passed: one press goes on
        scroll_ = 0.0f; // and any problem is now at the top
    }
    could_continue_ = proceed;
    const float limit = max_scroll(layout(ink_, health));
    scroll_ = std::clamp(scroll_, 0.0f, limit);
    const int old_focus = focus_;
    const float old_scroll = scroll_;
    if (input.nav == hui::Direction::left)
        focus_ = std::max(0, focus_ - 1);
    else if (input.nav == hui::Direction::right && proceed)
        focus_ = std::min(setup ? 2 : 1, focus_ + 1);
    else if (input.nav == hui::Direction::up)
        scroll_ = std::max(0.0f, scroll_ - 96.0f);
    else if (input.nav == hui::Direction::down)
        scroll_ = std::min(limit, scroll_ + 96.0f);
    if (focus_ != old_focus || scroll_ != old_scroll)
        feedback.play(hui::audio::Cue::focus);
    if (input.is_pressed(hui::Action::confirm))
    {
        feedback.play(hui::audio::Cue::select);
        if (focus_ == 1 && proceed && !jumped)
            return Action::proceed;
        if (focus_ == 2 && proceed && !jumped)
            return Action::setup;
        could_continue_ = false; // even a rerun completed before next frame must focus Continue
        focus_ = 0;
        return Action::recheck;
    }
    return Action::none;
}

void SystemCheck::draw(const discord::Health &health, DrawList &list, const char *circle, bool setup) const
{
    paint_page(list);
    ui::text(list, ink_.fonts.display, T("System check"), kLeft, 112.0f, 66.0f, kText);
    const bool running = discord::checks_running(health);
    const bool blocked = discord::blocks(health);
    const char *subtitle = blocked                     ? T("Fix the items below to continue.")
                           : running                   ? T("Making sure everything is ready.")
                           : discord::warns(health)    ? T("Some features may not work.")
                           : discord::untested(health) ? T("All checks passed so far. Go Live is still untested.")
                                                       : T("Everything is ready.");
    ui::text(list, ink_.fonts.regular, subtitle, kLeft, 164.0f, 30.0f, kDim);

    const auto rows = layout(ink_, health);
    const float limit = max_scroll(rows);
    const float scroll = std::clamp(scroll_, 0.0f, limit);
    ui::Canvas canvas{list, ink_.fonts};
    ui::Theme theme = widget_theme();
    theme.success = kOnline;
    theme.warning = kIdle;
    theme.danger = kDnd;
    list.push_clip({kLeft - 24.0f, kTop, kWidth + 48.0f, kViewHeight}); // room for the shadows
    for (const Row &row : rows)
    {
        Rect box = row.box;
        box.y -= scroll;
        if (box.y + box.h < kTop || box.y > kTop + kViewHeight)
            continue;
        card(list, box, kCardRadius);
        if (row.check->status == discord::HealthStatus::running)
            spinner(list, box.x + 42.0f, box.cy(), 14.0f, time_);
        else
            ui::draw_status_icon(canvas, theme, kind_of(row.check->status), box.x + 42.0f, box.cy(), 30.0f);
        const auto lines = [&](const std::vector<std::string> &text, const auto &font, float x, float size, Color color) {
            float baseline = box.cy() + size * 0.35f - 17.0f * static_cast<float>(text.size() - 1);
            for (const std::string &line : text)
            {
                ui::text(list, font, line, box.x + x, baseline, size, color);
                baseline += 34.0f;
            }
        };
        lines(row.title, ink_.fonts.semibold, 88.0f, row.detail.empty() ? 28.0f : 30.0f, kText);
        if (!row.detail.empty())
            lines(row.detail, ink_.fonts.regular, kDetailX, 26.0f, kDim);
    }
    list.pop_clip();
    if (limit > 0.0f)
    {
        const float track = kViewHeight;
        const float thumb = std::max(32.0f, track * track / (track + limit));
        const float x = kLeft + kWidth - 8.0f;
        list.rounded_rect({x, kTop, 6.0f, track}, 3.0f, kLine);
        list.rounded_rect({x, kTop + scroll / limit * (track - thumb), 6.0f, thumb}, 3.0f, kDim);
        ui::text(list, ink_.fonts.regular, T("Up / Down to scroll"), kLeft, 902.0f, 21.0f, kDim);
    }

    const bool proceed = can_continue(health);
    const int focus = proceed ? focus_ : 0;
    const char *labels[] = {T("Check again"), T("Continue"), T("Set up Remote Play")};
    for (int i = 0; i < (setup ? 3 : 2); ++i)
    {
        // Only the last one has room to grow with a long translation.
        const float need = i == 2 ? ink_.fonts.semibold.measure(labels[i], 26.0f) + 56.0f : 0.0f;
        const Rect button{kLeft + i * 320.0f, 932.0f, std::max(300.0f, need), 66.0f};
        const bool enabled = i == 0 || proceed;
        const bool on = enabled && focus == i;
        list.rounded_rect(button, 33.0f, on ? kAccent : kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, labels[i], button.cx(), button.cy() + 9.0f,
                 fit_size(ink_.fonts.semibold, labels[i], 26.0f, button.w - 40.0f),
                 !enabled ? kFaint : on ? kOnAccent : kText, gfx::Align::center);
        if (on)
            focus_outline(list, button, 33.0f, 1.0f);
    }
    const ui::Hint hints[] = {{ui::Button::cross, T("Select")}, {ui::Button::circle, circle}};
    ui::HintLayout hint_layout;
    hint_layout.size = 34.0f;
    hint_layout.text_size = 23.0f;
    hint_layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 2, 1920.0f - kMargin, true, hint_layout);
}

} // namespace screens
