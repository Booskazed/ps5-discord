// ps5-discord - Home: who is around, what is live, what was said.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The redesign's Home (measured from ui-refonte/prototype, 1920x1080):
//   - a header: the title, the tab bar in liquid glass (a lens that lifts into a clear
//     bubble and lands on the tab you pick), the call chip, the clock and your face;
//   - Live now: the first room as a big scene card with Join, the next two stacked
//     beside it, more in columns of two that scroll in;
//   - Friends: big faces with a status dot, the name and what they are doing;
//   - Recent conversations: glass cards that scroll sideways.
// The world behind (the focused room's scene, blurred, with aurora light) is drawn by
// the app (screens/ambient.hpp). One iridescent ring glides between items on springs,
// the page scrolls to keep the focused section in view, and the sections rise in when
// a page opens.

#include "screens/home.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "screens/style.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

constexpr float kSide = 96.0f; // the page's left and right edges
constexpr float kRight = 1920.0f - kSide;
constexpr float kRowW = kRight - kSide;

// Header.
constexpr float kHeadCy = 88.0f;
constexpr float kHomeTitle = 62.0f;
constexpr float kBarH = 81.0f; // 62 px tabs, 8 px padding and a 1.5 px rim
constexpr float kBarY = kHeadCy - kBarH * 0.5f;
constexpr float kBarInset = 9.5f;
constexpr float kTabY = kBarY + kBarInset;
constexpr float kTabH = 62.0f;
constexpr float kTabText = 26.0f;
constexpr float kTabGap = 4.0f;

// Page.
constexpr float kBodyTop = 168.0f;
constexpr float kView = 812.0f; // how much of the page shows below the header
constexpr float kSectionGap = 52.0f;
constexpr float kHeadingH = 61.0f; // a 30 px heading and the space under it
constexpr float kLiveH = 420.0f;
constexpr float kBigW = 1060.0f;
constexpr float kLiveGap = 28.0f;
constexpr float kSmallW = kRowW - kBigW - kLiveGap;
constexpr float kSmallH = (kLiveH - kLiveGap) * 0.5f;
constexpr float kNoRoomsH = 196.0f;
constexpr float kCardR = 32.0f;
constexpr float kFriendW = 180.0f;
constexpr float kFriendStep = 224.0f;
constexpr float kFaceR = 68.0f;
constexpr float kFriendsH = 240.0f;
constexpr int kFriendsShown = 7; // then a +N chip
constexpr float kConvW = 440.0f;
constexpr float kConvH = 128.0f;
constexpr float kConvStep = 464.0f;
constexpr float kConvR = 26.0f;
constexpr float kRingPad = 9.0f;

const Color kWhite = Color::rgb(0xffffff);
const Color kInk = Color::rgb(0xf2f3f5);
const Color kTabDim = Color::rgb(0xa9afbb);
const Color kSoft = Color::rgb(0xa6acb8);
const Color kFaintInk = Color::rgb(0x737a88);
const Color kVoiceInk = Color::rgb(0xa6f2c9);
const Color kVoiceGreen = Color::rgb(0x3ddc84);
const Color kShade = Color::rgb(0x09090e);
const Color kScrim = Color::rgb(0x08090d);
const Color kRim = Color::rgb(0x16171e);
const Color kDot = Color::rgb(0x15171d);
const Color kCardTint = Color::rgb(0x1c1e26, 0.42f);
const Color kCardTintHot = Color::rgb(0x303340, 0.6f);

const char *const kTabNames[] = {"All", "Friends", "Servers", "Mentions"};

// The baseline of a line of text whose line box starts at top (Nunito Sans, line height
// `line` times the size).
float baseline(float top, float size, float line = 1.364f)
{
    return top + (line - 1.364f) * 0.5f * size + 1.011f * size;
}
// The baseline that centres capitals on cy.
float centred(float cy, float size)
{
    return cy + size * 0.3525f;
}

Rect scaled(const Rect &r, float s)
{
    return {r.cx() - r.w * s * 0.5f, r.cy() - r.h * s * 0.5f, r.w * s, r.h * s};
}

std::string initial(const std::string &name)
{
    return name.empty() ? std::string("?") : std::string(1, static_cast<char>(std::toupper(name[0])));
}

// Friends in the order the row shows them: talking, in voice, playing, online, idle.
std::vector<const discord::User *> ordered_friends(const discord::Snapshot &s)
{
    std::vector<const discord::User *> out;
    for (const discord::User &u : s.friends)
        if (u.presence != discord::Presence::offline)
            out.push_back(&u);
    auto rank = [](const discord::User *u) {
        if (u->speaking)
            return 0;
        if (!u->voice_room.empty())
            return 1;
        if (!u->activity.empty())
            return 2;
        return u->presence == discord::Presence::online ? 3 : 4;
    };
    std::stable_sort(out.begin(), out.end(), [&](auto *a, auto *b) { return rank(a) < rank(b); });
    return out;
}

std::string doing(const discord::User &u)
{
    if (!u.voice_room.empty())
        return "In " + u.voice_room;
    if (!u.activity.empty())
        return u.activity;
    switch (u.presence)
    {
    case discord::Presence::idle:
        return "Away";
    case discord::Presence::dnd:
        return "Do not disturb";
    default:
        return "Online";
    }
}

// "now", "4m", "2h", "3d".
std::string short_ago(std::int64_t now_ms, std::int64_t then_ms)
{
    const std::int64_t minutes = std::max<std::int64_t>(0, (now_ms - then_ms) / 60000);
    char out[24];
    if (minutes < 1)
        return "now";
    if (minutes < 60)
        std::snprintf(out, sizeof out, "%lldm", static_cast<long long>(minutes));
    else if (minutes < 24 * 60)
        std::snprintf(out, sizeof out, "%lldh", static_cast<long long>(minutes / 60));
    else
        std::snprintf(out, sizeof out, "%lldd", static_cast<long long>(minutes / (24 * 60)));
    return out;
}

