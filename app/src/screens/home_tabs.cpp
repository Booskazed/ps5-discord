// ps5-discord - Home's Friends, Servers and Mentions tabs.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Framework frames 02-04. Each tab is a page of cards laid out in page
// coordinates; focus moves to the nearest card in the pressed direction and
// the page scrolls on a spring to keep it in view. Leaving the top of a page
// goes back to the tab chips.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "screens/home.hpp"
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
constexpr float kPageTop = 132.0f;    // below the header
constexpr float kPageBottom = 995.0f; // above the hints
constexpr float kSectionLabel = 58.0f;

// Friends tab.
constexpr int kFriendColumns = 4;
constexpr float kFriendW = (kRowWidth - (kFriendColumns - 1) * kGap) / kFriendColumns;
constexpr float kFriendH = 236.0f;
// Servers tab.
constexpr int kServerColumns = 3;
constexpr float kServerW = (kRowWidth - (kServerColumns - 1) * kGap) / kServerColumns;
constexpr float kServerH = 330.0f;
constexpr float kBannerH = 196.0f;
// Mentions tab.
constexpr float kMentionW = 680.0f; // the list; the one it is on is beside it
constexpr float kMentionH = 98.0f;
constexpr float kMentionGap = 8.0f;
constexpr Rect kReading{kMargin + kMentionW + 34.0f, kPageTop + 10.0f, kRowWidth - kMentionW - 34.0f, kPageBottom - kPageTop - 10.0f};
constexpr float kReadPad = 34.0f;
constexpr float kAroundText = 25.0f; // the messages around it
constexpr float kAroundLine = 33.0f;

enum class FriendGroup
{
    voice,
    online,
    away,
    offline, // last, so their DMs stay one Cross away
};

FriendGroup group_of(const discord::User &u)
{
    if (u.presence == discord::Presence::offline)
        return FriendGroup::offline;
    if (!u.voice_room.empty())
        return FriendGroup::voice;
    if (u.presence == discord::Presence::idle || u.presence == discord::Presence::dnd)
        return FriendGroup::away;
    return FriendGroup::online;
}

const char *group_name(FriendGroup g)
{
    switch (g)
    {
    case FriendGroup::voice:
        return T("In voice");
    case FriendGroup::online:
        return T("Online");
    case FriendGroup::away:
        return T("Away");
    case FriendGroup::offline:
        return T("Offline");
    }
    return "";
}

// Section headings of the Friends page: where each starts and how many it holds.
struct Section
{
    FriendGroup group;
    float y;
    int count;
};

std::vector<Section> friend_sections(const discord::Snapshot &s)
{
    std::vector<Section> out;
    float y = kPageTop + kSectionLabel;
    for (FriendGroup g : {FriendGroup::voice, FriendGroup::online, FriendGroup::away, FriendGroup::offline})
    {
        int count = 0;
        for (const discord::User &u : s.friends)
            if (u.is_friend && group_of(u) == g)
                ++count;
        if (count == 0)
            continue;
        out.push_back({g, y, count});
        const int rows = (count + kFriendColumns - 1) / kFriendColumns;
        y += rows * (kFriendH + kGap) + kSectionLabel + 18.0f;
    }
    return out;
}

void pill_button(DrawList &list, const Ink &ink, const Rect &r, const char *text, bool hot, bool voice_icon)
{
    list.rounded_rect(r, r.h * 0.5f, hot ? kAccent : kRaisedHigh);
    const Color ink_color = hot ? kOnAccent : kText;
    float tx = r.cx();
    if (voice_icon)
    {
        const float tw = ink.fonts.semibold.measure(text, 23.0f);
        speaking_bars(list, r.cx() - tw * 0.5f - 6.0f, r.cy(), 22.0f, ink_color);
        tx += 14.0f;
    }
    ui::text(list, ink.fonts.semibold, text, tx, r.cy() + 8.0f, 23.0f, ink_color, gfx::Align::center);
}

