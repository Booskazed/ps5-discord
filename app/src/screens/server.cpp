// ps5-discord - A server's own page, between the Servers tab and its chat.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - its banner (or invite splash, else art), with its icon, name and size, the voice pill,
//     and friends of ours in one of its voice rooms;
//   - Voice rooms: who is in each, and Cross joins one;
//   - Text channels: by latest activity, with unread counts and the last line
//     when its history is already loaded;
//   - beside them Latest messages: the newest unread mention, then what Dcord has of all text
//     channels, new ones as they come in. It loads none itself: opened chats, their server's
//     news, and mentions.
// Up/Down/Left/Right move between them as they lie, Cross opens a channel or joins a room.

#include "discord/pictures.hpp"
#include "screens/server.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "screens/style.hpp"
#include "ui/glyphs.hpp"
#include "core/i18n.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

constexpr float kRight = 1920.0f - kMargin;
constexpr float kRowWidth = kRight - kMargin;
constexpr float kGap = 22.0f;

constexpr Rect kBanner{kMargin, 36.0f, kRowWidth, 180.0f};
constexpr float kInset = 26.0f;
constexpr float kIconR = 50.0f;
constexpr Rect kNowCard{kRight - kInset - 540.0f, kBanner.y + 38.0f, 540.0f, 104.0f};
constexpr float kLeftW = 1134.0f; // the rooms and channels
constexpr float kLeftEnd = kMargin + kLeftW + 12.0f; // with the focus outline
constexpr float kLabel = 274.0f;
constexpr float kRoomY = 296.0f;
constexpr float kRoomW = (kLeftW - kGap) / 2.0f;
constexpr float kRoomH = 132.0f;
constexpr float kChannelsLabel = 492.0f;
constexpr float kChannelY = 514.0f;
constexpr float kChannelGap = 16.0f;
constexpr float kChannelW = (kLeftW - kChannelGap) / 2.0f;
constexpr float kChannelH = 112.0f;
constexpr float kChannelView = 4.0f * (kChannelH + kChannelGap) - kChannelGap; // four rows, and a glimpse of the next
constexpr float kSideX = kMargin + kLeftW + 32.0f;
constexpr float kSideW = kRight - kSideX;
constexpr float kSidePad = 20.0f;
constexpr float kFaceCol = 72.0f;
constexpr float kSideText = 26.0f;
constexpr float kSideLine = 34.0f;
constexpr float kLiveH = 88.0f; // with one line of text
constexpr float kPinH = 104.0f;
constexpr float kPileStep = 11.0f; // the edges of the mentions under the pinned one
constexpr float kLiveEnd = 1000.0f; // the hints are below
constexpr float kHold = 0.4f; // seconds, to see that another message has the focus

} // namespace

void Server::open(const std::string &guild_id)
{
    if (guild_id != guild_id_)
    {
        index_ = {};
        for (hui::tween::Spring &s : scroll_)
            s.snap(0.0f);
        zone_ = left_ = kChannels;
    }
    if (zone_ == kPin || zone_ == kLive)
        zone_ = left_;
    side_ = kPin;
    index_[kLive] = 0;
    hold_ = 0.0f;
    focus_ = {};
    fresh_ = true;
    guild_id_ = guild_id;
}

int Server::text_lines(const discord::Message &m) const
{
    std::vector<discord::Emoji> emojis; // as pictures, not by name
    const std::string line = message_line(m, &emojis);
    return line.size() > 400 || ink_.fonts.regular.font->wrap(line, kSideText, kSideW - 2.0f * kSidePad - kFaceCol).size() > 1 ? 2 : 1;
}