std::string clock_text(std::int64_t ms, int utc_offset_minutes)
{
    const std::int64_t day = 24 * 60;
    const std::int64_t minutes = ((ms / 60000 + utc_offset_minutes) % day + day) % day;
    char out[8];
    std::snprintf(out, sizeof out, "%02d:%02d", static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
    return out;
}

std::string call_time(std::int64_t ms)
{
    const std::int64_t s = std::max<std::int64_t>(0, ms / 1000);
    char out[24];
    if (s >= 3600)
        std::snprintf(out, sizeof out, "%lld:%02d:%02d", static_cast<long long>(s / 3600),
                      static_cast<int>(s / 60 % 60), static_cast<int>(s % 60));
    else
        std::snprintf(out, sizeof out, "%d:%02d", static_cast<int>(s / 60), static_cast<int>(s % 60));
    return out;
}

float badge_width(const Ink &ink, int count)
{
    return std::max(34.0f, ink.fonts.display.measure(count_text(count), 19.0f) + 20.0f);
}

// The coral count pill ("7", "99+") with its right edge at right.
void coral_badge(DrawList &list, const Ink &ink, int count, float right, float cy)
{
    const float w = badge_width(ink, count);
    list.rounded_rect({right - w, cy - 17.0f, w, 34.0f}, 17.0f, kCoral);
    ui::text(list, ink.fonts.display, count_text(count), right - w * 0.5f, centred(cy, 19.0f), 19.0f,
             Color::rgb(0x1d0f0a), gfx::Align::center);
}

// The VOICE tag of a room card: bars and the word on pale green. Returns its width.
float voice_tag(DrawList &list, const Ink &ink, float x, float y, float h, float size, float pad)
{
    const float word = ink.fonts.display.measure("VOICE", size, 2.0f);
    const float w = pad + 18.0f + 10.0f + word + pad;
    list.rounded_rect({x, y, w, h}, h * 0.5f, Color::rgb(0x3ddc84, 0.18f));
    talk_bars(list, x + pad, y + h * 0.5f + 8.0f, 16.0f, 4.0f, 3.0f, kVoiceInk);
    ui::text(list, ink.fonts.display, "VOICE", x + pad + 28.0f, centred(y + h * 0.5f, size), size, kVoiceInk,
             gfx::Align::left, 2.0f);
    return w;
}

// The faces of the people in a room, overlapping: each in a dark rim, a green ring and
// light while they talk; "+N" for the rest.
void face_stack(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Room &room, float x,
                float cy, float size, float rim, float overlap, int most)
{
    const float step = size + 2.0f * rim - overlap;
    const float outer = size * 0.5f + rim;
    int drawn = 0;
    for (const std::string &id : room.member_ids)
    {
        if (drawn == most)
            break;
        const discord::User *u = discord::find_user(s, id);
        if (u == nullptr)
            continue;
        const float cx = x + outer + step * static_cast<float>(drawn);
        if (u->speaking)
        {
            list.shadow({cx - outer - 3.0f, cy - outer - 3.0f, 2.0f * (outer + 3.0f), 2.0f * (outer + 3.0f)},
                        outer + 3.0f, 12.0f, kVoiceGreen.with_alpha(0.55f));
            list.circle(cx, cy, outer + 3.0f, kVoiceGreen);
        }
        list.circle(cx, cy, outer, kRim);
        art_circle(list, ink, u->art, initial(u->name), cx, cy, size * 0.5f, u->avatar_url);
        ++drawn;
    }
    if (room.member_count > drawn && drawn > 0)
    {
        const float cx = x + outer + step * static_cast<float>(drawn);
        list.circle(cx, cy, outer, kRim);
        ui::text(list, ink.fonts.display, "+" + std::to_string(room.member_count - drawn), cx,
                 centred(cy, size * 0.36f), size * 0.36f, kInk, gfx::Align::center);
    }
}

// A room's scene filling r, enlarged by zoom and drifted left by shift (screen px).
void room_picture(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float zoom, float shift)
{
    std::uint32_t tex = 0;
    if (!ink.art.scenes.empty())
    {
        const int n = static_cast<int>(ink.art.scenes.size());
        tex = ink.art.scenes[static_cast<std::size_t>(((art % n) + n) % n)];
    }
    if (tex == 0)
    {
        scene(list, ink, art, r, kCardR);
        return;
    }
    const float aspect = r.w / r.h;
    constexpr float kArt = 16.0f / 9.0f;
    Rect uv = gfx::kFullUv;
    if (aspect > kArt)
    {
        uv.h = kArt / aspect;
        uv.y = (1.0f - uv.h) * 0.5f;
    }
    else
    {
        uv.w = aspect / kArt;
        uv.x = (1.0f - uv.w) * 0.5f;
    }
    const float w = uv.w / zoom, h = uv.h / zoom;
    Rect z{uv.x + (uv.w - w) * 0.5f + shift / r.w * uv.w, uv.y + (uv.h - h) * 0.5f, w, h};
    z.x = std::clamp(z.x, uv.x, uv.x + uv.w - w);
    list.image(tex, r, z, kWhite, kCardR);
}

// A hash sign drawn with strokes, s across, centred on (cx, cy).
void hash_icon(DrawList &list, float cx, float cy, float s, Color c)
{
    const float k = s / 24.0f, x = cx - 12.0f * k, y = cy - 12.0f * k, t = 2.0f * k;
    list.line(x + 5 * k, y + 9 * k, x + 19 * k, y + 9 * k, t, c);
    list.line(x + 5 * k, y + 15 * k, x + 19 * k, y + 15 * k, t, c);
    list.line(x + 10 * k, y + 4 * k, x + 8 * k, y + 20 * k, t, c);
    list.line(x + 16 * k, y + 4 * k, x + 14 * k, y + 20 * k, t, c);
}

} // namespace

// ---- focus -------------------------------------------------------------------

void Home::Glide::to(const Rect &r, float rad, bool snap)
{
    radius_to = rad;
    if (snap)
    {
        x.snap(r.x);
        y.snap(r.y);
        w.snap(r.w);
        h.snap(r.h);
        radius = rad;
        return;
    }
    x.target = r.x;
    y.target = r.y;
    w.target = r.w;
    h.target = r.h;
}

void Home::Glide::update(float dt)
{
    for (hui::tween::Bounce *s : {&x, &y, &w, &h})
        s->update(dt, 22.0f, 0.78f);
    radius += (radius_to - radius) * std::min(1.0f, dt * 14.0f);
}

void Home::Lens::snap(float l, float r)
{
    left.snap(l);
    right.snap(r);
    squash.snap(1.0f);
    up.snap(0.0f);
    landing = false;
    placed = true;
}

void Home::Lens::aim(float l, float r, bool lifted)
{
    if (!placed)
    {
        snap(l, r);
        return;
    }
    if (std::fabs(l - left.target) > 1.0f) // a new tab: the leading edge leads
    {
        const bool rightward = l > left.value;
        omega_left = rightward ? 12.0f : 22.0f;
        omega_right = rightward ? 22.0f : 12.0f;
    }
    left.target = l;
    right.target = r;
    if (lifted)
    {
        up.target = 1.0f;
        landing = false;
    }
    else if (up.value > 0.02f || std::fabs(l - left.value) > 2.0f)
    {
        up.target = 1.0f; // lift, carry, then land
        landing = true;
    }
    else
    {
        up.target = 0.0f;
        landing = false;
    }
}

void Home::Lens::update(float dt)
{
    left.update(dt, omega_left, 0.72f);
    right.update(dt, omega_right, 0.72f);
    const float speed = std::fabs(left.velocity + right.velocity) * 0.5f;
    squash.target = 1.0f - std::min(0.1f, speed / 9000.0f);
    squash.update(dt, 20.0f, 0.45f);
    up.update(dt, 16.0f, 0.62f);
    if (landing && std::fabs(left.value - left.target) < 3.0f && std::fabs(right.value - right.target) < 3.0f &&
        std::fabs(left.velocity) + std::fabs(right.velocity) < 120.0f)
    {
        landing = false;
        up.target = 0.0f;
        squash.velocity -= 1.6f;
    }
}

