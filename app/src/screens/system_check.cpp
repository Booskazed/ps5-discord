// ps5-discord - System check, in the same quiet world as sign-in.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/system_check.hpp"

#include <algorithm>
#include <utility>
#include <vector>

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
constexpr float kTop = 228.0f;
constexpr float kViewHeight = 652.0f;
constexpr float kTextWidth = kWidth - 148.0f;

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
    float y, height;
};

std::vector<Row> layout(const Ink &ink, const discord::Health &health)
{
    std::vector<Row> rows;
    float y = 0.0f;
    for (const auto &check : health.checks)
    {
        Row row{&check,
                ink.fonts.semibold.font->wrap(discord::health_check_title(check.id), 30.0f, kTextWidth),
                {},
                y,
                0.0f};
        const std::string &detail = check.detail;
        if (!detail.empty())
            row.detail = ink.fonts.regular.font->wrap(detail, 25.0f, kTextWidth);
        row.height =
            32.0f + static_cast<float>(row.title.size()) * 38.0f +
            (row.detail.empty() ? 0.0f : 8.0f + static_cast<float>(row.detail.size()) * 32.0f);
        row.height = std::max(82.0f, row.height);
        y += row.height + 12.0f;
        rows.push_back(std::move(row));
    }
    return rows;
}

float max_scroll(const std::vector<Row> &rows)
{
    return rows.empty() ? 0.0f : std::max(0.0f, rows.back().y + rows.back().height - kViewHeight);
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
                                        float dt, ui::Feedback &feedback)
{
    time_ += dt;
    const bool proceed = can_continue(health);
    // A press on the frame the checks pass was aimed at Check again, still focused on screen.
    const bool jumped = proceed && !could_continue_;
    if (!proceed)
        focus_ = 0;
    else if (jumped)
        focus_ = 1; // checks just passed: one press goes on
    could_continue_ = proceed;
    const float limit = max_scroll(layout(ink_, health));
    scroll_ = std::clamp(scroll_, 0.0f, limit);
    const int old_focus = focus_;
    const float old_scroll = scroll_;
    if (input.nav == hui::Direction::left)
        focus_ = 0;
    else if (input.nav == hui::Direction::right && proceed)
        focus_ = 1;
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
        could_continue_ = false; // even a rerun completed before next frame must focus Continue
        focus_ = 0;
        return Action::recheck;
    }
    return Action::none;
}

void SystemCheck::draw(const discord::Health &health, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kGround);
    ui::text(list, ink_.fonts.display, "System check", kLeft, 112.0f, 66.0f, kText);
    const bool running = discord::checks_running(health);
    const bool blocked = discord::blocks(health);
    const char *subtitle = blocked                  ? "Fix the items below to continue."
                           : running                ? "Making sure everything is ready."
                           : discord::warns(health) ? "Some features may not work."
                                                    : "Everything is ready.";
    ui::text(list, ink_.fonts.regular, subtitle, kLeft, 164.0f, 30.0f, kDim);

    const auto rows = layout(ink_, health);
    const float limit = max_scroll(rows);
    const float scroll = std::clamp(scroll_, 0.0f, limit);
    ui::Canvas canvas{list, ink_.fonts};
    ui::Theme theme = ui::default_theme();
    theme.success = kOnline;
    theme.warning = kIdle;
    theme.danger = kDnd;
    list.push_clip({kLeft, kTop, kWidth, kViewHeight});
    for (const Row &row : rows)
    {
        const float y = kTop + row.y - scroll;
        if (y + row.height < kTop || y > kTop + kViewHeight)
            continue;
        list.rounded_rect({kLeft, y, kWidth - 24.0f, row.height}, kCardRadius, kRaised);
        if (row.check->status == discord::HealthStatus::running)
            spinner(list, kLeft + 42.0f, y + 40.0f, 16.0f, time_);
        else
            ui::draw_status_icon(canvas, theme, kind_of(row.check->status), kLeft + 42.0f,
                                 y + 40.0f, 32.0f);
        float baseline = y + 42.0f;
        for (const std::string &line : row.title)
        {
            if (baseline >= kTop && baseline - 38.0f <= kTop + kViewHeight)
                ui::text(list, ink_.fonts.semibold, line, kLeft + 88.0f, baseline, 30.0f, kText);
            baseline += 38.0f;
        }
        baseline += 2.0f;
        for (const std::string &line : row.detail)
        {
            if (baseline >= kTop && baseline - 32.0f <= kTop + kViewHeight)
                ui::text(list, ink_.fonts.regular, line, kLeft + 88.0f, baseline, 25.0f, kDim);
            baseline += 32.0f;
        }
    }
    list.pop_clip();
    if (limit > 0.0f)
    {
        const float track = kViewHeight;
        const float thumb = std::max(32.0f, track * track / (track + limit));
        const float x = kLeft + kWidth - 8.0f;
        list.rounded_rect({x, kTop, 6.0f, track}, 3.0f, kLine);
        list.rounded_rect({x, kTop + scroll / limit * (track - thumb), 6.0f, thumb}, 3.0f, kDim);
        ui::text(list, ink_.fonts.regular, "Up / Down to scroll", kLeft, 902.0f, 21.0f, kDim);
    }

    const bool proceed = can_continue(health);
    const int focus = proceed ? focus_ : 0;
    const char *labels[] = {"Check again", "Continue"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect button{kLeft + i * 320.0f, 932.0f, 300.0f, 66.0f};
        const bool enabled = i == 0 || proceed;
        const bool on = enabled && focus == i;
        list.rounded_rect(button, 33.0f, on ? kCoral : kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, labels[i], button.cx(), button.cy() + 9.0f, 26.0f,
                 !enabled ? kFaint : on ? kOnCoral : kText, gfx::Align::center);
        if (on)
            focus_outline(list, button, 33.0f, 1.0f);
    }
    const ui::Hint hints[] = {{ui::Button::cross, "Select"}, {ui::Button::circle, "Quit"}};
    ui::HintLayout hint_layout;
    hint_layout.size = 34.0f;
    hint_layout.text_size = 23.0f;
    hint_layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 2, 1920.0f - kMargin, true, hint_layout);
}

} // namespace screens
