// ps5-discord - The first pages of a new install, and "What's new" after an update.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/welcome.hpp"

#include "../../../overlay/src/app/overlay_buttons.hpp"
#include "../../../src/languages.h"
#include "discord/golive_health.hpp"
#include "discord/golive_setup.hpp"
#include "screens/release_notes.hpp"
#include "screens/settings.hpp"
#include "screens/style.hpp"
#include "ui/glyphs.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace screens
{

using namespace style;
namespace ui = hui::ui;
namespace gfx = hui::gfx;
using hui::Action;
using hui::Direction;

// settings.cpp
void toggle(DrawList &list, float right, float cy, bool on);
void section_icon(DrawList &list, int section, float cx, float cy, Color c);

namespace
{

constexpr int kContinue = 2;  // menus: after the two cards
constexpr int kNews = 4;      // rows; Done, Release notes and Getting started come after them
constexpr int kLeave = 99;    // start: its button, however many cards there are
constexpr int kColumns = 3;   // of start's cards

constexpr Rect kMenuCards[] = {{kMargin, 172.0f, 872.0f, 716.0f}, {1920.0f - kMargin - 872.0f, 172.0f, 872.0f, 716.0f}};

void button(DrawList &list, const Ink &ink, const Rect &r, const char *label, bool on)
{
    list.rounded_rect(r, r.h * 0.5f, on ? kAccent : kRaisedHigh);
    ui::text(list, ink.fonts.semibold, label, r.cx(), r.cy() + 10.0f, fit_size(ink.fonts.semibold, label, 28.0f, r.w - 48.0f),
             on ? kOnAccent : kText, gfx::Align::center);
    if (on)
        focus_outline(list, r, r.h * 0.5f, 1.0f);
}

void hint_row(DrawList &list, const Ink &ink, const char *cross, const char *circle)
{
    const ui::Hint hints[] = {{ui::Button::cross, cross}, {ui::Button::circle, circle}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 2, 1920.0f - kMargin, true, layout);
}

// ---- What the two menus look like, on a 1920x1080 picture of a game. ----

void game(DrawList &list, const Ink &ink, discord::ArtIndex art)
{
    scene(list, ink, art, {0.0f, 0.0f, 1920.0f, 1080.0f}, 40.0f);
}

using Icon = void (*)(DrawList &, float, float, float, Color);
void ears(DrawList &list, float cx, float cy, float s, Color c) { headphones(list, cx, cy, s, c, false); }
struct Control
{
    const char *label;
    Icon icon;
};
constexpr Control kControls[] = {{TN("Mute"), mic}, {TN("Deafen"), ears}, {TN("Go Live"), broadcast}, {TN("Leave"), hang_up}};

void label(DrawList &list, const Ink &ink, const char *text, float x, float y, float size, float width, Color c,
           gfx::Align align = gfx::Align::left)
{
    const float wide = ink.fonts.semibold.measure(text, size); // smaller than fit_size goes: it is only a picture
    ui::text(list, ink.fonts.semibold, text, x, y, wide > width ? size * 0.96f * width / wide : size, c, align);
}

// Dcord's icon in the PS5's row while it is selected: a speech bubble with a face, and who is online.
void row_icon(DrawList &list, float cx, float cy, float radius)
{
    const float u = radius / 224.0f; // the drawing is 512 wide, its disc 448
    const auto at = [&](float x, float y, float w, float h) {
        return Rect{cx + (x - 256.0f) * u, cy + (y - 256.0f) * u, w * u, h * u};
    };
    const Color white = Color::rgb(0xffffff), dark = Color::rgb(0x232827);
    list.circle(cx, cy, radius, white);
    const Rect a = at(169.0f, 340.0f, 0, 0), b = at(250.0f, 356.0f, 0, 0), c = at(176.0f, 400.0f, 0, 0);
    const float tail[] = {a.x, a.y, b.x, b.y, c.x, c.y};
    list.polygon(tail, 3, dark);
    list.rounded_rect(at(124.0f, 168.0f, 237.0f, 198.0f), 84.0f * u, dark);
    for (const float x : {180.0f, 258.0f})
        list.rounded_rect(at(x, 225.0f, 35.0f, 59.0f), 17.0f * u, white);
    const Rect smile = at(236.0f, 258.0f, 0, 0);
    list.arc(smile.x, smile.y, 72.0f * u, 22.0f * u, 2.44f, 1.4f, white);
    const Rect badge = at(364.0f, 164.0f, 0, 0);
    list.circle(badge.x, badge.y, 84.0f * u, white);
    list.circle(badge.x, badge.y, 68.0f * u, Color::rgb(0x23a55a));
}

// The Control Center's own panel is the PS5's: the same grey in every theme.
void panel_picture(DrawList &list, const Ink &ink)
{
    const Color ground = Color::rgb(0x252c2d), high = Color::rgb(0x3b4343), line = Color::rgb(0x465050),
                white = Color::rgb(0xf4f6f6), soft = Color::rgb(0xb4bbbb), red = Color::rgb(0xff7b80);
    game(list, ink, 5);
    list.gradient_rect({0.0f, 560.0f, 1920.0f, 520.0f}, 40.0f, Color::rgb(0, 0.0f), Color::rgb(0, 0.92f));
    // The PS5's row of icons, with Dcord's in front.
    row_icon(list, 480.0f, 996.0f, 56.0f);
    for (int i = 1; i < 9; ++i)
        list.circle(480.0f + 120.0f * static_cast<float>(i), 996.0f, 24.0f, soft.with_alpha(0.55f));
    const Rect p{90.0f, 60.0f, 860.0f, 850.0f};
    list.shadow(p, 24.0f, 60.0f, Color::rgb(0, 0.6f));
    list.rounded_rect(p, 24.0f, ground);
    const float x = p.x + 50.0f, right = p.x + p.w - 50.0f;
    list.circle(x + 26.0f, p.y + 66.0f, 26.0f, kAccent);
    label(list, ink, "Dcord", x + 76.0f, p.y + 82.0f, 46.0f, 400.0f, white);
    art_circle(list, ink, 2, "", x + 52.0f, p.y + 206.0f, 56.0f);
    label(list, ink, "Raid Night", x + 136.0f, p.y + 200.0f, 44.0f, 360.0f, white);
    ui::text(list, ink.fonts.regular, "Night Shift", x + 136.0f, p.y + 246.0f, 34.0f, soft);
    for (int i = 0; i < 3; ++i)
        art_circle(list, ink, 3 + i, "", right - 40.0f - 88.0f * static_cast<float>(i), p.y + 206.0f, 38.0f);
    for (int i = 0; i < 4; ++i)
    {
        const float cx = p.x + p.w * (0.125f + 0.25f * static_cast<float>(i));
        list.circle(cx, p.y + 356.0f, 52.0f, high);
        kControls[i].icon(list, cx, p.y + 356.0f, 46.0f, i == 3 ? red : white);
        label(list, ink, T(kControls[i].label), cx, p.y + 456.0f, 36.0f, 200.0f, i == 3 ? red : soft, gfx::Align::center);
    }
    const char *rows[] = {T("Rooms"), T("Messages"), T("Settings")};
    for (int i = 0; i < 3; ++i)
    {
        const float y = p.y + 500.0f + 112.0f * static_cast<float>(i);
        if (i == 0)
            list.bordered_rect({p.x + 16.0f, y, p.w - 32.0f, 104.0f}, 14.0f, high, 4.0f, white);
        else
            list.rounded_rect({x, y - 4.0f, right - x, 2.0f}, 1.0f, line);
        label(list, ink, rows[i], x, y + 68.0f, 44.0f, 560.0f, white);
        if (i == 1)
            count_badge(list, ink, 3, right, y + 52.0f, 52.0f);
    }
}

// The overlay menu wears the theme.
void overlay_picture(DrawList &list, const Ink &ink)
{
    game(list, ink, 5);
    const Rect p{1010.0f, 60.0f, 850.0f, 850.0f};
    list.shadow(p, 30.0f, 60.0f, Color::rgb(0, 0.6f));
    list.rounded_rect(p, 30.0f, kPanelGround);
    // ponytail: the app's "Call" is the verb; this sentence starts with the noun in every language.
    const std::string list_of_tabs = T("Call, chat, mentions, rooms and settings."), call = list_of_tabs.substr(0, list_of_tabs.find(','));
    const char *tabs[] = {call.c_str(), T("Chat"), T("Mentions"), T("Rooms")};
    const Rect bar{p.x + 32.0f, p.y + 32.0f, p.w - 64.0f, 84.0f};
    list.rounded_rect(bar, 22.0f, kRaised);
    for (int i = 0; i < 4; ++i)
    {
        const Rect r{bar.x + bar.w * 0.25f * static_cast<float>(i), bar.y, bar.w * 0.25f, bar.h};
        if (i == 0)
            list.rounded_rect(r.inset(8.0f), 16.0f, kRaisedHigh);
        label(list, ink, tabs[i], r.cx(), r.cy() + 13.0f, 36.0f, r.w - 32.0f, i == 0 ? kStrong : kDim, gfx::Align::center);
    }
    label(list, ink, "Raid Night", bar.x + 8.0f, p.y + 194.0f, 52.0f, 500.0f, kStrong);
    const char *names[] = {"Mira", "Theo", "Ana"};
    for (int i = 0; i < 3; ++i)
    {
        const Rect r{bar.x, p.y + 230.0f + 122.0f * static_cast<float>(i), bar.w, 108.0f};
        list.rounded_rect(r, 20.0f, kRaised);
        if (i == 0)
            list.ring(r.x + 66.0f, r.cy(), 43.0f, 5.0f, kOnline);
        art_circle(list, ink, 3 + i, "", r.x + 66.0f, r.cy(), 38.0f);
        label(list, ink, names[i], r.x + 128.0f, r.cy() + 15.0f, 42.0f, 400.0f, kText);
        if (i == 0)
            speaking_bars(list, r.x + r.w - 56.0f, r.cy(), 44.0f, kOnline);
    }
    for (int i = 0; i < 4; ++i)
    {
        const float w = (bar.w - 3.0f * 16.0f) / 4.0f;
        const Rect r{bar.x + (w + 16.0f) * static_cast<float>(i), p.y + 620.0f, w, 190.0f};
        list.rounded_rect(r, 20.0f, i == 3 ? kDnd : kRaisedHigh);
        const Color c = i == 3 ? kOnDanger : kText;
        kControls[i].icon(list, r.cx(), r.y + 70.0f, 56.0f, c);
        label(list, ink, T(kControls[i].label), r.cx(), r.y + 156.0f, 34.0f, r.w - 24.0f, c, gfx::Align::center);
        if (i == 0)
            focus_outline(list, r, 20.0f, 1.0f);
    }
}

// A 1920x1080 picture, small.
template <typename Draw> void miniature(DrawList &list, const Rect &r, Draw draw)
{
    list.push_clip(r);
    list.push_transform(r.w / 1920.0f, 0.0f, 0.0f, r.x, r.y);
    draw();
    list.pop_transform();
    list.pop_clip();
}

// Home's Mentions tab: the list, and the selected one with its picture.
void mentions_picture(DrawList &list, const Ink &ink, const Rect &r)
{
    const auto line = [&](float x, float y, float w, float h, Color c) { list.rounded_rect({r.x + x, r.y + y, w, h}, h * 0.5f, c); };
    list.rounded_rect(r, 16.0f, kPanelGround);
    for (int i = 0; i < 3; ++i)
    {
        const float y = 10.0f + 43.0f * static_cast<float>(i);
        const Rect row{r.x + 10.0f, r.y + y, 100.0f, 38.0f};
        list.rounded_rect(row, 8.0f, i ? kRaised : kRaisedHigh);
        if (!i)
            list.bordered_rect(row, 8.0f, kRaisedHigh, 2.0f, kAccent);
        art_circle(list, ink, 3 + i, "", row.x + 19.0f, row.cy(), 11.0f);
        line(48.0f, y + 11.0f, i == 1 ? 26.0f : 34.0f, 5.0f, kText);
        line(48.0f, y + 22.0f, i == 1 ? 50.0f : 42.0f, 5.0f, kDim);
    }
    list.rounded_rect({r.x + 118.0f, r.y + 10.0f, 128.0f, 124.0f}, 10.0f, kRaised);
    art_circle(list, ink, 3, "", r.x + 140.0f, r.y + 31.0f, 12.0f);
    line(160.0f, 22.0f, 44.0f, 6.0f, kText);
    line(160.0f, 34.0f, 72.0f, 5.0f, kDim);
    scene(list, ink, 7, {r.x + 128.0f, r.y + 52.0f, 108.0f, 58.0f}, 8.0f);
    line(128.0f, 119.0f, 82.0f, 5.0f, kDim);
}

// Beside a line of the news: some themes, the Control Center menu, some languages, the mentions.
void news_picture(DrawList &list, const Ink &ink, int row, const Rect &r)
{
    if (row == 1)
        return miniature(list, r, [&] { panel_picture(list, ink); });
    if (row == 3)
        return mentions_picture(list, ink, r);
    if (row == 0)
    {
        constexpr int kShown[] = {5, 2, 6, 9}; // positions in the picker
        for (int i = 0; i < 4; ++i)
            ThemePicker::draw_swatch(list, kShown[i],
                                     {r.x + static_cast<float>(i % 2) * (r.w + 10.0f) * 0.5f, r.y + static_cast<float>(i / 2) * (r.h + 10.0f) * 0.5f,
                                      (r.w - 10.0f) * 0.5f, (r.h - 10.0f) * 0.5f});
        return;
    }
    static constexpr const char *kNames[] = {LANGUAGE_NAMES};
    constexpr int kShown[] = {1, 2, 3, 7, 8, 6};
    list.rounded_rect(r, 16.0f, kPanelGround);
    for (int i = 0; i < 6; ++i)
        ui::text(list, ink.fonts.semibold, kNames[kShown[i]], r.x + r.w * (i % 2 ? 0.75f : 0.25f),
                 r.y + r.h * (0.25f + 0.25f * static_cast<float>(i / 2)) + 7.0f, 20.0f, i % 3 ? kText : kAccentInk, gfx::Align::center);
}

constexpr Rect kNotesPanel{250.0f, 176.0f, 1420.0f, 816.0f}, kNotesView{306.0f, 206.0f, 1308.0f, 756.0f};

// The release notes in scroll's coordinates; without a list only their height.
float release_notes(DrawList *list, const Ink &ink, const ui::ScrollArea &scroll)
{
    constexpr float kSize = 28.0f, kLine = 38.0f, kIndent = 34.0f, kWidth = kNotesView.w - 60.0f;
    float y = 0.0f;
    const auto row = [&](float h, auto draw) { // fades where the edge of the view cuts it
        if (list)
        {
            list->push_opacity(scroll.visibility({0.0f, y, kWidth, h}));
            draw();
            list->pop_opacity();
        }
        y += h;
    };
    const auto paragraph = [&](const char *text, float x, Color c) {
        bool dot = x > 0.0f;
        for (const std::string &line : ink.fonts.regular.font->wrap(text, kSize, kWidth - x))
            row(kLine, [&] {
                if (std::exchange(dot, false))
                    list->circle(9.0f, y + 21.0f, 4.0f, kDim);
                ui::text(*list, ink.fonts.regular, line, x, y + 30.0f, kSize, c);
            });
        y += 14.0f;
    };
    for (const ReleaseNote &note : kReleaseNotes)
    {
        if (note.heading)
        {
            y += y > 0.0f ? 26.0f : 0.0f;
            row(44.0f, [&] { ui::text(*list, ink.fonts.semibold, T(note.text), 0.0f, y + 32.0f, 32.0f, kAccentInk); });
            y += 14.0f;
        }
        else
            paragraph(T(note.text), kIndent, kTextBody);
    }
    y += 26.0f;
    paragraph(T(kReleaseNotesMore), 0.0f, kDim);
    return y;
}

discord::Request pref(const char *key, int value)
{
    discord::Request r;
    r.kind = discord::Request::Kind::set_pref;
    r.content = key;
    r.value = value;
    return r;
}

// A setting worth knowing about: its name, what it does and what it says now. Cross opens it.
struct Extra
{
    const char *name, *line;
    int icon; // section_icon
    Welcome::Setting setting;
    std::string value;
};

std::vector<Extra> extras(const discord::Snapshot &s)
{
    std::vector<Extra> out;
    // The first of ids that this console offers; without one there is no card.
    const auto add = [&](const char *name, const char *line, int icon, int section, std::initializer_list<const char *> ids) {
        for (const char *id : ids)
            if (const auto value = setting_value(s, section, id))
            {
                out.push_back({name, line, icon, {section, id}, *value});
                return;
            }
    };
    add(T("Headsets"), T("Connect a Bluetooth or USB headset for games and calls."), 2, 2, {"bt_device", "bluetooth", "usb_headset"});
    if (!out.empty() && !std::strcmp(out.back().setting.id, "bluetooth"))
        out.back().value = "Bluetooth: " + out.back().value;
    const bool remote = (s.prefs.golive_method == 1 || s.voice.encoder_failed) && !discord::golive_remote_play_ready(s);
    if (remote)
        add(T("Go Live"), T("Stream your game to the call and choose the picture quality."), 3, 3, {"golive_pairing", "golive_quality"});
    else
        add(T("Go Live"), T("Stream your game to the call and choose the picture quality."), 3, 3, {"golive_quality"});
    add(T("Notifications"), T("Choose which alerts show banners and when to mute them."), 5, 5, {"notify_dm"});
    if (s.prefs.overlay)
        add(T("Speaker card"), T("See who's talking while you play."), 4, 4, {"overlay_glance"});
    else
        add(T("Speaker card"), T("See who's talking while you play."), 4, 4, {"overlay"});
    add(T("Chat audio to headphones"), T("Hear friends through your controller headset and games on your TV."), 6, 1, {"voice_chat_audio"});
    add(T("Share game activity"), T("Show the PS5 game you're playing on your Discord profile."), 0, 7, {"share_game"});
    return out;
}

// The menu shows only where its overlay loads.
bool overlay_on(const discord::Snapshot &s) { return s.prefs.overlay && s.prefs.overlay_menu; }

} // namespace

void Welcome::open(Page page)
{
    const int opener = page_ == Page::menus   ? 1 // back on the news: what led there
                       : page_ == Page::notes ? kNews + 1
                       : page_ == Page::start ? kNews + 2
                                              : 0;
    page_ = page;
    focus_ = page == Page::menus ? kContinue : page == Page::start ? kLeave : opener; // a quick press changes nothing
    if (page == Page::notes)
    {
        scroll_.set_bounds(kNotesView);
        scroll_.set_content_size(kNotesView.w, release_notes(nullptr, ink_, scroll_));
        scroll_.scroll_to(0.0f, 0.0f, true);
    }
    if (page == Page::news)
        news_ = true;
    else if (page == Page::hello)
        news_ = false;
}

void Welcome::finish(const discord::Snapshot &s, std::vector<discord::Request> &requests)
{
    if (s.welcome != (news_ ? "upgrade" : "new")) // opened from Settings: that round is not over, or was long ago
        return;
    seen_ = true;
    discord::Request r;
    r.kind = discord::Request::Kind::welcome_seen;
    r.value = 1;
    requests.push_back(r);
}

Welcome::Event Welcome::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, bool reduced_motion,
                               ui::Feedback &feedback, std::vector<discord::Request> &requests)
{
    const bool confirm = input.is_pressed(Action::confirm), back = input.is_pressed(Action::back);
    if (page_ == Page::theme)
    {
        if (!themes_.is_open()) // first frame, or Settings was open in between
        {
            themes_.open(s.prefs.theme);
            return Event::none;
        }
        if (themes_.update(input, dt, reduced_motion, feedback))
            requests.push_back(pref("theme", themes_.chosen()));
        if (!themes_.is_open()) // kept or skipped
            open(news_ ? Page::news : Page::menus);
        return Event::none;
    }
    if (page_ == Page::hello)
    {
        if (confirm || back)
            feedback.play(confirm ? hui::audio::Cue::select : hui::audio::Cue::back);
        return confirm ? Event::started : back ? Event::quit : Event::none;
    }

    const int nav_x = (input.nav == Direction::right) - (input.nav == Direction::left);
    const int nav_y = (input.nav == Direction::down) - (input.nav == Direction::up);
    if (page_ == Page::notes)
    {
        scroll_.style.reduced_motion = reduced_motion;
        scroll_.style.on_panel = true;
        scroll_.style.theme.text_muted = kDim;
        scroll_.style.theme.focus = kAccent;
        scroll_.set_content_size(kNotesView.w, release_notes(nullptr, ink_, scroll_)); // the language may have changed
        if (const float from = scroll_.target_y(); nav_y)
        {
            scroll_.scroll_by(0.0f, 190.0f * static_cast<float>(nav_y));
            if (scroll_.target_y() != from)
                feedback.play(hui::audio::Cue::focus);
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        scroll_.handle(input, feedback); // the right stick
        scroll_.update(dt);
        if (back)
        {
            feedback.play(hui::audio::Cue::back);
            if (news_)
                open(Page::news);
            else
                close();
        }
        return Event::none;
    }
    const int at = focus_;
    const std::vector<Extra> cards = page_ == Page::start ? extras(s) : std::vector<Extra>{};
    const int count = static_cast<int>(cards.size());
    if (page_ == Page::news)
        focus_ = focus_ < kNews  ? std::clamp(focus_ + nav_y, 0, kNews)
                 : nav_y < 0     ? kNews - 1
                                 : std::clamp(focus_ + nav_x, kNews, kNews + 2);
    else if (page_ == Page::start)
    {
        if (focus_ >= count) // the button, or a card that has just gone
            focus_ = nav_y < 0 && count ? std::min(count - 1, (count - 1) / kColumns * kColumns + 1) : kLeave;
        else if (nav_y)
            focus_ = focus_ + nav_y * kColumns < 0 ? focus_ : focus_ + nav_y * kColumns < count ? focus_ + nav_y * kColumns : kLeave;
        else if (nav_x && focus_ + nav_x >= 0 && focus_ + nav_x < count && (focus_ + nav_x) / kColumns == focus_ / kColumns)
            focus_ += nav_x;
    }
    else if (input.nav == Direction::left || input.nav == Direction::right)
        focus_ = focus_ == kContinue ? kContinue : input.nav == Direction::right;
    else if (input.nav == Direction::down)
        focus_ = kContinue;
    else if (input.nav == Direction::up && focus_ == kContinue)
        focus_ = 0;
    if (focus_ != at)
        feedback.play(hui::audio::Cue::focus);
    else if (input.nav != Direction::none)
        feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    if (!confirm && !back)
        return Event::none;
    feedback.play(back ? hui::audio::Cue::back : hui::audio::Cue::select);

    if (page_ == Page::news)
    {
        if (back || focus_ == kNews)
        {
            finish(s, requests);
            close();
        }
        else if (focus_ == 2)
        {
            setting_ = {6, "language"};
            return Event::setting;
        }
        else if (focus_ == 3)
        {
            finish(s, requests);
            close();
            return Event::mentions;
        }
        else
            open(focus_ == 0 ? Page::theme : focus_ == 1 ? Page::menus : focus_ == kNews + 1 ? Page::notes : Page::start);
        return Event::none;
    }
    if (page_ == Page::start)
    {
        if (!back && focus_ < count)
        {
            setting_ = cards[static_cast<std::size_t>(focus_)].setting;
            return Event::setting;
        }
        if (news_)
            open(Page::news);
        else
            close();
        return Event::none;
    }
    // The menus.
    if (back)
        open(news_ ? Page::news : Page::theme);
    else if (focus_ == 0)
        requests.push_back(pref("control_center", !s.prefs.control_center));
    else if (focus_ == 1)
    {
        const bool on = !overlay_on(s);
        requests.push_back(pref("overlay_menu", on));
        if (on && !s.prefs.overlay)
            requests.push_back(pref("overlay", 1));
    }
    else if (news_)
        open(Page::news);
    else
    {
        finish(s, requests); // the last page is only an offer: not worth a second round
        open(Page::start);
    }
    return Event::none;
}

std::optional<PreviewView> Welcome::preview() const
{
    if (page_ == Page::hello) // Home, leaving the screen on the right
        return PreviewView{{880.0f, 0.0f, 1040.0f, 1080.0f}, {960.0f, 226.0f, 1120.0f, 630.0f}, 0.0f, false};
    if (page_ == Page::theme && themes_.is_open())
        return themes_.view();
    return std::nullopt;
}

void Welcome::draw(const discord::Snapshot &s, DrawList &list) const
{
    switch (page_)
    {
    case Page::hello: draw_hello(list); break;
    case Page::theme:
        if (themes_.is_open())
            themes_.draw(list, ink_, s.prefs.theme, T("Pick a colour theme"), news_ ? T("Back") : T("Skip"));
        else
            paint_page(list);
        break;
    case Page::menus: draw_menus(s, list); break;
    case Page::news: draw_news(list); break;
    case Page::notes: draw_notes(list); break;
    case Page::start: draw_start(s, list); break;
    case Page::none: break;
    }
}

void Welcome::draw_hello(DrawList &list) const
{
    paint_page(list);
    const float x = 104.0f, w = 760.0f;
    const char *title = T("Welcome to Dcord");
    ui::text(list, ink_.fonts.display, title, x, 400.0f, fit_size(ink_.fonts.display, title, 84.0f, w), kText);
    const float y = ui::paragraph(list, ink_.fonts.regular, T("Join Discord calls, chat and stream your game on PS5."), x,
                                  474.0f, 31.0f, w, 44.0f, kTextBody, 3);
    button(list, ink_, {x, y + 20.0f, 420.0f, 84.0f}, T("Get started"), true);
    const float small = ui::paragraph(list, ink_.fonts.regular, T("Dcord uses your PS5's language. You can change it in Settings."),
                                      x, 880.0f, 24.0f, w, 34.0f, kDim, 2);
    ui::paragraph(list, ink_.fonts.regular, T("Dcord is unofficial. It is not affiliated with Discord or Sony."), x, small + 6.0f,
                  24.0f, w, 34.0f, kDim, 2);
    hint_row(list, ink_, T("Get started"), T("Quit"));
}

void Welcome::draw_menus(const discord::Snapshot &s, DrawList &list) const
{
    paint_page(list);
    const char *title = T("Choose your menus");
    ui::text(list, ink_.fonts.display, title, kMargin, kTitleBaseline, fit_size(ink_.fonts.display, title, kTitleSize, 1776.0f), kText);
    std::string line = T("Use either menu, both or neither. Change them later in Settings.");
    if (s.prefs.overlay) // the switch for all of it is on
        line += std::string(" ") + T("Speaker card and call audio work without menus.");
    ui::text(list, ink_.fonts.regular, line, kMargin, 134.0f, fit_size(ink_.fonts.regular, line, 26.0f, 1776.0f), kDim);
    std::string opening = T("Hold the Options button in a game for calls, chat, mentions, rooms and settings.");
    if (const std::uint32_t own = oui::open_buttons(s.prefs.overlay_open, static_cast<std::uint32_t>(s.prefs.overlay_combo));
        own != oui::open_buttons(0, 0))
    {
        char names[512];
        oui::combo_text(own, names, sizeof names);
        opening = std::string(T("Overlay button")) + ": " + names + ". " + T("Call, chat, mentions, rooms and settings.");
    }
    for (int i = 0; i < 2; ++i)
    {
        const Rect &r = kMenuCards[i];
        const bool on = i ? overlay_on(s) : s.prefs.control_center != 0;
        card(list, r, 24.0f);
        const Rect picture{r.x + 24.0f, r.y + 24.0f, r.w - 48.0f, (r.w - 48.0f) * 9.0f / 16.0f};
        miniature(list, picture, [&] { i ? overlay_picture(list, ink_) : panel_picture(list, ink_); });
        const float y = picture.y + picture.h;
        const char *name = i ? T("Overlay menu") : T("Control Center menu"), *state = on ? T("On") : T("Off");
        toggle(list, r.x + r.w - 32.0f, y + 52.0f, on);
        const float state_w = ink_.fonts.regular.measure(state, 26.0f);
        ui::text(list, ink_.fonts.regular, state, r.x + r.w - 128.0f, y + 61.0f, 26.0f, on ? kText : kDim, gfx::Align::right);
        ui::text(list, ink_.fonts.semibold, name, r.x + 32.0f, y + 64.0f,
                 fit_size(ink_.fonts.semibold, name, 36.0f, r.w - 192.0f - state_w), kText);
        ui::paragraph(list, ink_.fonts.regular,
                      i ? opening
                        : T("Press PS, then select Dcord in the bottom row for calls, rooms and messages."),
                      r.x + 32.0f, y + 112.0f, 25.0f, r.w - 64.0f, 34.0f, kDim, 3);
        if (focus_ == i)
            focus_outline(list, r, 24.0f, 1.0f);
    }
    button(list, ink_, {960.0f - 210.0f, 916.0f, 420.0f, 76.0f}, news_ ? T("Done") : T("Continue"), focus_ == kContinue);
    hint_row(list, ink_, focus_ == kContinue ? T("Select") : (focus_ ? overlay_on(s) : s.prefs.control_center != 0) ? T("Turn off") : T("Turn on"),
             T("Back"));
}

void Welcome::draw_news(DrawList &list) const
{
    paint_page(list);
    const float x = 250.0f, w = 1420.0f, text_x = 330.0f, text_w = 670.0f;
    const char *title = T("What's new");
    ui::text(list, ink_.fonts.display, title, x, 128.0f, fit_size(ink_.fonts.display, title, 76.0f, w), kText);
    const char *rows[kNews][2] = {
        {T("Choose from 38 colour themes for the app and the overlay."), T("See themes")},
        {T("There's a Dcord menu in the PS5's Control Center for calls, rooms and messages."), T("See menus")},
        {T("Dcord now supports nine languages and uses your PS5's language."), T("Change language")},
        {T("The Mentions tab and server pages have a new look, with messages shown at the side."), T("See mentions")}};
    for (int i = 0; i < kNews; ++i)
    {
        const Rect r{x, 176.0f + 176.0f * static_cast<float>(i), w, 160.0f};
        card(list, r, 24.0f);
        news_picture(list, ink_, i, {r.x + 16.0f, r.y + 8.0f, 256.0f, 144.0f});
        const auto lines = ink_.fonts.regular.font->wrap(rows[i][0], 30.0f, text_w);
        ui::paragraph(list, ink_.fonts.regular, rows[i][0], r.x + text_x,
                      r.cy() + 11.0f - 20.0f * (static_cast<float>(std::min<std::size_t>(lines.size(), 3)) - 1.0f), 30.0f, text_w, 40.0f, kText, 3);
        button(list, ink_, {r.x + r.w - 364.0f, r.cy() - 36.0f, 320.0f, 72.0f}, rows[i][1], focus_ == i);
    }
    const char *buttons[] = {T("Done"), T("Release notes"), T("Getting started")};
    for (int i = 0; i < 3; ++i)
        button(list, ink_, {x + 480.0f * static_cast<float>(i), 892.0f, 460.0f, 76.0f}, buttons[i], focus_ == kNews + i);
    hint_row(list, ink_, T("Select"), T("Close"));
}

void Welcome::draw_notes(DrawList &list) const
{
    paint_page(list);
    const Rect &p = kNotesPanel;
    const char *title = T("Release notes");
    ui::text(list, ink_.fonts.display, title, p.x, 128.0f, fit_size(ink_.fonts.display, title, 76.0f, 1000.0f), kText);
    ui::text(list, ink_.fonts.regular, std::string(T("Version")) + " " + kReleaseNotesVersion, p.x + p.w, 128.0f, 30.0f, kDim, gfx::Align::right);
    card(list, p, 24.0f);
    ui::Canvas canvas{list, ink_.fonts};
    scroll_.begin(canvas);
    release_notes(&list, ink_, scroll_);
    scroll_.end(canvas);
    scroll_.draw(canvas);
    const ui::Hint hints[] = {{ui::Button::dpad, T("Scroll")}, {ui::Button::circle, T("Back")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 2, 1920.0f - kMargin, true, layout);
}

// What else there is: an offer, never a duty, so every card says what it is set to now.
void Welcome::draw_start(const discord::Snapshot &s, DrawList &list) const
{
    paint_page(list);
    const char *title = T("Getting started"), *line = T("Set up now or come back later in Settings > About.");
    ui::text(list, ink_.fonts.display, title, kMargin, kTitleBaseline, fit_size(ink_.fonts.display, title, kTitleSize, 1776.0f), kText);
    ui::text(list, ink_.fonts.regular, line, kMargin, 134.0f, fit_size(ink_.fonts.regular, line, 26.0f, 1776.0f), kDim);
    const std::vector<Extra> cards = extras(s);
    constexpr float kGap = 32.0f, kW = (1920.0f - 2.0f * kMargin - 2.0f * kGap) / 3.0f, kH = 336.0f;
    for (std::size_t i = 0; i < cards.size(); ++i)
    {
        const Extra &c = cards[i];
        const Rect r{kMargin + static_cast<float>(i % kColumns) * (kW + kGap), 176.0f + static_cast<float>(i / kColumns) * (kH + kGap), kW, kH};
        const bool on = focus_ == static_cast<int>(i);
        card(list, r, 24.0f);
        list.circle(r.x + 76.0f, r.y + 80.0f, 44.0f, kRaisedHigh);
        section_icon(list, c.icon, r.x + 76.0f, r.y + 80.0f, kAccentInk);
        const std::string value = fit(ink_.fonts.semibold, c.value, 24.0f, kW - 236.0f);
        const float pill = ink_.fonts.semibold.measure(value, 24.0f) + 44.0f;
        list.rounded_rect({r.x + r.w - 32.0f - pill, r.y + 56.0f, pill, 48.0f}, 24.0f, kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, value, r.x + r.w - 32.0f - pill * 0.5f, r.y + 88.0f, 24.0f, kText, gfx::Align::center);
        ui::text(list, ink_.fonts.semibold, c.name, r.x + 32.0f, r.y + 186.0f, fit_size(ink_.fonts.semibold, c.name, 34.0f, kW - 64.0f), kText);
        ui::paragraph(list, ink_.fonts.regular, c.line, r.x + 32.0f, r.y + 232.0f, 26.0f, kW - 64.0f, 36.0f, kDim, 3);
        if (on)
            focus_outline(list, r, 24.0f, 1.0f);
    }
    const bool leave = focus_ >= static_cast<int>(cards.size());
    button(list, ink_, {960.0f - 210.0f, 912.0f, 420.0f, 76.0f}, news_ ? T("Back") : T("Go to Home"), leave);
    hint_row(list, ink_, leave ? T("Select") : T("Open"), news_ ? T("Back") : T("Close"));
}

} // namespace screens