Rect Home::chip_rect(const discord::Snapshot &s, int index) const
{
    auto width = [&](int i) {
        float w = ink_.fonts.display.measure(kTabNames[i], kTabText) + 60.0f;
        if (i == static_cast<int>(HomeTab::mentions) && s.mention_count > 0)
            w += 12.0f + badge_width(ink_, s.mention_count);
        return w;
    };
    float x = kSide + ink_.fonts.display.measure("Home", kHomeTitle, -1.6f) + 40.0f + kBarInset;
    for (int i = 0; i < index; ++i)
        x += width(i) + kTabGap;
    return {x, kTabY, width(index), kTabH};
}

int Home::row_count(const discord::Snapshot &s, int zone) const
{
    switch (zone)
    {
    case kChips:
        return static_cast<int>(HomeTab::count);
    case kFriends: {
        const int shown = std::min<int>(kFriendsShown, static_cast<int>(ordered_friends(s).size()));
        return shown + (s.friends_online > shown ? 1 : 0);
    }
    case kRooms:
        return std::max<int>(1, static_cast<int>(s.live_rooms.size()));
    case kRecent:
        return static_cast<int>(s.recent.size());
    }
    return 0;
}

Home::Band Home::band(const discord::Snapshot &s, int zone) const
{
    Band b{};
    float top = 0.0f;
    for (int z = kRooms; z <= zone && z < kZones; ++z)
    {
        const float h = z == kRooms ? (s.live_rooms.empty() ? kNoRoomsH : kLiveH) : z == kFriends ? kFriendsH : kConvH;
        b = {top, top + kHeadingH, top + kHeadingH + h};
        top = b.bottom + kSectionGap;
    }
    return b;
}

float Home::screen_y(int zone, float page_y) const
{
    const int section = zone - kRooms;
    const float t = (rise_ - 0.09f * static_cast<float>(section)) / 0.85f;
    return kBodyTop + page_y - page_.value + 46.0f * (1.0f - hui::tween::quint_out(t));
}

Rect Home::item_rect(const discord::Snapshot &s, int zone, int index) const
{
    switch (zone)
    {
    case kChips:
        return chip_rect(s, index);
    case kRooms: {
        const float row = band(s, kRooms).row;
        const int n = static_cast<int>(s.live_rooms.size());
        Rect r;
        if (n == 0)
            r = {kSide, row, kRowW, kNoRoomsH};
        else if (n == 1)
            r = {kSide, row, kRowW, kLiveH};
        else if (index == 0)
            r = {kSide, row, kBigW, kLiveH};
        else if (n == 2)
            r = {kSide + kBigW + kLiveGap, row, kSmallW, kLiveH};
        else
        {
            const int col = (index - 1) / 2, slot = (index - 1) % 2;
            r = {kSide + kBigW + kLiveGap + static_cast<float>(col) * (kSmallW + kLiveGap),
                 row + static_cast<float>(slot) * (kSmallH + kLiveGap), kSmallW, kSmallH};
        }
        r.x -= scroll_[kRooms].value;
        return r;
    }
    case kFriends:
        return {kSide + kFriendStep * static_cast<float>(index) - scroll_[kFriends].value, band(s, kFriends).row,
                kFriendW, kFriendsH};
    case kRecent:
        return {kSide + kConvStep * static_cast<float>(index) - scroll_[kRecent].value, band(s, kRecent).row, kConvW,
                kConvH};
    }
    return {};
}

discord::ArtIndex Home::ambient_art(const discord::Snapshot &s) const
{
    if (shown_ != HomeTab::all || tab_ != HomeTab::all)
        return -1;
    if (zone_ == kRooms && index_[kRooms] < static_cast<int>(s.live_rooms.size()))
        return s.live_rooms[static_cast<std::size_t>(index_[kRooms])].art;
    if (zone_ == kFriends)
    {
        const std::vector<const discord::User *> people = ordered_friends(s);
        if (index_[kFriends] < std::min<int>(kFriendsShown, static_cast<int>(people.size())))
        {
            const discord::User &u = *people[static_cast<std::size_t>(index_[kFriends])];
            for (const discord::Room &room : s.live_rooms)
                if (!u.voice_room.empty() && room.name == u.voice_room)
                    return room.art;
        }
    }
    return -1;
}

void Home::enter()
{
    placed_ = false;
}

void Home::move(const discord::Snapshot &s, Direction dir, hui::ui::Feedback &feedback)
{
    // Page coordinates for everything: the chips sit above the page.
    auto at = [&](int z, int i) {
        Rect r = item_rect(s, z, i);
        if (z == kChips)
            r.y = r.y - kBodyTop + page_.value;
        return r;
    };
    const Rect a = at(zone_, index_[zone_]);
    const bool sideways = dir == Direction::left || dir == Direction::right;
    int best_zone = -1, best_index = -1;
    float best = 1e9f;
    for (int z = 0; z < kZones; ++z)
        for (int i = 0; i < row_count(s, z); ++i)
        {
            if (z == zone_ && i == index_[z])
                continue;
            const Rect r = at(z, i);
            float main = 0.0f, cross = 0.0f;
            if (sideways)
            {
                if (r.y >= a.y + a.h || r.y + r.h <= a.y) // only what shares the row
                    continue;
                if (dir == Direction::right)
                {
                    if (r.cx() <= a.cx() + 2.0f)
                        continue;
                    main = std::max(0.0f, r.x - (a.x + a.w));
                }
                else
                {
                    if (r.cx() >= a.cx() - 2.0f)
                        continue;
                    main = std::max(0.0f, a.x - (r.x + r.w));
                }
                cross = std::fabs(r.cy() - a.cy());
            }
            else
            {
                if (dir == Direction::down)
                {
                    if (r.cy() <= a.cy() + 2.0f)
                        continue;
                    main = std::max(0.0f, r.y - (a.y + a.h));
                }
                else
                {
                    if (r.cy() >= a.cy() - 2.0f)
                        continue;
                    main = std::max(0.0f, a.y - (r.y + r.h));
                }
                cross = std::fabs(r.cx() - a.cx());
            }
            const float score = main + cross * 1.6f;
            if (score < best)
            {
                best = score;
                best_zone = z;
                best_index = i;
            }
        }
    if (best_zone < 0)
    {
        feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        return;
    }
    if (best_zone == kChips && zone_ != kChips) // up into the bar lands on the open tab
        best_index = static_cast<int>(tab_);
    zone_ = best_zone;
    index_[zone_] = best_index;
    feedback.play(hui::audio::Cue::focus, 0.96f + 0.03f * static_cast<float>(zone_) + 0.01f * best_index);
}