Server::View Server::view(const discord::Snapshot &s) const
{
    View v;
    for (const discord::Guild &guild : s.guilds)
        if (guild.id == guild_id_)
            v.guild = &guild;
    if (!v.guild)
        return v;
    const discord::Guild &g = *v.guild;
    for (const discord::Channel &c : g.channels)
        if (c.kind != discord::ChannelKind::voice)
            v.channels.push_back(&c);
    std::stable_sort(v.channels.begin(), v.channels.end(), [](auto *a, auto *b) { return a->last_ms > b->last_ms; });
    for (const discord::Room &r : g.rooms)
        v.rooms.push_back(&r);
    std::stable_sort(v.rooms.begin(), v.rooms.end(), [](auto *a, auto *b) { return a->member_count > b->member_count; });

    for (const discord::Room &room : g.rooms)
    {
        const auto seats = s.seats.find(room.id);
        if (seats == s.seats.end() || (s.voice.active() && s.voice.channel_id == room.id)) // the pill has our own room
            continue;
        std::vector<const discord::User *> people;
        for (const discord::VoiceSeat &seat : seats->second)
            if (const discord::User *u = discord::find_user(s, seat.user_id); u && u->is_friend && u->id != s.me.id)
                people.push_back(u);
        if (people.size() > v.people.size())
            v.with = &room, v.people = std::move(people);
    }

    for (const discord::Mention &m : s.mentions)
    {
        const auto c = std::find_if(g.channels.begin(), g.channels.end(), [&](const auto &x) { return x.id == m.channel_id; });
        if (c == g.channels.end())
            continue;
        if (m.unread && ++v.pins && (!v.pin.message || m.time_ms > v.pin.message->time_ms))
            v.pin = {&m.message, &*c, true};
        if (c->kind != discord::ChannelKind::voice)
            v.live.push_back({&m.message, &*c, true});
    }
    // The latest messages: loaded channels from their history, the others from what came in meanwhile.
    for (const discord::Channel *c : v.channels)
        if (const auto it = s.messages.find(c->id); it != s.messages.end() && it->second)
        {
            const std::vector<discord::Message> &ms = *it->second;
            for (std::size_t i = ms.size(), n = 0; i > 0 && n < discord::kLiveMessages; --i)
                if (const discord::Message &m = ms[i - 1]; !m.pending && !m.failed)
                    v.live.push_back({&m, c, m.mentions_me}), ++n;
        }
    if (const auto it = s.live.find(g.id); it != s.live.end() && it->second)
        for (const discord::Message &m : *it->second)
            if (const auto c = std::find_if(v.channels.begin(), v.channels.end(), [&](auto *x) { return x->id == m.channel_id; });
                c != v.channels.end() && !s.messages.count(m.channel_id))
                v.live.push_back({&m, *c, m.mentions_me});
    std::stable_sort(v.live.begin(), v.live.end(), [](const Line &a, const Line &b) {
        const discord::Message &x = *a.message, &y = *b.message;
        return x.time_ms != y.time_ms ? x.time_ms > y.time_ms : x.id > y.id;
    });
    // A mention that is also among the messages: the mention's own copy came first and stays. The
    // history's may be from before an edit, and only knows mentions by name, not of a role or everyone.
    const auto same = [](const Line &a, const Line &b) { return a.message->id == b.message->id; };
    v.live.erase(std::unique(v.live.begin(), v.live.end(), same), v.live.end());
    if (v.pin.message) // not twice
        std::erase_if(v.live, [&](const Line &line) { return same(line, v.pin); });
    if (v.live.size() > discord::kLiveMessages)
        v.live.resize(discord::kLiveMessages);

    v.live_y = kRoomY;
    if (v.pin.message)
    {
        v.pin_h = kPinH + static_cast<float>(text_lines(*v.pin.message) - 1) * kSideLine;
        v.live_y += v.pin_h + static_cast<float>(std::min(v.pins - 1, 2)) * kPileStep + 14.0f;
    }
    v.tops.push_back(0.0f);
    for (const Line &line : v.live)
        v.tops.push_back(v.tops.back() + kLiveH + static_cast<float>(text_lines(*line.message) - 1) * kSideLine);
    return v;
}

int Server::View::count(int zone) const
{
    return static_cast<int>(zone == kNow     ? (with ? 1 : 0)
                            : zone == kRooms ? rooms.size()
                            : zone == kPin   ? (pin.message ? 1 : 0)
                            : zone == kLive  ? live.size()
                                             : channels.size());
}

std::string Server::View::id(int zone, int index) const
{
    if (index < 0 || index >= count(zone))
        return {};
    const std::size_t at = static_cast<std::size_t>(index);
    return zone == kNow     ? with->id
           : zone == kRooms ? rooms[at]->id
           : zone == kPin   ? pin.message->id
           : zone == kLive  ? live[at].message->id
                            : channels[at]->id;
}