// Who is in the server's busiest voice room, in the corner of its picture.
void room_faces(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Room &room, float right, float y)
{
    constexpr float kFace = 21.0f, kStep = 34.0f, kH = 56.0f;
    std::vector<discord::User> faces;
    for (const std::string &id : room.member_ids)
        if (const discord::User *u = faces.size() < 3 ? discord::find_user(s, id) : nullptr)
            faces.push_back(*u);
    const int more = room.member_count - static_cast<int>(faces.size());
    const std::string rest = more > 0 ? "+" + std::to_string(more) : std::string();
    const float rest_w = rest.empty() ? 0.0f : ink.fonts.semibold.measure(rest, 22.0f) + 10.0f;
    const float w = 62.0f + kStep * static_cast<float>(faces.size()) + rest_w + 14.0f;
    list.rounded_rect({right - w, y, w, kH}, kH * 0.5f, kImageDisc.with_alpha(0.9f));
    speaking_bars(list, right - w + 34.0f, y + kH * 0.5f, 24.0f, kOnImageAccent);
    float x = right - w + 62.0f + kFace * 0.75f;
    for (discord::User &face : faces)
    {
        face.voice_room.clear();
        avatar(list, ink, face, x, y + kH * 0.5f, kFace, false);
        x += kStep;
    }
    if (!rest.empty())
        ui::text(list, ink.fonts.semibold, rest, right - 18.0f, y + kH * 0.5f + 8.0f, 22.0f, kOnImage, gfx::Align::right);
}

struct Place // where a channel is; both null for one we do not know
{
    const discord::Guild *guild = nullptr;
    const discord::Channel *channel = nullptr;
};

Place place_of(const discord::Snapshot &s, const std::string &channel_id)
{
    for (const discord::Guild &g : s.guilds)
        for (const discord::Channel &c : g.channels)
            if (c.id == channel_id)
                return {&g, &c};
    return {};
}

} // namespace

std::vector<Home::TabItem> Home::layout_tab(const discord::Snapshot &s) const
{
    std::vector<TabItem> items;
    switch (tab_)
    {
    case HomeTab::friends: {
        for (const Section &section : friend_sections(s))
        {
            int n = 0;
            for (int i = 0; i < static_cast<int>(s.friends.size()); ++i)
            {
                const discord::User &u = s.friends[static_cast<std::size_t>(i)];
                if (!u.is_friend || group_of(u) != section.group)
                    continue;
                const int col = n % kFriendColumns;
                const int row = n / kFriendColumns;
                items.push_back({{kMargin + col * (kFriendW + kGap), section.y + row * (kFriendH + kGap), kFriendW,
                                  kFriendH},
                                 i});
                ++n;
            }
        }
        break;
    }
    case HomeTab::servers:
        for (int i = 0; i < static_cast<int>(s.guilds.size()); ++i)
            items.push_back({{kMargin + (i % kServerColumns) * (kServerW + kGap),
                              kPageTop + 6.0f + (i / kServerColumns) * (kServerH + kGap), kServerW, kServerH},
                             i});
        break;
    case HomeTab::mentions:
        for (int i = 0; i < static_cast<int>(s.mentions.size()); ++i)
            items.push_back({{kMargin, kPageTop + kSectionLabel + i * (kMentionH + kMentionGap), kMentionW, kMentionH}, i});
        break;
    default:
        break;
    }
    return items;
}

Rect Home::tab_focus_rect(const discord::Snapshot &s) const
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    if (items.empty()) // nothing to focus on the page: stay on its chip
        return item_rect(s, kChips, t);
    Rect r = items[static_cast<std::size_t>(std::clamp(tab_focus_[t], 0, static_cast<int>(items.size()) - 1))].rect;
    r.y -= tab_scroll_[t].value;
    return r;
}