Rect Home::ring_target(const discord::Snapshot &s, float &radius) const
{
    const int z = zone_, i = index_[z];
    const Rect raw = item_rect(s, z, i);
    const float y = screen_y(z, raw.y);
    const float lift = i < static_cast<int>(lift_[z].size()) ? lift_[z][static_cast<std::size_t>(i)].value : 0.0f;
    Rect r{raw.x, y, raw.w, raw.h};
    switch (z)
    {
    case kRooms: {
        const float sc = 1.0f + 0.025f * lift;
        r = scaled(r, sc);
        radius = kCardR * sc;
        break;
    }
    case kFriends: {
        const float rr = kFaceR * (1.0f + 0.08f * lift);
        const float cy = y + 8.0f + kFaceR - 8.0f * lift;
        r = {raw.cx() - rr, cy - rr, rr * 2.0f, rr * 2.0f};
        radius = rr;
        break;
    }
    default: {
        const float sc = 1.0f + 0.04f * lift;
        r = scaled(r, sc);
        radius = kConvR * sc;
        break;
    }
    }
    radius += kRingPad;
    return r.inset(-kRingPad);
}

void Home::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    time_ += dt;
    if (!seen_) // the first time Home shows, its sections rise in
    {
        seen_ = true;
        rise_ = 0.0f;
    }
    rise_ += dt;
    // ponytail: eases even with reduced motion (Home has no settings); 0.3 s either way.
    const float target = s.bt.state == "connecting" ? 1.0f : 0.0f;
    badge_open_ += (target - badge_open_) * std::min(1.0f, dt * 10.0f);
    for (int z = 0; z < kZones; ++z)
        index_[z] = std::clamp(index_[z], 0, std::max(0, row_count(s, z) - 1));
    if (!placed_)
        for (int i = 0; i < static_cast<int>(HomeTab::count); ++i)
        {
            tab_zoom_[static_cast<std::size_t>(i)].snap(1.0f);
            tab_lit_[static_cast<std::size_t>(i)].snap(i == static_cast<int>(tab_) ? 1.0f : 0.0f);
        }
    const int was_zone = zone_;

    if (input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev))
    {
        const int n = static_cast<int>(HomeTab::count);
        const int step = input.is_pressed(Action::page_next) ? 1 : -1;
        tab_ = static_cast<HomeTab>((static_cast<int>(tab_) + step + n) % n);
        index_[kChips] = static_cast<int>(tab_);
        if (zone_ != kChips)
            zone_ = tab_ == HomeTab::all ? kRooms : kFriends;
        feedback.play(hui::audio::Cue::tab, 1.0f, step * 0.3f);
    }
    if (tab_ != HomeTab::all && zone_ != kChips)
    {
        update_tab(s, input, dt, feedback);
    }
    else if (zone_ == kChips && tab_ != HomeTab::all)
    {
        // On the chips of a tab page: sideways picks a tab, down enters the page.
        if (input.nav == Direction::down)
        {
            zone_ = kFriends; // any zone other than chips means "in the page"
            feedback.play(hui::audio::Cue::focus, 1.0f);
        }
        else if (input.nav == Direction::left || input.nav == Direction::right)
        {
            const int next = index_[kChips] + (input.nav == Direction::left ? -1 : 1);
            if (next >= 0 && next < static_cast<int>(HomeTab::count))
            {
                index_[kChips] = next;
                feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(next));
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        if (input.is_pressed(Action::confirm))
        {
            tab_ = static_cast<HomeTab>(index_[kChips]);
            feedback.play(hui::audio::Cue::tab);
        }
    }
    else
    {
        if (input.nav != Direction::none)
            move(s, input.nav, feedback);
        if (input.is_pressed(Action::confirm))
        {
            if (zone_ == kChips)
                tab_ = static_cast<HomeTab>(index_[kChips]);
            else if (zone_ == kRecent && index_[kRecent] < static_cast<int>(s.recent.size()))
            {
                const discord::Conversation &c = s.recent[static_cast<std::size_t>(index_[kRecent])];
                open_ = HomeOpen{c.guild_id, c.channel_id, {}};
            }
            else if (zone_ == kFriends)
            {
                // A friend's face: your DM with them (made first if there is none).
                const std::vector<const discord::User *> people = ordered_friends(s);
                if (index_[kFriends] < std::min<int>(kFriendsShown, static_cast<int>(people.size())))
                {
                    const discord::User &u = *people[static_cast<std::size_t>(index_[kFriends])];
                    const auto dm = s.dm_by_user.find(u.id);
                    open_ = HomeOpen{"", dm == s.dm_by_user.end() ? std::string() : dm->second, u.id};
                }
            }
            else if (zone_ == kRooms && index_[kRooms] < static_cast<int>(s.live_rooms.size()))
            {
                const discord::Room &room = s.live_rooms[static_cast<std::size_t>(index_[kRooms])];
                open_ = HomeOpen{room.guild_id, room.id, {}, true};
            }
            feedback.play(open_ ? hui::audio::Cue::open : hui::audio::Cue::select);
        }
    }

    // A new tab: the page fades out, swaps, and its sections rise in.
    if (shown_ != tab_)
    {
        body_alpha_ = std::max(0.0f, body_alpha_ - dt / 0.18f);
        if (body_alpha_ <= 0.0f)
        {
            shown_ = tab_;
            rise_ = 0.0f;
            page_.snap(0.0f);
            for (hui::tween::Spring &row : scroll_)
                row.snap(0.0f);
        }
    }
    else
        body_alpha_ = std::min(1.0f, body_alpha_ + dt / 0.18f);

    for (int z = 0; z < kZones; ++z)
        lift_[static_cast<std::size_t>(z)].resize(static_cast<std::size_t>(row_count(s, z)));
    zoom_.resize(static_cast<std::size_t>(row_count(s, kRooms)));
    const bool all = tab_ == HomeTab::all && shown_ == HomeTab::all;

    // The page keeps the focused section in view; its row keeps the focused item in view.
    if (all)
    {
        float off = page_.target;
        if (zone_ == kChips)
            off = 0.0f;
        else
        {
            const Band b = band(s, zone_);
            if (b.bottom - off > kView)
                off = b.bottom - kView;
            if (b.top - off < 0.0f)
                off = b.top;
            const Rect r = item_rect(s, zone_, index_[zone_]);
            float &row = scroll_[static_cast<std::size_t>(zone_)].target;
            const float x = r.x + scroll_[static_cast<std::size_t>(zone_)].value - kSide;
            if (x + r.w - row > kRowW)
                row = x + r.w - kRowW + 14.0f;
            if (x - row < 0.0f)
                row = std::max(0.0f, x - 14.0f);
        }
        page_.target = std::max(0.0f, off);
    }
    if (placed_)
    {
        page_.update(dt, 9.0f);
        for (int z = kRooms; z < kZones; ++z)
            scroll_[static_cast<std::size_t>(z)].update(dt, 10.0f);
    }
    else
    {
        page_.snap(page_.target);
        for (hui::tween::Spring &row : scroll_)
            row.snap(row.target);
    }

    // Focused items lift and grow with a little overshoot; the focused room's picture
    // slowly zooms.
    for (int z = kRooms; z < kZones; ++z)
        for (int i = 0; i < static_cast<int>(lift_[static_cast<std::size_t>(z)].size()); ++i)
        {
            hui::tween::Bounce &b = lift_[static_cast<std::size_t>(z)][static_cast<std::size_t>(i)];
            b.target = all && zone_ == z && index_[z] == i ? 1.0f : 0.0f;
            b.update(dt, 14.0f, 0.55f);
        }
    for (int i = 0; i < static_cast<int>(zoom_.size()); ++i)
    {
        zoom_[static_cast<std::size_t>(i)].target = all && zone_ == kRooms && index_[kRooms] == i ? 1.0f : 0.0f;
        zoom_[static_cast<std::size_t>(i)].update(dt, 3.2f);
    }

    // The tab bar: labels grow when focused, and the lens follows its own rules.
    for (int i = 0; i < static_cast<int>(HomeTab::count); ++i)
    {
        const bool focused = zone_ == kChips && index_[kChips] == i;
        tab_zoom_[static_cast<std::size_t>(i)].target = focused ? 1.08f : 1.0f;
        tab_zoom_[static_cast<std::size_t>(i)].update(dt, 15.0f, 0.45f);
        tab_lit_[static_cast<std::size_t>(i)].target = focused || i == static_cast<int>(tab_) ? 1.0f : 0.0f;
        tab_lit_[static_cast<std::size_t>(i)].update(dt, 12.0f);
    }
    {
        const int want = zone_ == kChips ? index_[kChips] : static_cast<int>(tab_);
        const bool lifted = zone_ == kChips && want != static_cast<int>(tab_);
        const Rect chip = chip_rect(s, want);
        if (!lens_.placed)
            lens_.snap(chip.x, chip.x + chip.w);
        else if (want != lens_tab_ || lifted != lens_lifted_)
            lens_.aim(chip.x, chip.x + chip.w, lifted);
        else
        {
            lens_.left.target = chip.x; // the same tab, resized (a new mention count)
            lens_.right.target = chip.x + chip.w;
        }
        lens_tab_ = want;
        lens_lifted_ = lifted;
        lens_.update(dt);
    }

    // The ring hides while the lens shows the focus; coming back down it appears at once.
    ring_alpha_.target = zone_ == kChips ? 0.0f : 1.0f;
    ring_alpha_.update(dt, 18.0f);
    if (was_zone == kChips && zone_ != kChips)
        ring_jump_ = true;
    if (zone_ != kChips)
    {
        float radius = kCardRadius + 4.0f;
        Rect t;
        if (tab_ != HomeTab::all)
        {
            t = tab_focus_rect(s);
            radius = tab_ == HomeTab::mentions ? 20.0f : kCardRadius + 4.0f;
        }
        else
            t = ring_target(s, radius);
        focus_.to(t, radius, !placed_ || ring_jump_);
        ring_jump_ = false;
    }
    focus_.update(dt);
    placed_ = true;
}