Rect Server::item_rect(const View &v, int zone, int index) const
{
    const float scroll = scroll_[static_cast<std::size_t>(zone)].value;
    const std::size_t at = static_cast<std::size_t>(index);
    switch (zone)
    {
    case kNow:
        return kNowCard;
    case kPin:
        return {kSideX, kRoomY, kSideW, v.pin_h};
    case kLive:
        return {kSideX, v.live_y + v.tops[at] - scroll, kSideW, v.tops[at + 1] - v.tops[at]};
    case kRooms:
        return {kMargin + static_cast<float>(index) * (kRoomW + kGap) - scroll, kRoomY, kRoomW, kRoomH};
    default:
        return {kMargin + static_cast<float>(index % 2) * (kChannelW + kChannelGap),
                kChannelY + static_cast<float>(index / 2) * (kChannelH + kChannelGap) - scroll, kChannelW, kChannelH};
    }
}

bool Server::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    const View v = view(s);
    if (!v.guild || input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        return false; // also when the server is gone (left, or removed)
    }
    // The rows change order while people talk: the focus stays on what it was on. When that is
    // gone, or moves in this very frame, Cross does nothing: nobody has seen the new one focused.
    hold_ = std::max(0.0f, hold_ - dt);
    bool lost = false; // what had the focus is gone
    std::array<bool, kZones> gone{}, moved{};
    for (int z = 0; z < kZones; ++z)
    {
        const std::size_t at = static_cast<std::size_t>(z);
        int found = -1;
        for (int i = 0; i < v.count(z) && found < 0; ++i)
            if (v.id(z, i) == focus_[at])
                found = i;
        gone[at] = found < 0;
        moved[at] = z != kLive && found >= 0 && found != index_[at];
        lost = lost || (z == zone_ && found < 0);
        if (z >= kPin && z == zone_ && found < 0) // deleted, read, a newer mention, or it fell off the list
            hold_ = kHold;
        // New messages come in above. On the newest, the focus goes on to the next newest, which
        // slides in; on an older one it stays, and so does everything on screen.
        if (z == kLive && found >= 0)
        {
            hui::tween::Spring &scroll = scroll_[at];
            if (index_[at] == 0)
            {
                scroll.value += v.tops[static_cast<std::size_t>(found)];
                if (found > 0 && z == zone_)
                    hold_ = kHold;
                found = 0;
            }
            else
            {
                const float by = v.live_y + v.tops[static_cast<std::size_t>(found)] - place_;
                scroll.value += by;
                scroll.target += by;
            }
        }
        index_[at] = found >= 0 ? found : std::clamp(index_[at], 0, std::max(0, v.count(z) - 1));
    }
    const bool seen = !fresh_ && input.nav == Direction::none && !lost && (zone_ < kPin || hold_ <= 0.0f);
    const auto first = [&](std::initializer_list<int> zones) { // of these that has something; -1: none
        for (const int z : zones)
            if (v.count(z) > 0)
                return z;
        return -1;
    };
    if (v.count(zone_) == 0) // it is empty now
        zone_ = std::max(static_cast<int>(kNow), zone_ >= kPin ? first({kPin, kLive, kChannels, kRooms}) : first({kChannels, kRooms, kPin, kLive}));

    if (input.nav != Direction::none)
    {
        // Where that direction leads: another card of this zone, or another zone.
        int zone = zone_, to = index_[static_cast<std::size_t>(zone_)];
        const int n = v.count(zone_);
        const bool side = zone_ >= kPin;
        switch (input.nav)
        {
        case Direction::left:
            if (side)
                zone = first({left_, kChannels, kRooms});
            else if (zone_ == kNow)
                zone = first({kRooms, kChannels});
            else if (zone_ == kRooms ? to > 0 : to % 2 == 1)
                --to;
            else
                zone = -1;
            break;
        case Direction::right:
            if (side || zone_ == kNow)
                zone = -1;
            else if (to + 1 < n && (zone_ == kRooms || to % 2 == 0))
                ++to;
            else
                zone = first({side_, kPin, kLive});
            break;
        case Direction::up:
            if (zone_ == kChannels && to >= 2)
                to -= 2;
            else if (zone_ == kLive && to > 0)
                --to;
            else
                zone = zone_ == kChannels ? first({kRooms, kNow}) : zone_ == kLive ? first({kPin, kNow}) : zone_ == kNow ? -1 : first({kNow});
            break;
        default: // down
            if (zone_ == kChannels && to / 2 < (n - 1) / 2)
                to = std::min(to + 2, n - 1);
            else if (zone_ == kLive && to + 1 < n)
                ++to;
            else
                zone = zone_ == kNow ? first({kPin, kLive, kRooms, kChannels}) : zone_ == kRooms ? first({kChannels}) : zone_ == kPin ? first({kLive}) : -1;
            break;
        }
        if (zone < 0)
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        else
        {
            if (zone == kLive && zone != zone_) // still sliding there: at once, so that the one focused is seen
                moved[kLive] = true;
            if (zone == zone_)
                index_[static_cast<std::size_t>(zone_)] = to;
            zone_ = zone;
            feedback.play(hui::audio::Cue::focus);
        }
        if (zone_ >= kPin)
            side_ = zone_;
        else if (zone_ != kNow)
            left_ = zone_;
    }
    const int index = index_[static_cast<std::size_t>(zone_)];
    const int n = v.count(zone_);
    if (input.is_pressed(Action::confirm) && n > 0 && seen)
    {
        const std::size_t at = static_cast<std::size_t>(index);
        if (zone_ == kRooms || zone_ == kNow)
            room_ = v.id(zone_, index);
        else
        {
            open_ = zone_ == kChannels ? v.channels[at]->id : (zone_ == kPin ? v.pin : v.live[at]).channel->id;
            message_ = zone_ == kChannels ? std::string() : v.id(zone_, index);
        }
        feedback.play(hui::audio::Cue::open);
    }

    // All of it jumps when what had the focus is gone, and the messages when the mention above them
    // comes, goes or grows: gliding, the focus could be out of view while Cross already works.
    const bool jump = fresh_ || lost;
    const bool shifted = std::exchange(live_y_, v.live_y) != v.live_y;
    const bool reset = jump || input.nav != Direction::none; // of what holds the message being read in its place
    // Each zone scrolls to keep its focused card on screen, and back when it got shorter.
    for (int z = 0; z < kZones; ++z)
    {
        const std::size_t at = static_cast<std::size_t>(z);
        focus_[at] = v.id(z, index_[at]);
        if (z == kNow || z == kPin)
            continue;
        hui::tween::Spring &scroll = scroll_[at];
        const std::size_t i = static_cast<std::size_t>(index_[at]);
        float start = 0.0f, size = 0.0f, window = 0.0f, all = 0.0f; // the focused one, what is seen, and all of them
        if (z == kLive)
        {
            start = v.tops[i], size = v.live.empty() ? 0.0f : v.tops[i + 1] - start, window = kLiveEnd - v.live_y, all = v.tops.back();
            place_ = v.live_y + start;
        }
        else if (z == kRooms)
        {
            start = static_cast<float>(i) * (kRoomW + kGap), size = kRoomW, window = kLeftW;
            all = static_cast<float>(v.count(z)) * (kRoomW + kGap) - kGap;
        }
        else
        {
            start = static_cast<float>(i / 2) * (kChannelH + kChannelGap), size = kChannelH, window = kChannelView;
            all = static_cast<float>((v.count(z) + 1) / 2) * (kChannelH + kChannelGap) - kChannelGap;
        }
        scroll.target = std::clamp(scroll.target, std::max(0.0f, start + size - window), start);
        const float end = std::max(0.0f, all - window);
        // Old messages leave at the end: what is being read stays where it is, until the next press.
        if (z != kLive || reset)
            scroll.target = std::min(scroll.target, end);
        if (jump || gone[at] || moved[at] || (z == kLive ? shifted : scroll.value > end))
            scroll.snap(scroll.target);
        scroll.update(dt, 16.0f);
    }
    fresh_ = false;
    return true;
}