void Home::update_tab(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    int &focus = tab_focus_[t];
    bool lost = false; // the mention under the focus was not drawn with it yet: Cross waits until it is seen
    if (tab_ == HomeTab::mentions)
    {
        const auto it = std::find_if(s.mentions.begin(), s.mentions.end(), [&](const auto &m) { return m.message_id == mention_id_; });
        lost = it == s.mentions.end() || !placed_ || input.nav != Direction::none;
        if (it == s.mentions.end() || it - s.mentions.begin() != focus)
            placed_ = false; // the outline goes there at once, and so does the list
        if (it != s.mentions.end())
            focus = static_cast<int>(it - s.mentions.begin());
    }
    focus = std::clamp(focus, 0, std::max(0, static_cast<int>(items.size()) - 1));

    if (input.nav != Direction::none && !items.empty())
    {
        const Rect from = items[static_cast<std::size_t>(focus)].rect;
        int dx = 0, dy = 0;
        switch (input.nav)
        {
        case Direction::up:
            dy = -1;
            break;
        case Direction::down:
            dy = 1;
            break;
        case Direction::left:
            dx = -1;
            break;
        case Direction::right:
            dx = 1;
            break;
        default:
            break;
        }
        // Nearest item whose centre lies in the pressed direction; sideways
        // distance counts double so moves stay in their row or column.
        int best = -1;
        float best_score = 1e9f;
        for (int i = 0; i < static_cast<int>(items.size()); ++i)
        {
            const Rect &r = items[static_cast<std::size_t>(i)].rect;
            const float ddx = r.cx() - from.cx();
            const float ddy = r.cy() - from.cy();
            const float along = dx != 0 ? ddx * dx : ddy * dy;
            const float across = dx != 0 ? std::fabs(ddy) : std::fabs(ddx);
            if (along <= 1.0f)
                continue;
            const float score = along + 2.0f * across;
            if (score < best_score)
            {
                best_score = score;
                best = i;
            }
        }
        if (best >= 0)
        {
            focus = best;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(best % 6));
        }
        else if (dy < 0)
        {
            zone_ = kChips; // off the top of the page: back to the tabs
            feedback.play(hui::audio::Cue::focus, 0.96f);
        }
        else
        {
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
    }
    if (input.is_pressed(Action::confirm) && !items.empty() && !lost)
    {
        const int ref = items[static_cast<std::size_t>(focus)].ref;
        if (tab_ == HomeTab::mentions)
        {
            const discord::Mention &m = s.mentions[static_cast<std::size_t>(ref)];
            const discord::Guild *guild = place_of(s, m.channel_id).guild;
            open_ = HomeOpen{guild ? guild->id : std::string(), m.channel_id, {}, false, m.message_id};
        }
        else if (tab_ == HomeTab::servers)
        {
            // The server's own page: its rooms and channels.
            open_ = HomeOpen{s.guilds[static_cast<std::size_t>(ref)].id, {}, {}};
        }
        else if (tab_ == HomeTab::friends)
        {
            // Message: their DM, made first when there is none yet.
            const discord::User &u = s.friends[static_cast<std::size_t>(ref)];
            const auto dm = s.dm_by_user.find(u.id);
            open_ = HomeOpen{"", dm == s.dm_by_user.end() ? std::string() : dm->second, u.id};
        }
        feedback.play(open_ ? hui::audio::Cue::open : hui::audio::Cue::error);
    }

    // Keep the focused item between the header and the hints.
    hui::tween::Spring &scroll = tab_scroll_[t];
    float end = 0.0f;
    if (!items.empty())
    {
        const Rect r = items[static_cast<std::size_t>(focus)].rect;
        float target = scroll.target;
        if (r.y - target < kPageTop + 8.0f)
            target = r.y - kPageTop - 8.0f;
        if (r.y + r.h - target > kPageBottom)
            target = r.y + r.h - kPageBottom;
        scroll.target = target;
        end = std::max(0.0f, items.back().rect.y + items.back().rect.h - kPageBottom);
    }
    scroll.target = std::clamp(scroll.target, 0.0f, end);
    if (scroll.value > end) // the list got shorter: it goes there at once, and so does the outline
        placed_ = false;
    if (!placed_)
        scroll.snap(scroll.target);
    scroll.update(dt, 14.0f);
}