// ---- drawing -----------------------------------------------------------------

void Home::draw_tabs(const discord::Snapshot &s, DrawList &list) const
{
    const Rect first = chip_rect(s, 0);
    const Rect last = chip_rect(s, static_cast<int>(HomeTab::count) - 1);
    const Rect bar{first.x - kBarInset, kBarY, last.x + last.w - first.x + 2.0f * kBarInset, kBarH};
    const float br = kBarH * 0.5f;
    const float hot = 1.0f - std::clamp(ring_alpha_.value, 0.0f, 1.0f); // the focus is in the bar

    // A dark glass slab: the blurred world, the top scrim's darkness it sits in, a faint
    // white sheen, and a hairline rim lit from the top left.
    list.shadow({bar.x, bar.y + 14.0f, bar.w, bar.h}, br, 18.0f, Color::rgb(0, 0.38f));
    if (look().glass != 0)
        list.glass(look().glass, bar, br, kWhite);
    list.rounded_rect(bar, br, kScrim.with_alpha(0.55f));
    list.gradient_rect(bar, br, kWhite.with_alpha(0.08f + 0.03f * hot), kWhite.with_alpha(0.02f + 0.01f * hot));
    {
        const float cx = bar.cx(), cy = bar.cy();
        const float dx = 0.342f, dy = 0.940f; // 160 degrees
        const float len = std::fabs(bar.w * dx) + std::fabs(bar.h * dy);
        const float stops[4] = {0.42f + 0.2f * hot, 0.06f + 0.04f * hot, 0.03f + 0.02f * hot, 0.22f + 0.12f * hot};
        stroke_rounded(list, bar, br, 1.5f, [&](float x, float y) {
            const float t = std::clamp(((x - cx) * dx + (y - cy) * dy) / len + 0.5f, 0.0f, 1.0f);
            float a;
            if (t < 0.35f)
                a = stops[0] + (stops[1] - stops[0]) * t / 0.35f;
            else if (t < 0.62f)
                a = stops[1] + (stops[2] - stops[1]) * (t - 0.35f) / 0.27f;
            else
                a = stops[2] + (stops[3] - stops[2]) * (t - 0.62f) / 0.38f;
            return kWhite.with_alpha(a);
        });
    }

    // The lens: its edges, the lift and the squish.
    const float up = std::max(0.0f, lens_.up.value);
    const float w0 = std::max(40.0f, lens_.right.value - lens_.left.value);
    const float lw = w0 + up * 30.0f, lh = kTabH + up * 44.0f;
    const float sy = lens_.squash.value, sx = 1.0f + (1.0f - sy) * 0.6f;
    const float lcx = lens_.left.value - up * 15.0f + lw * 0.5f;
    const float lcy = kTabY - up * 22.0f + lh * 0.5f;
    const Rect lens{lcx - lw * sx * 0.5f, lcy - lh * sy * 0.5f, lw * sx, lh * sy};
    const float lr = std::min(lens.w, lens.h) * 0.5f;

    // At rest: a quiet frosted pill under the labels.
    const float rest = std::clamp(1.0f - up * 1.6f, 0.0f, 1.0f);
    if (rest > 0.01f)
    {
        list.push_opacity(rest);
        list.gradient_rect(lens, lr, kWhite.with_alpha(0.12f + 0.06f * hot), kWhite.with_alpha(0.05f + 0.02f * hot));
        const float top = lens.y, span = lens.h;
        stroke_rounded(list, lens, lr, 1.0f + 0.5f * hot, [&](float, float y) {
            const float t = std::clamp((y - top) / span, 0.0f, 1.0f);
            const float edge = 0.07f + 0.15f * hot, crest = 0.18f + 0.22f * hot;
            return kWhite.with_alpha(t < 0.2f ? crest + (edge - crest) * t / 0.2f : edge);
        });
        list.pop_opacity();
    }

    // The labels, a little larger when focused.
    for (int i = 0; i < static_cast<int>(HomeTab::count); ++i)
    {
        const Rect c = chip_rect(s, i);
        const float z = tab_zoom_[static_cast<std::size_t>(i)].value;
        const Color ink = gfx::mix(kTabDim, kWhite, std::clamp(tab_lit_[static_cast<std::size_t>(i)].value, 0.0f, 1.0f));
        list.push_transform(z, c.cx(), c.cy(), 0.0f, 0.0f);
        const float tw = ui::text(list, ink_.fonts.display, kTabNames[i], c.x + 30.0f, centred(c.cy(), kTabText), kTabText, ink);
        if (i == static_cast<int>(HomeTab::mentions) && s.mention_count > 0)
            coral_badge(list, ink_, s.mention_count, c.x + 30.0f + tw + 12.0f + badge_width(ink_, s.mention_count), c.cy());
        list.pop_transform();
    }

    // Lifted: a big clear bubble over the labels, a thin bright rim and no glow.
    const float lifted = std::min(1.0f, up * 1.4f);
    if (lifted > 0.01f)
    {
        list.push_opacity(lifted);
        list.bordered_rect({lens.x - 2.0f, lens.y + 6.0f, lens.w + 4.0f, lens.h + 4.0f}, lr + 2.0f, Color::rgb(0, 0.0f),
                           7.0f, Color::rgb(0, 0.12f));
        list.rounded_rect(lens, lr, kWhite.with_alpha(0.04f));
        list.gradient_rect({lens.x, lens.y, lens.w, lens.h * 0.45f}, lr, kWhite.with_alpha(0.07f), kWhite.with_alpha(0.0f));
        list.gradient_rect({lens.x, lens.y + lens.h * 0.45f, lens.w, lens.h * 0.55f}, lr, Color::rgb(0, 0.0f),
                           Color::rgb(0, 0.12f));
        list.bordered_rect(lens, lr, Color::rgb(0, 0.0f), lens.h * 0.16f, kWhite.with_alpha(0.045f));
        list.bordered_rect(lens, lr, Color::rgb(0, 0.0f), lens.h * 0.07f, kWhite.with_alpha(0.06f));
        // The rim: a turning sheen whose bright side follows the lens along the bar.
        const float p = (lens_.left.value + w0 * 0.5f - bar.x) / std::max(1.0f, bar.w);
        const float start = (150.0f + p * 140.0f) * 3.14159265f / 180.0f;
        const float cx = lens.cx(), cy = lens.cy();
        stroke_rounded(list, lens, lr, 1.5f, [&](float x, float y) {
            float t = (std::atan2(x - cx, -(y - cy)) - start) / 6.2831853f;
            t -= std::floor(t);
            const float at[5] = {0.0f, 0.2f, 0.5f, 0.72f, 1.0f};
            const float a[5] = {0.9f, 0.1f, 0.55f, 0.08f, 0.9f};
            int k = 0;
            while (k < 3 && t > at[k + 1])
                ++k;
            return kWhite.with_alpha(a[k] + (a[k + 1] - a[k]) * (t - at[k]) / (at[k + 1] - at[k]));
        });
        const float top = lens.y, span = lens.h;
        stroke_rounded(list, lens.inset(1.5f), lr - 1.5f, 1.5f, [&](float, float y) {
            const float t = std::clamp((y - top) / span, 0.0f, 1.0f);
            return kWhite.with_alpha(t < 0.25f ? 0.45f - 0.6f * t : t > 0.8f ? 0.18f : 0.28f);
        });
        list.pop_opacity();
    }
}