// Friends in a voice room, on the banner.
void Server::draw_friends(DrawList &list, const View &v) const
{
    if (!v.with)
        return;
    const Rect &r = kNowCard;
    const bool focused = zone_ == kNow;
    list.rounded_rect(r, 18.0f, kImageDisc.with_alpha(0.9f));
    constexpr float kFace = 24.0f, kFaceStep = 38.0f;
    const std::size_t faces = std::min<std::size_t>(v.people.size(), 3);
    for (std::size_t i = 0; i < faces; ++i)
    {
        discord::User face = *v.people[i];
        face.voice_room.clear();
        const float cx = r.x + 22.0f + kFace + static_cast<float>(i) * kFaceStep;
        list.circle(cx, r.cy(), kFace + 4.0f, kImageDisc);
        avatar(list, ink_, face, cx, r.cy(), kFace, false);
    }
    const char *label = T("Join");
    const float w = std::max(112.0f, ink_.fonts.semibold.measure(label, 24.0f) + 52.0f);
    const Rect join{r.x + r.w - 22.0f - w, r.cy() - 26.0f, w, 52.0f};
    list.rounded_rect(join, 26.0f, focused ? kAccent : kRaisedHigh);
    ui::text(list, ink_.fonts.semibold, label, join.cx(), join.cy() + 9.0f, 24.0f, focused ? kOnAccent : kText, gfx::Align::center);
    const float x = r.x + 22.0f + 2.0f * kFace + static_cast<float>(faces - 1) * kFaceStep + 18.0f;
    const float room = join.x - 16.0f - x;
    std::string names;
    for (const discord::User *u : v.people)
        names += (names.empty() ? "" : ", ") + u->name;
    const std::string in = " · " + Tn("{0} in room", "{0} in room", v.with->member_count);
    ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, names, 28.0f, room), x, r.y + 47.0f, 28.0f, kOnImage);
    ui::text(list, ink_.fonts.regular,
             fit(ink_.fonts.regular, fit(ink_.fonts.regular, v.with->name, 23.0f, room - ink_.fonts.regular.measure(in, 23.0f)) + in, 23.0f, room),
             x, r.y + 78.0f, 23.0f, kOnImageDim);
    if (focused)
        focus_outline(list, r, 22.0f, 1.0f);
}