// The mentions, and the one the list is on in full beside them.
void Home::draw_mentions(const discord::Snapshot &s, DrawList &list, const std::vector<TabItem> &items) const
{
    const std::size_t t = static_cast<std::size_t>(HomeTab::mentions);
    const float scroll = tab_scroll_[t].value;
    const int at = std::clamp(tab_focus_[t], 0, static_cast<int>(items.size()) - 1);
    int unread = 0;
    for (const discord::Mention &m : s.mentions)
        unread += m.unread ? 1 : 0;
    row_label(list, ink_, kPageTop + kSectionLabel - 22.0f - scroll, T("Mentions"),
              unread > 0 ? Tn("{0} unread", "{0} unread", unread) : std::string(), true);
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        Rect r = items[i].rect;
        r.y -= scroll;
        if (r.y > 1080.0f || r.y + r.h < 0.0f)
            continue;
        const discord::Mention &m = s.mentions[i];
        const bool on = static_cast<int>(i) == at; // also from the tabs: it is what the page shows
        if (m.unread)
            card(list, r, 16.0f, kMentionTint);
        else if (on)
            list.rounded_rect(r, 16.0f, kRaisedHigh);
        const discord::User face = face_of(s, m.message);
        avatar(list, ink_, face, r.x + 50.0f, r.cy(), 28.0f, false);
        const float x = r.x + 96.0f, right = r.x + r.w - 20.0f;
        const Color dim = m.unread || on ? kTextSoft : kDim;
        const std::string when = ago(s.now_ms, m.time_ms);
        ui::text(list, ink_.fonts.regular, when, right, r.y + 40.0f, 21.0f, dim, gfx::Align::right);
        const float room = right - ink_.fonts.regular.measure(when, 21.0f) - 18.0f - x;
        const std::string name = fit(ink_.fonts.semibold, face.name, 26.0f, room * 0.55f);
        ui::text(list, ink_.fonts.semibold, name, x, r.y + 40.0f, 26.0f, kText);
        const float used = ink_.fonts.semibold.measure(name, 26.0f) + 12.0f;
        const Place in = place_of(s, m.channel_id);
        const std::string where = in.channel ? "#" + in.channel->name + " · " + in.guild->name : m.context;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, where, 22.0f, room - used), x + used, r.y + 40.0f, 22.0f, dim);
        std::vector<discord::Emoji> emojis;
        const std::string line = message_line(m.message, &emojis);
        std::size_t next = 0;
        draw_marked(list, ink_, ink_.fonts.regular, fit(ink_.fonts.regular, line, 25.0f, right - x), x, r.y + 75.0f, 25.0f,
                    m.unread || on ? kText : kTextSoft, emojis, next);
    }
    draw_reading(s, list, s.mentions[static_cast<std::size_t>(at)]);
}