void Home::draw_header(const discord::Snapshot &s, DrawList &list) const
{
    ui::text(list, ink_.fonts.display, "Home", kSide, centred(kHeadCy, kHomeTitle), kHomeTitle, kInk,
             gfx::Align::left, -1.6f);
    draw_tabs(s, list);

    // Right to left: your face, the clock, the call while you are in one.
    float right = kRight;
    {
        const float r = 32.0f, cx = right - r;
        art_circle(list, ink_, s.me.art, initial(s.me.name), cx, kHeadCy, r, s.me.avatar_url);
        const float dot = r * 0.26f;
        const Color c = s.me.presence == discord::Presence::idle  ? kIdle
                        : s.me.presence == discord::Presence::dnd ? kDnd
                                                                  : kOnline;
        list.circle(cx + r - dot, kHeadCy + r - dot, dot, kDot);
        list.circle(cx + r - dot, kHeadCy + r - dot, dot - 2.9f, c);
        right -= 2.0f * r + 26.0f;
    }
    right -= ui::text(list, ink_.fonts.display, clock_text(s.now_ms, s.utc_offset_minutes), right,
                      centred(kHeadCy, 28.0f), 28.0f, Color::rgb(0xdfe2e8), gfx::Align::right) +
             26.0f;
    if (s.voice.active())
    {
        const std::string name = fit(ink_.fonts.display, s.voice.room_name.empty() ? "Voice" : s.voice.room_name, 22.0f, 320.0f);
        const std::string when = s.voice.since_ms > 0 ? call_time(s.now_ms - s.voice.since_ms) : std::string();
        const float name_w = ink_.fonts.display.measure(name, 22.0f);
        const float when_w = when.empty() ? 0.0f : ink_.fonts.display.measure(when, 22.0f) + 14.0f;
        const float w = 24.0f + 18.0f + 14.0f + name_w + when_w + 24.0f;
        const Rect chip{right - w, kHeadCy - 30.0f, w, 60.0f};
        glass_panel(list, chip, 30.0f, kCardTint);
        talk_bars(list, chip.x + 24.0f, kHeadCy + 8.0f, 16.0f, 4.0f, 3.0f, kVoiceInk);
        ui::text(list, ink_.fonts.display, name, chip.x + 56.0f, centred(kHeadCy, 22.0f), 22.0f, kVoiceInk);
        if (!when.empty())
            ui::text(list, ink_.fonts.display, when, chip.x + 56.0f + name_w + 14.0f, centred(kHeadCy, 22.0f), 22.0f, kSoft);
        right -= w + 16.0f;
    }
    const float overlay_w = overlay_pill(list, ink_, s, right, kHeadCy - 30.0f, 60.0f);
    right -= overlay_w + (overlay_w > 0.0f ? 16.0f : 0.0f);
    headset_badge(list, ink_, s.bt, right, kHeadCy - 30.0f, 60.0f, badge_open_, time_);
}

void Home::draw_headings(const discord::Snapshot &s, DrawList &list) const
{
    auto heading = [&](int zone, const char *title, const std::string &count, bool hot) {
        const float y = baseline(screen_y(zone, band(s, zone).top), 30.0f);
        const float w = ui::text(list, ink_.fonts.display, title, kSide, y, 30.0f, kInk, gfx::Align::left, -0.2f);
        if (!count.empty())
            ui::text(list, ink_.fonts.semibold, count, kSide + w + 12.0f, y, 26.0f, hot ? kCoral : kSoft);
    };
    const int rooms = static_cast<int>(s.live_rooms.size());
    heading(kRooms, "Live now", rooms > 0 ? std::to_string(rooms) + (rooms == 1 ? " room" : " rooms") : std::string(),
            false);
    heading(kFriends, "Friends", std::to_string(s.friends_online) + " online", false);
    heading(kRecent, "Recent conversations", s.unread_total > 0 ? std::to_string(s.unread_total) + " unread" : std::string(),
            true);
}