// A message in the column at the side: who, where and when, and up to two lines of it.
void Server::draw_line(const discord::Snapshot &s, DrawList &list, const Line &line, const Rect &r, bool focused) const
{
    const discord::Message &m = *line.message;
    const discord::User face = face_of(s, m);
    const float top = r.cy() - (kLiveH + static_cast<float>(text_lines(m) - 1) * kSideLine) * 0.5f; // the text in the middle
    avatar(list, ink_, face, r.x + kSidePad + 26.0f, top + 44.0f, 26.0f, false);
    const float x = r.x + kSidePad + kFaceCol, right = r.x + r.w - kSidePad;
    const Color dim = line.mention || focused ? kTextSoft : kDim;
    const std::string when = ago(s.now_ms, m.time_ms);
    ui::text(list, ink_.fonts.regular, when, right, top + 37.0f, 21.0f, dim, gfx::Align::right);
    const float room = right - ink_.fonts.regular.measure(when, 21.0f) - 18.0f - x;
    const std::string name = fit(ink_.fonts.semibold, face.name, kSideText, room * 0.6f);
    ui::text(list, ink_.fonts.semibold, name, x, top + 37.0f, kSideText, kText);
    const float used = ink_.fonts.semibold.measure(name, kSideText) + 12.0f;
    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, "#" + line.channel->name, 22.0f, room - used), x + used,
             top + 37.0f, 22.0f, dim);
    std::vector<discord::Emoji> emojis;
    const std::string text = message_line(m, &emojis);
    marked_paragraph(list, ink_, text, emojis, x, top + 70.0f, kSideText, right - x, kSideLine, line.mention ? kText : kTextSoft, 2);
}