// One mention in full, with what it answers, and the messages around it when that chat is loaded.
void Home::draw_reading(const discord::Snapshot &s, DrawList &list, const discord::Mention &mention) const
{
    const Rect &r = kReading;
    const Place in = place_of(s, mention.channel_id);
    card(list, r, 24.0f);
    const float left = r.x + kReadPad, right = r.x + r.w - kReadPad;
    list.circle(left + 26.0f, r.y + 58.0f, 26.0f, kRaisedHigh);
    ui::text(list, ink_.fonts.semibold, in.channel ? "#" : "@", left + 26.0f, r.y + 69.0f, 30.0f, kText, gfx::Align::center);
    const std::string title = fit(ink_.fonts.semibold, in.channel ? in.channel->name : mention.context, 32.0f, 560.0f);
    ui::text(list, ink_.fonts.semibold, title, left + 72.0f, r.y + 69.0f, 32.0f, kText);
    if (in.guild)
    {
        const float x = left + 72.0f + ink_.fonts.semibold.measure(title, 32.0f) + 18.0f;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, in.guild->name, 25.0f, right - x), x, r.y + 68.0f, 25.0f, kDim);
    }

    // Its neighbours: only where it is among the messages we have, so that nothing is missing between them.
    const std::vector<discord::Message> *ms = nullptr;
    if (const auto it = s.messages.find(mention.channel_id); it != s.messages.end())
        ms = it->second.get();
    else if (const auto news = in.guild ? s.live.find(in.guild->id) : s.live.end(); news != s.live.end())
        ms = news->second.get();
    std::vector<const discord::Message *> before, after; // nearest first
    bool found = false;
    const discord::Message *m = &mention.message; // not the history's: that may be from before an edit
    for (std::size_t i = 0; ms && i < ms->size(); ++i)
    {
        const discord::Message &x = (*ms)[i];
        if (x.id == mention.message_id)
            found = true;
        else if (x.channel_id != mention.channel_id || x.pending || x.failed)
            continue;
        else if (found)
            after.push_back(&x);
        else
            before.insert(before.begin(), &x);
    }
    if (!found)
        before.clear(), after.clear();

    // The mention first; then as many of them as there is room for, two before it at most.
    const float text_x = left + 96.0f, width = right - text_x;
    const discord::Attachment *picture = nullptr;
    int pictures = 0;
    for (const discord::Attachment &a : m->attachments)
        if (a.image && ++pictures == 1)
            picture = &a;
    const bool extra = picture || !m->stickers.empty();
    std::string body = m->content;
    for (const discord::Attachment &a : m->attachments)
        if (!a.image) // other files by name
            body += (body.empty() ? "" : "\n") + a.name;
    if (body.empty() && !extra)
        body = message_line(*m);
    constexpr float kPictureH = 330.0f, kSticker = 160.0f, kBetween = 26.0f;
    const float space = r.h - 112.0f - kReadPad;
    const float rest = 44.0f + (m->reply_author.empty() ? 0.0f : 40.0f) + (picture ? kPictureH + 14.0f : extra ? kSticker + 14.0f : 0.0f);
    const int max_lines = static_cast<int>((space - rest) / 42.0f); // the chat has the rest of a very long one
    const int lines = body.empty() ? 0 : std::min(max_lines, static_cast<int>(ink_.fonts.regular.font->wrap(body, 31.0f, width).size()));
    const auto around_lines = [&](const discord::Message &x) {
        std::vector<discord::Emoji> emojis; // as pictures, not by name
        return std::clamp(static_cast<int>(ink_.fonts.regular.font->wrap(message_line(x, &emojis), kAroundText, right - left - 74.0f).size()), 1, 2);
    };
    const auto around_h = [&](const discord::Message &x) { return 36.0f + static_cast<float>(around_lines(x)) * kAroundLine + kBetween; };
    float room = space - rest - static_cast<float>(lines) * 42.0f - kBetween;
    const auto take = [&](std::vector<const discord::Message *> &from, std::size_t most) {
        std::size_t n = 0;
        for (; n < std::min(most, from.size()) && around_h(*from[n]) <= room; ++n)
            room -= around_h(*from[n]);
        from.resize(n);
    };
    take(before, 2); // first: an answer that comes in while it is read then moves nothing
    take(after, 6);

    float y = r.y + 112.0f;
    const auto around = [&](const discord::Message &x) {
        const discord::User face = face_of(s, x);
        list.push_opacity(0.85f);
        avatar(list, ink_, face, left + 26.0f, y + 28.0f, 24.0f, false);
        const std::string name = fit(ink_.fonts.semibold, face.name, 24.0f, 420.0f);
        const float nw = ui::text(list, ink_.fonts.semibold, name, left + 74.0f, y + 22.0f, 24.0f, kText);
        ui::text(list, ink_.fonts.regular, ago(s.now_ms, x.time_ms), left + 74.0f + nw + 14.0f, y + 22.0f, 21.0f, kDim);
        std::vector<discord::Emoji> emojis;
        const std::string line = message_line(x, &emojis);
        marked_paragraph(list, ink_, line, emojis, left + 74.0f, y + 55.0f, kAroundText, right - left - 74.0f, kAroundLine, kTextSoft, 2);
        list.pop_opacity();
        y += around_h(x);
    };
    for (auto it = before.rbegin(); it != before.rend(); ++it)
        around(**it);

    const discord::User face = face_of(s, *m);
    avatar(list, ink_, face, left + 36.0f, y + 38.0f, 36.0f, false);
    const std::string name = fit(ink_.fonts.semibold, face.name, 30.0f, 480.0f);
    const float nw = ui::text(list, ink_.fonts.semibold, name, text_x, y + 28.0f, 30.0f, kText);
    ui::text(list, ink_.fonts.regular, ago(s.now_ms, m->time_ms), text_x + nw + 16.0f, y + 28.0f, 23.0f, kDim);
    y += 44.0f;
    if (!m->reply_author.empty())
    {
        list.rounded_rect({text_x, y + 5.0f, 4.0f, 26.0f}, 2.0f, kFaint);
        std::string quote = m->reply_author + ": " + m->reply_text;
        std::replace(quote.begin(), quote.end(), '\n', ' ');
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, quote, 24.0f, width - 18.0f), text_x + 18.0f, y + 27.0f, 24.0f, kDim);
        y += 40.0f;
    }
    if (lines > 0)
        y = marked_paragraph(list, ink_, body, m->emojis, text_x, y + 31.0f, 31.0f, width, 42.0f, kText, max_lines) - 31.0f;
    if (picture)
    {
        // In its own shape as far as it goes, from the small copy the chat shows too.
        const hui::app::ArtSet::Remote pic =
            ink_.art.remote && !picture->url.empty() ? ink_.art.remote(picture->url) : hui::app::ArtSet::Remote{};
        const float shape = pic.texture && pic.w > 0 && pic.h > 0 ? static_cast<float>(pic.w) / static_cast<float>(pic.h) : 16.0f / 9.0f;
        const float w = std::min(kPictureH * shape, width);
        const Rect box{text_x, y + 14.0f, w, std::min(kPictureH, w / shape)};
        scene(list, ink_, picture->art, box, 18.0f, picture->url);
        if (pictures > 1)
            count_badge(list, ink_, pictures, box.x + box.w - 14.0f, box.y + box.h - 32.0f, 40.0f);
        y += kPictureH + 14.0f;
    }
    else if (extra)
    {
        sticker_picture(list, ink_, m->stickers.front(), {text_x, y + 14.0f, kSticker, kSticker});
        y += kSticker + 14.0f;
    }
    y += kBetween;
    for (const discord::Message *x : after)
        around(*x);
}