void Home::draw_rooms(const discord::Snapshot &s, DrawList &list, int pass) const
{
    const bool here = zone_ == kRooms && tab_ == HomeTab::all;
    if (s.live_rooms.empty())
    {
        if (pass != (here ? 1 : 0))
            return;
        Rect r = item_rect(s, kRooms, 0);
        r.y = screen_y(kRooms, r.y);
        glass_panel(list, r, kCardR, kCardTint);
        ui::text(list, ink_.fonts.display, "No one is in voice right now", r.x + 52.0f, r.cy() - 8.0f, 34.0f, kInk);
        ui::text(list, ink_.fonts.regular, "Rooms with people in them show up here.", r.x + 52.0f, r.cy() + 36.0f, 25.0f,
                 kSoft);
        return;
    }
    const int n = static_cast<int>(s.live_rooms.size());
    for (int i = 0; i < n; ++i)
    {
        const bool focused = here && index_[kRooms] == i;
        if ((pass == 1) != focused)
            continue;
        Rect r = item_rect(s, kRooms, i);
        r.y = screen_y(kRooms, r.y);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Room &room = s.live_rooms[static_cast<std::size_t>(i)];
        const float lift = i < static_cast<int>(lift_[kRooms].size()) ? lift_[kRooms][static_cast<std::size_t>(i)].value : 0.0f;
        const float zoom = i < static_cast<int>(zoom_.size()) ? zoom_[static_cast<std::size_t>(i)].value : 0.0f;
        const bool big = i == 0;

        list.push_transform(1.0f + 0.025f * lift, r.cx(), r.cy(), 0.0f, 0.0f);
        list.shadow({r.x, r.y + 20.0f + 14.0f * lift, r.w, r.h}, kCardR, 25.0f + 20.0f * lift,
                    Color::rgb(0, 0.35f + 0.25f * lift));
        room_picture(list, ink_, room.art, r, 1.03f + 0.09f * zoom, 18.0f * zoom);
        // Darker on the left for the words, and at the bottom.
        list.gradient_rect_h({r.x, r.y, r.w * 0.72f, r.h}, kCardR, kShade.with_alpha(0.9f), kShade.with_alpha(0.0f));
        list.gradient_rect_h({r.x, r.y, r.w * 0.42f, r.h}, kCardR, kShade.with_alpha(0.2f), kShade.with_alpha(0.0f));
        list.gradient_rect({r.x, r.y + r.h * 0.45f, r.w, r.h * 0.55f}, kCardR, kShade.with_alpha(0.0f),
                           kShade.with_alpha(0.7f));

        const std::string sub = room.guild_name + " · " + std::to_string(room.member_count) + " in voice";
        if (big)
        {
            const float b = r.y + r.h;
            float join_w = 0.0f;
            {
                const float tw = ink_.fonts.display.measure("Join", 26.0f);
                join_w = 32.0f + 28.0f + 12.0f + tw + 32.0f;
                const Rect join{r.x + r.w - 46.0f - join_w, b - 46.0f - 66.0f, join_w, 66.0f};
                const Color fill = gfx::mix(kWhite.with_alpha(0.16f), kWhite, std::clamp(lift, 0.0f, 1.0f));
                const Color ink = gfx::mix(kWhite, Color::rgb(0x14151a), std::clamp(lift, 0.0f, 1.0f));
                list.push_transform(1.0f + 0.06f * lift, join.cx(), join.cy(), 0.0f, 0.0f);
                list.rounded_rect(join, 33.0f, fill);
                headphones(list, join.x + 32.0f + 14.0f, join.cy(), 28.0f, ink, false);
                ui::text(list, ink_.fonts.display, "Join", join.x + 72.0f, centred(join.cy(), 26.0f), 26.0f, ink);
                list.pop_transform();
            }
            voice_tag(list, ink_, r.x + 52.0f, b - 306.8f, 40.0f, 19.0f, 16.0f);
            ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room.name, 66.0f, r.w - 104.0f), r.x + 52.0f,
                     b - 192.4f, 66.0f, kInk, gfx::Align::left, -1.8f);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, sub, 26.0f, r.w - 150.0f - join_w),
                     r.x + 52.0f, b - 145.2f, 26.0f, Color::rgb(0xd6d9e0));
            face_stack(list, ink_, s, room, r.x + 52.0f, b - 46.0f - 34.0f, 60.0f, 4.0f, 14.0f, 6);
        }
        else
        {
            const float b = r.y + r.h;
            voice_tag(list, ink_, r.x + 34.0f, r.y + 26.0f, 34.0f, 16.0f, 14.0f);
            const int faces = std::min<int>(4, static_cast<int>(room.member_ids.size())) +
                              (room.member_count > std::min<int>(4, static_cast<int>(room.member_ids.size())) ? 1 : 0);
            const float stack_w = 14.0f + 38.0f * static_cast<float>(faces);
            face_stack(list, ink_, s, room, r.x + r.w - 28.0f - stack_w + 2.0f, b - 28.0f - 25.0f, 44.0f, 3.0f, 12.0f, 4);
            const float words = r.w - 68.0f - stack_w - 16.0f;
            ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room.name, 36.0f, words), r.x + 34.0f, b - 71.7f,
                     36.0f, kInk, gfx::Align::left, -0.6f);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, sub, 21.0f, words), r.x + 34.0f, b - 35.4f, 21.0f,
                     Color::rgb(0xd6d9e0));
        }
        list.pop_transform();
    }
}

void Home::draw_friends(const discord::Snapshot &s, DrawList &list, int pass) const
{
    const bool here = zone_ == kFriends && tab_ == HomeTab::all;
    const std::vector<const discord::User *> people = ordered_friends(s);
    const float row = screen_y(kFriends, band(s, kFriends).row);
    if (people.empty())
    {
        if (pass == 0)
            ui::text(list, ink_.fonts.regular,
                     s.friends.empty() ? "Friends you add on Discord show up here." : "None of your friends are online.",
                     kSide, row + 80.0f, 25.0f, kSoft);
        return;
    }
    const int shown = std::min<int>(kFriendsShown, static_cast<int>(people.size()));
    for (int i = 0; i < row_count(s, kFriends); ++i)
    {
        const bool focused = here && index_[kFriends] == i;
        if ((pass == 1) != focused)
            continue;
        const Rect raw = item_rect(s, kFriends, i);
        if (raw.x > 1920.0f || raw.x + raw.w < 0.0f)
            continue;
        const float lift = i < static_cast<int>(lift_[kFriends].size()) ? lift_[kFriends][static_cast<std::size_t>(i)].value : 0.0f;
        const float y = row - 8.0f * lift;
        const float cx = raw.cx(), cy = y + 8.0f + kFaceR;
        const float rr = kFaceR * (1.0f + 0.08f * lift);
        if (i >= shown) // +N
        {
            glass_panel(list, {cx - rr, cy - rr, rr * 2.0f, rr * 2.0f}, rr, kCardTint);
            ui::text(list, ink_.fonts.display, "+" + std::to_string(s.friends_online - shown), cx, centred(cy, 38.0f), 38.0f,
                     kInk, gfx::Align::center);
            ui::text(list, ink_.fonts.display, "More", cx, y + 185.3f, 27.0f, kInk, gfx::Align::center);
            continue;
        }
        const discord::User &u = *people[static_cast<std::size_t>(i)];
        list.shadow({cx - rr, cy - rr + 14.0f, rr * 2.0f, rr * 2.0f}, rr, 17.0f, Color::rgb(0, 0.4f));
        art_circle(list, ink_, u.art, initial(u.name), cx, cy, rr, u.avatar_url);
        const float dot = rr * 0.26f;
        const Color c = u.presence == discord::Presence::idle  ? kIdle
                        : u.presence == discord::Presence::dnd ? kDnd
                                                               : kOnline;
        list.circle(cx + rr - dot, cy + rr - dot, dot, kDot);
        list.circle(cx + rr - dot, cy + rr - dot, dot - rr * 0.09f, c);
        ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, u.name, 27.0f, kFriendW), cx, y + 185.3f, 27.0f, kInk,
                 gfx::Align::center);
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, doing(u), 20.0f, kFriendW), cx, y + 229.0f, 20.0f,
                 gfx::mix(kSoft, Color::rgb(0xeceef2), std::clamp(lift, 0.0f, 1.0f)), gfx::Align::center);
    }
}