// The newest unread mention, and under it the newest messages of all text channels.
void Server::draw_side(const discord::Snapshot &s, DrawList &list, const View &v) const
{
    const int all = v.count(kPin) + v.count(kLive);
    row_label(list, ink_, kLabel, T("Latest messages"), all > 0 ? std::to_string(all) : std::string(), false, kSideX);
    if (all == 0)
    {
        ui::paragraph(list, ink_.fonts.regular, T("New messages from this server show up here."), kSideX, kRoomY + 34.0f,
                      kBodySize, kSideW, 36.0f, kDim, 3);
        return;
    }
    if (v.pin.message)
    {
        const Rect r = item_rect(v, kPin, 0);
        for (int i = std::min(v.pins - 1, 2); i > 0; --i) // more of them: their edges
        {
            const float in = 18.0f * static_cast<float>(i);
            const Rect under{r.x + in, r.y + 40.0f, r.w - 2.0f * in, r.h - 40.0f + kPileStep * static_cast<float>(i)};
            list.rounded_rect(under, 18.0f, kMentionDisc.with_alpha(i == 1 ? 0.75f : 0.45f));
        }
        card(list, r, 18.0f, kMentionTint);
        draw_line(s, list, v.pin, r, zone_ == kPin);
        if (zone_ == kPin)
            focus_outline(list, r, 22.0f, 1.0f);
    }
    // Clipped only while it scrolls under the mention: a row that is not all there is faint instead.
    list.push_clip({kSideX - 12.0f, v.live_y - 10.0f, kSideW + 24.0f, kLiveEnd - v.live_y + 20.0f});
    for (int i = 0; i < v.count(kLive); ++i)
    {
        const Rect r = item_rect(v, kLive, i);
        const float in = std::min(r.y + r.h, kLiveEnd) - std::max(r.y, v.live_y);
        if (in <= 0.0f)
            continue;
        const Line &line = v.live[static_cast<std::size_t>(i)];
        const auto plate_at = [&](int j) { return v.live[static_cast<std::size_t>(j)].mention || (zone_ == kLive && index_[kLive] == j); };
        const bool focused = zone_ == kLive && index_[kLive] == i;
        const float part = in / r.h;
        list.push_opacity(part * part);
        if (i > 0 && !plate_at(i) && !plate_at(i - 1))
            list.rounded_rect({r.x + kSidePad, r.y - 1.0f, r.w - 2.0f * kSidePad, 2.0f}, 1.0f, kRaisedHigh);
        const Rect plate{r.x, r.y + 3.0f, r.w, r.h - 6.0f};
        if (plate_at(i))
            list.rounded_rect(plate, 16.0f, line.mention ? kMentionTint : kRaisedHigh);
        draw_line(s, list, line, r, focused);
        if (focused)
            focus_outline(list, plate, 20.0f, 1.0f);
        list.pop_opacity();
    }
    list.pop_clip();
}