void Home::draw_tab(const discord::Snapshot &s, DrawList &list) const
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    const float scroll = tab_scroll_[t].value;
    const bool content_focus = zone_ != kChips;
    list.push_clip({0, kPageTop - 20.0f, 1920, kPageBottom - kPageTop + 40.0f});

    const Rect empty{kMargin, kPageTop + 10.0f, kRowWidth, 200.0f};
    if (tab_ == HomeTab::friends && items.empty())
        empty_note(list, ink_, empty, T("No friends yet"), T("Friends you add on Discord show up here."));
    else if (tab_ == HomeTab::mentions && items.empty())
        empty_note(list, ink_, empty, T("No mentions"), T("Messages that mention you show up here."));
    else if (tab_ == HomeTab::friends)
    {
        for (const Section &section : friend_sections(s))
            row_label(list, ink_, section.y - 22.0f - scroll, group_name(section.group), std::to_string(section.count));
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const discord::User &u = s.friends[static_cast<std::size_t>(items[i].ref)];
            const bool focused = content_focus && static_cast<int>(i) == tab_focus_[t];
            card(list, r, kCardRadius);
            avatar(list, ink_, u, r.x + 86.0f, r.y + 88.0f, 62.0f);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, u.name, 30.0f, r.w - 190.0f), r.x + 172.0f,
                     r.y + 64.0f, 30.0f, kText);
            float line_y = r.y + 100.0f;
            if (!u.voice_room.empty())
            {
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, u.voice_room, 23.0f, r.w - 190.0f),
                         r.x + 172.0f, line_y, 23.0f, kDim);
                line_y += 32.0f;
            }
            const Color dot = u.presence == discord::Presence::offline ? kFaint
                              : u.presence == discord::Presence::idle  ? kIdle
                                                                       : kOnline;
            list.circle(r.x + 180.0f, line_y - 8.0f, 6.0f, dot);
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status_line(u), 23.0f, r.w - 210.0f),
                     r.x + 196.0f, line_y, 23.0f, kDim);
            // Message always; Join only when there is a room to join.
            const bool joinable = !u.voice_room.empty();
            const float bw = joinable ? (r.w - 3 * 20.0f) * 0.5f : r.w - 40.0f;
            const Rect message{r.x + 20.0f, r.y + r.h - 76.0f, bw, 56.0f};
            pill_button(list, ink_, message, T("Message"), false, false);
            if (joinable)
                pill_button(list, ink_, {message.x + bw + 20.0f, message.y, bw, 56.0f}, T("Join"), focused, true);
        }
    }
    else if (tab_ == HomeTab::servers)
    {
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const discord::Guild &g = s.guilds[static_cast<std::size_t>(items[i].ref)];
            card(list, r, kCardRadius);
            list.push_clip({r.x, r.y, r.w, kBannerH});
            scene(list, ink_, g.art, {r.x, r.y, r.w, kBannerH + kCardRadius}, kCardRadius, g.banner_url);
            list.pop_clip();
            const float icx = r.x + 72.0f;
            const float icy = r.y + kBannerH + 8.0f;
            list.circle(icx, icy, 60.0f, kRaised);
            art_circle(list, ink_, g.art, initial(g.name), icx, icy, 54.0f, g.icon_url);
            const float badge = g.unread > 0 ? count_badge_width(ink_, g.unread, 44.0f) + 30.0f : 0.0f;
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, g.name, 31.0f, r.w - 174.0f - badge), r.x + 148.0f,
                     r.y + kBannerH + 52.0f, 31.0f, kText);
            int live = 0;
            const discord::Room *busiest = nullptr;
            for (const discord::Room &room : s.live_rooms)
                if (!room.guild_id.empty() && room.guild_id == g.id)
                {
                    ++live;
                    if (!busiest || room.member_count > busiest->member_count)
                        busiest = &room;
                }
            if (busiest)
                room_faces(list, ink_, s, *busiest, r.x + r.w - 20.0f, r.y + 20.0f);
            // Member presence is not tracked per server yet; the member count stands in.
            const std::string line = (live > 0 ? Tn("{0} live room", "{0} live rooms", live) + " · " : std::string()) +
                                     (g.online > 0 ? Tn("{0} online", "{0} online", g.online)
                                                   : Tn("{0} member", "{0} members", g.members, compact(g.members)));
            const float line_x = live > 0 ? 172.0f : 148.0f; // the dot marks a live room
            if (live > 0)
                list.circle(r.x + 156.0f, r.y + kBannerH + 88.0f, 6.0f, kOnline);
            const float line_size = fit_size(ink_.fonts.regular, line, 23.0f, r.w - line_x - 24.0f - badge);
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, line_size, r.w - line_x - 24.0f - badge),
                     r.x + line_x, r.y + kBannerH + 96.0f, line_size, kDim);
            if (g.unread > 0)
                count_badge(list, ink_, g.unread, r.x + r.w - 26.0f, r.y + kBannerH + 66.0f, 44.0f);
        }
    }
    else if (tab_ == HomeTab::mentions)
        draw_mentions(s, list, items);
    list.pop_clip();
}

} // namespace screens