void Home::draw_recent(const discord::Snapshot &s, DrawList &list, int pass) const
{
    const bool here = zone_ == kRecent && tab_ == HomeTab::all;
    if (s.recent.empty())
    {
        if (pass == 0)
            ui::text(list, ink_.fonts.regular, "Conversations you have show up here.", kSide,
                     screen_y(kRecent, band(s, kRecent).row) + 60.0f, 25.0f, kSoft);
        return;
    }
    for (int i = 0; i < static_cast<int>(s.recent.size()); ++i)
    {
        const bool focused = here && index_[kRecent] == i;
        if ((pass == 1) != focused)
            continue;
        Rect r = item_rect(s, kRecent, i);
        r.y = screen_y(kRecent, r.y);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Conversation &c = s.recent[static_cast<std::size_t>(i)];
        const float lift = i < static_cast<int>(lift_[kRecent].size()) ? lift_[kRecent][static_cast<std::size_t>(i)].value : 0.0f;
        list.push_transform(1.0f + 0.04f * lift, r.cx(), r.cy(), 0.0f, 0.0f);
        glass_panel(list, r, kConvR, gfx::mix(kCardTint, kCardTintHot, std::clamp(lift, 0.0f, 1.0f)));
        const float icx = r.x + 26.0f + 34.0f, icy = r.cy();
        const discord::User *person = c.guild_id.empty() ? discord::find_user(s, c.user_id) : nullptr;
        if (person)
            art_circle(list, ink_, person->art, initial(person->name), icx, icy, 34.0f, person->avatar_url);
        else if (c.mention)
        {
            list.circle(icx, icy, 34.0f, kCoral.with_alpha(0.18f));
            ui::text(list, ink_.fonts.display, "@", icx, centred(icy, 32.0f) - 2.0f, 32.0f, Color::rgb(0xffc0ad),
                     gfx::Align::center);
        }
        else
        {
            list.circle(icx, icy, 34.0f, kWhite.with_alpha(0.08f));
            hash_icon(list, icx, icy, 34.0f, Color::rgb(0xcfd3db));
        }
        float right = r.x + r.w - 26.0f;
        if (c.unread > 0)
        {
            coral_badge(list, ink_, c.unread, right, r.cy());
            right -= badge_width(ink_, c.unread) + 20.0f;
        }
        const float tx = r.x + 114.0f;
        const std::string when = short_ago(s.now_ms, c.time_ms);
        const float when_w = ink_.fonts.regular.measure(when, 18.0f);
        ui::text(list, ink_.fonts.regular, when, right, r.cy() - 9.1f, 18.0f, kFaintInk, gfx::Align::right);
        ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, c.title, 25.0f, right - tx - when_w - 10.0f), tx,
                 r.cy() - 9.1f, 25.0f, kInk);
        std::string preview = c.preview;
        if (const discord::Guild *g = c.guild_id.empty() ? nullptr : discord::find_guild(s, c.guild_id))
            preview = g->name + " · " + preview;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, preview, 21.0f, right - tx), tx, r.cy() + 27.0f, 21.0f,
                 kSoft);
        list.pop_transform();
    }
}

void Home::draw_scrims(DrawList &list) const
{
    list.gradient_rect({0.0f, 0.0f, 1920.0f, 126.5f}, 0.0f, kScrim.with_alpha(0.85f), kScrim.with_alpha(0.5f));
    list.gradient_rect({0.0f, 126.5f, 1920.0f, 103.5f}, 0.0f, kScrim.with_alpha(0.5f), kScrim.with_alpha(0.0f));
    list.gradient_rect({0.0f, 880.0f, 1920.0f, 200.0f}, 0.0f, kScrim.with_alpha(0.0f), kScrim.with_alpha(0.9f));
}

void Home::draw(const discord::Snapshot &s, DrawList &list) const
{
    // The world behind is the app's (screens/ambient.hpp); the page goes over it.
    const bool all = shown_ == HomeTab::all;
    list.push_opacity(body_alpha_);
    if (all)
    {
        draw_headings(s, list);
        draw_rooms(s, list, 0);
        draw_friends(s, list, 0);
        draw_recent(s, list, 0);
    }
    else
        draw_tab(s, list);
    list.pop_opacity();
    draw_scrims(list);
    draw_header(s, list);

    const float ring = std::clamp(ring_alpha_.value, 0.0f, 1.0f);
    if (all && tab_ == HomeTab::all)
    {
        if (zone_ != kChips)
        {
            // The ring's light, then the focused item over it (with its share of the
            // scrims), so the light only shows around it.
            focus_glow(list, focus_.rect(), focus_.radius, ring * body_alpha_ * (look().motion ? 1.0f : 0.8f));
            list.push_opacity(body_alpha_);
            draw_rooms(s, list, 1);
            draw_friends(s, list, 1);
            draw_recent(s, list, 1);
            list.pop_opacity();
            Rect box = item_rect(s, zone_, index_[zone_]);
            box.y = screen_y(zone_, box.y);
            list.push_clip(box.inset(-24.0f));
            draw_scrims(list);
            list.pop_clip();
        }
        focus_outline(list, focus_.rect(), focus_.radius, ring);
    }
    else if (zone_ != kChips)
        focus_outline(list, focus_.rect(), focus_.radius, ring * body_alpha_);

    ui::Hint hints[5] = {
        {ui::Button::cross, "Select"},
        {ui::Button::circle, "Quit"},
        {ui::Button::l1, "Tabs", ui::Button::r1},
        {ui::Button::options, "Settings"},
    };
    int count = 4;
    if (s.voice.active())
        hints[count++] = {ui::Button::square, "Voice"};
    ui::HintLayout layout;
    layout.size = 38.0f;
    layout.text_size = 24.0f;
    layout.cy = 1080.0f - 32.0f - 19.0f;
    layout.item_gap = 40.0f;
    layout.font = &ink_.fonts.semibold;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, count, kRight, true, layout);
}

} // namespace screens