void Server::draw(const discord::Snapshot &s, DrawList &list) const
{
    const View v = view(s);
    const discord::Guild *g = v.guild;
    if (!g)
        return;
    const float cy = kBanner.cy();
    lift(list, kBanner, kCardRadius);
    // The list shows a small copy; across the whole page the large one takes over once it is here.
    std::string url = g->banner_url;
    if (const auto size = url.rfind("size="); size != std::string::npos)
    {
        const std::string large = url.substr(0, size) + "size=2048";
        if (ink_.art.remote && ink_.art.remote(large).texture)
            url = large;
    }
    scene(list, ink_, g->art, kBanner, kCardRadius, url);

    // Who it is, on the banner.
    const float icx = kBanner.x + kInset + kIconR;
    const float tx = icx + kIconR + 26.0f;
    const float cards = v.with ? kNowCard.x - 16.0f : kRight - kInset;
    std::string sub = Tn("{0} member", "{0} members", g->members, compact(g->members));
    if (g->unread > 0)
        sub += " · " + Tn("{0} mention", "{0} mentions", g->unread);
    text_veil(list, kBanner, kCardRadius,
              std::min(cards - kBanner.x, tx - kBanner.x + std::max(ink_.fonts.display.measure(g->name, 54.0f),
                                                                    ink_.fonts.regular.measure(sub, 26.0f))));
    const float title_w = cards - voice_dock(list, ink_, s, cy - 32.0f, 64.0f, cards) - 24.0f - tx;
    art_circle(list, ink_, g->art, initial(g->name), icx, cy, kIconR, g->icon_url);
    list.ring(icx, cy, kIconR + 3.0f, 3.0f, kImageDisc);
    const float title = fit_size(ink_.fonts.display, g->name, 54.0f, title_w);
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, g->name, title, title_w), tx, cy + 4.0f, title, kOnImage);
    const float small = fit_size(ink_.fonts.regular, sub, 26.0f, title_w);
    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, sub, small, title_w), tx, cy + 42.0f, small, kOnImageDim);
    draw_friends(list, v);

    // Voice rooms.
    row_label(list, ink_, kLabel, T("Voice rooms"), std::to_string(g->rooms.size()));
    if (g->rooms.empty())
        empty_note(list, ink_, {kMargin, kRoomY, kLeftW, kRoomH}, T("No voice rooms you can see"),
                   T("Rooms you can join show up here."));
    list.push_clip({0.0f, kRoomY - 14.0f, kLeftEnd, kRoomH + 40.0f});
    const std::vector<const discord::Room *> &rs = v.rooms;
    std::vector<discord::ArtIndex> shown; // many rooms share pieces: never two of the five in view
    for (int i = 0; i < static_cast<int>(rs.size()); ++i)
    {
        shown.push_back(discord::next_picture(rs[static_cast<std::size_t>(i)]->art, shown, 4, g->art));
        const Rect r = item_rect(v, kRooms, i);
        if (r.x > kLeftEnd || r.x + r.w < 0.0f)
            continue;
        const discord::Room &room = *rs[static_cast<std::size_t>(i)];
        const bool focused = zone_ == kRooms && index_[kRooms] == i;
        const bool empty = room.member_count == 0;
        if (empty)
            list.push_opacity(0.55f);
        lift(list, r, kCardRadius);
        scene(list, ink_, shown.back(), r, kCardRadius);
        const bool here = s.voice.active() && s.voice.channel_id == room.id;
        // At the right who is in it, or when it has the focus what Cross does.
        constexpr float kFace = 24.0f, kFaceStep = 38.0f;
        const char *label = here ? T("In call") : T("Join");
        float right = r.x + r.w - 22.0f;
        std::vector<discord::User> faces;
        if (!focused)
            for (const std::string &id : room.member_ids)
                if (const discord::User *u = faces.size() < 3 ? discord::find_user(s, id) : nullptr)
                    faces.push_back(*u);
        const int more = focused ? 0 : room.member_count - static_cast<int>(faces.size());
        const std::string rest = more > 0 ? "+" + std::to_string(more) : std::string();
        const float rest_w = rest.empty() ? 0.0f : ink_.fonts.semibold.measure(rest, 22.0f) + 14.0f;
        const float join_w = focused ? ink_.fonts.semibold.measure(label, 24.0f) + 52.0f : 0.0f;
        const float faces_w = faces.empty() ? 0.0f : 2.0f * kFace + static_cast<float>(faces.size() - 1) * kFaceStep;
        const float text_w = right - join_w - rest_w - faces_w - 18.0f - (r.x + 104.0f);
        const std::string name = fit(ink_.fonts.semibold, room.name, 30.0f, text_w);
        const std::string in = fit(ink_.fonts.regular, empty ? std::string(T("Empty")) : Tn("{0} in room", "{0} in room", room.member_count), 24.0f, text_w);
        text_veil(list, r, kCardRadius, r.w);
        list.circle(r.x + 56.0f, r.cy(), 32.0f, kImageDisc.with_alpha(0.8f));
        speaking_bars(list, r.x + 56.0f, r.cy(), 30.0f, empty ? kOnImageFaint : kOnImageAccent);
        ui::text(list, ink_.fonts.semibold, name, r.x + 104.0f, r.cy() - 4.0f, 30.0f, kOnImage);
        // Who is talking needs the voice connection itself.
        ui::text(list, ink_.fonts.regular, in, r.x + 104.0f, r.cy() + 30.0f, 24.0f, kOnImageDim);
        ui::text(list, ink_.fonts.semibold, rest, right, r.cy() + 8.0f, 22.0f, kOnImage, gfx::Align::right);
        right -= rest_w + faces_w;
        for (std::size_t j = 0; j < faces.size(); ++j)
        {
            const float cx = right + kFace + static_cast<float>(j) * kFaceStep;
            list.circle(cx, r.cy(), kFace + 4.0f, kImageDisc);
            faces[j].voice_room.clear();
            avatar(list, ink_, faces[j], cx, r.cy(), kFace, false);
        }
        if (empty)
            list.pop_opacity();
        if (focused)
        {
            // Cross joins the focused room; the room's own screen follows it.
            const Rect join{r.x + r.w - 22.0f - join_w, r.cy() - 27.0f, join_w, 54.0f};
            list.rounded_rect(join, 27.0f, kImageDisc.with_alpha(0.85f));
            ui::text(list, ink_.fonts.semibold, label, join.cx(), join.cy() + 9.0f, 24.0f, here ? kOnImageLive : kOnImage,
                     gfx::Align::center);
            focus_outline(list, r, kCardRadius + 4.0f, 1.0f);
        }
    }
    list.pop_clip();

    // Text channels.
    const std::vector<const discord::Channel *> &chans = v.channels;
    row_label(list, ink_, kChannelsLabel, T("Text channels"), std::to_string(chans.size()));
    list.push_clip({0.0f, kChannelY - 14.0f, kLeftEnd, 1080.0f - kChannelY + 14.0f});
    for (int i = 0; i < static_cast<int>(chans.size()); ++i)
    {
        const Rect r = item_rect(v, kChannels, i);
        if (r.y > 1080.0f || r.y + r.h < kChannelY - 14.0f)
            continue;
        const discord::Channel &c = *chans[static_cast<std::size_t>(i)];
        card(list, r, 16.0f, c.mentioned ? kMentionTint : kRaised);
        const float icx = r.x + 50.0f, icy = r.cy();
        list.circle(icx, icy, 30.0f, c.mentioned ? kMentionDisc : kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, c.mentioned ? "@" : "#", icx, icy + 13.0f, 36.0f, c.mentioned ? kAccentInk : kText,
                 gfx::Align::center);
        const float x = r.x + 98.0f;
        const std::string when = c.last_ms > 0 ? ago(s.now_ms, c.last_ms) : std::string();
        const float when_w = ink_.fonts.regular.measure(when, 22.0f);
        ui::text(list, ink_.fonts.regular, when, r.x + r.w - 20.0f, r.y + 43.0f, 22.0f, kDim, gfx::Align::right);
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, c.name, 27.0f, r.w - 98.0f - when_w - 32.0f), x,
                 r.y + 44.0f, 27.0f, c.has_unread || c.mentioned ? kText : kDim);
        // The last line when its history is loaded, else what the channel is for.
        std::string line = c.topic.empty() ? c.category : c.topic;
        if (const auto it = s.messages.find(c.id); it != s.messages.end() && it->second)
        {
            const std::vector<discord::Message> &ms = *it->second;
            const auto m = std::find_if(ms.rbegin(), ms.rend(), [](const auto &x) { return !x.pending && !x.failed; });
            if (m != ms.rend())
            {
                const discord::User *u = discord::find_user(s, m->author_id);
                line = (u ? u->name : m->author_name) + ": " + message_line(*m);
            }
        }
        for (char &ch : line)
            if (ch == '\n')
                ch = ' ';
        float badge_w = 0.0f;
        if (c.unread > 0)
            badge_w = count_badge(list, ink_, c.unread, r.x + r.w - 20.0f, r.y + 78.0f, 34.0f) + 12.0f;
        else if (c.has_unread)
        {
            list.circle(r.x + r.w - 30.0f, r.y + 78.0f, 6.0f, kText);
            badge_w = 28.0f;
        }
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 25.0f, r.w - 98.0f - 20.0f - badge_w), x,
                 r.y + 85.0f, 25.0f, kTextSoft);
        if (zone_ == kChannels && index_[kChannels] == i)
            focus_outline(list, r, 20.0f, 1.0f);
    }
    list.pop_clip();
    draw_side(s, list, v);

    ui::Hint hints[3] = {{ui::Button::cross, T("Select")}, {ui::Button::circle, T("Back")}};
    int count = 2;
    if (s.voice.active())
        hints[count++] = {ui::Button::square, T("Voice")};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, count, kRight, true, layout);
}

} // namespace screens
