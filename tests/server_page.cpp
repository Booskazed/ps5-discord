// SPDX-License-Identifier: AGPL-3.0-or-later
// A server's page while its rows change under the focus: Cross only ever acts on what was
// drawn focused, and never joins a room or opens a channel that took its place.
#ifndef _GLIBCXX_ASSERTIONS
#define _GLIBCXX_ASSERTIONS 1
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>

#include "discord/sample.hpp"
#define private public // where a card is drawn
#include "../app/src/screens/server.cpp"
#include "screens/home.hpp"
#undef private

using hui::Action;
using hui::Direction;

// Both pages measure and wrap text; the host test has no font atlas.
namespace hui::gfx
{
float Font::measure(std::string_view text, float size, float) const
{
    return static_cast<float>(text.size()) * size * 0.5f;
}
std::vector<std::string> Font::wrap(std::string_view text, float, float) const
{
    return std::vector<std::string>(1 + text.size() / 60, std::string(text.substr(0, 60)));
}
} // namespace hui::gfx

namespace
{
using screens::Server;

struct Page
{
    discord::Snapshot s = discord::sample_snapshot();
    hui::app::ArtSet art;
    hui::gfx::Font font;
    hui::ui::Fonts fonts{};
    screens::Ink ink{fonts, art};
    screens::Server server{ink};
    hui::ui::Feedback feedback;

    Page()
    {
        fonts.regular.font = &font;
        server.open("nightshift");
        press();
    }
    void press(Direction nav = Direction::none, bool cross = false)
    {
        hui::InputFrame input;
        input.nav = nav;
        input.pressed = cross ? hui::action_bit(Action::confirm) : 0;
        assert(server.update(s, input, 1.0f / 60.0f, feedback));
    }
    std::string cross() // "#channel", "room" or "" when nothing happened
    {
        press(Direction::none, true);
        if (const auto room = server.take_room())
            return *room;
        const auto channel = server.take_open();
        return channel ? "#" + *channel : "";
    }
    discord::Guild &guild() { return s.guilds[0]; }
    void fill(int more) // channels m0, m1, ... after the first
    {
        const discord::Channel one = guild().channels[0];
        guild().channels.resize(1);
        for (int i = 0; i < more; ++i)
        {
            guild().channels.push_back(one);
            guild().channels.back().id = "m" + std::to_string(i);
        }
    }
    bool in_view() const // the focused card, as this frame draws it
    {
        const int zone = server.zone_;
        const Server::View v = server.view(s);
        const auto r = server.item_rect(v, zone, server.index_[static_cast<std::size_t>(zone)]);
        const float top = zone == Server::kLive ? v.live_y : zone == Server::kChannels ? screens::kChannelY : 0.0f;
        const float right = zone == Server::kRooms ? screens::kLeftEnd : 1920.0f; // the messages are beside them
        return r.x >= 0.0f && r.x + r.w <= right && r.y >= top - 0.5f && r.y + r.h <= (zone == Server::kLive ? screens::kLiveEnd : 1012.0f) + 0.5f;
    }
    std::string focused() const { return server.focus_[static_cast<std::size_t>(server.zone_)]; }
    float live_y(const std::string &id) const // of a message of the latest messages, on screen
    {
        const auto v = server.view(s);
        for (int i = 0; i < v.count(Server::kLive); ++i)
            if (v.id(Server::kLive, i) == id)
                return server.item_rect(v, Server::kLive, i).y;
        return -1.0f;
    }
    void to(int zone) // with the keys, from the channels
    {
        for (int i = 0; i < 4 && server.zone_ < Server::kPin; ++i)
            press(Direction::right);
        for (int i = 0; i < 4 && server.zone_ < zone; ++i)
            press(Direction::down);
        assert(server.zone_ == zone);
    }
    void mention(const char *channel, const std::string &id, std::int64_t time)
    {
        discord::Mention m = s.mentions[0];
        m.message_id = m.message.id = id;
        m.channel_id = m.message.channel_id = channel;
        m.time_ms = m.message.time_ms = time;
        m.unread = true;
        s.mentions.push_back(m);
    }
    void say(const char *channel, const std::string &id) // somebody writes
    {
        discord::Message m = s.messages["general"]->front();
        m.id = id;
        m.channel_id = channel;
        m.time_ms = ++last;
        if (s.messages.count(channel))
            discord::edit_messages(s, channel).push_back(m);
        else
            discord::edit_list(s.live["nightshift"]).push_back(m);
    }
    std::int64_t last = s.now_ms;
    void rest(int frames = 120)
    {
        while (frames-- > 0)
            press();
    }
};
} // namespace

int main()
{
    {
        Page p; // newest first, two in a line: gamenight general / clips announcements / builds
        assert(p.cross() == "#gamenight" && p.server.message().empty());
        p.press(Direction::right);
        assert(p.cross() == "#general");
        p.press(Direction::down);
        assert(p.cross() == "#announcements");
        p.press(Direction::down); // the last line is short: its only card
        assert(p.cross() == "#builds");
        // Somebody writes in builds: it moves to the front, and the focus with it.
        p.guild().channels[4].last_ms = p.s.now_ms;
        assert(p.cross() == "#builds");
        p.press(Direction::right);
        assert(p.cross() == "#gamenight");
        // The focused channel goes in the frame Cross is pressed.
        std::erase_if(p.guild().channels, [](const auto &c) { return c.id == "gamenight"; });
        assert(p.cross().empty());
        assert(!p.cross().empty()); // now it has been seen
    }
    {
        Page p; // the ways between the parts of the page
        p.press(Direction::up);
        assert(p.cross() == "raid");
        p.press(Direction::up); // the friends on the banner: Rin and Zed in the lounge
        assert(p.server.zone_ == Server::kNow && p.cross() == "lounge");
        p.press(Direction::down); // the mention under it
        p.rest(30);
        assert(p.server.zone_ == Server::kPin && p.cross() == "#gamenight" && p.server.message() == "m1");
        p.press(Direction::up);
        assert(p.cross() == "lounge");
        p.press(Direction::left);
        assert(p.cross() == "raid");
        p.press(Direction::right);
        assert(p.cross() == "lounge"); // the second room
        p.press(Direction::right);
        assert(p.cross() == "afk");
        p.press(Direction::right); // the messages, and back to where it was
        assert(p.server.zone_ == Server::kPin);
        p.press(Direction::down);
        assert(p.server.zone_ == Server::kLive);
        p.press(Direction::left);
        assert(p.cross() == "afk");
        p.press(Direction::right);
        assert(p.server.zone_ == Server::kLive);
        p.press(Direction::right); // nothing further
        assert(p.server.zone_ == Server::kLive);
        // The friends leave while they have the focus: Cross must not open what is there instead.
        p.press(Direction::up);
        p.press(Direction::up);
        assert(p.server.zone_ == Server::kNow);
        p.s.seats["lounge"].clear();
        assert(p.cross().empty());
        assert(p.cross()[0] == '#' && p.server.zone_ == Server::kChannels);
    }
    {
        Page p; // the pinned mention: the newest unread one
        p.to(Server::kPin);
        p.rest(30);
        assert(p.cross() == "#gamenight" && p.server.message() == "m1");
        // A newer one takes its place: Cross waits until that can be seen, and the old one goes into the list.
        p.mention("clips", "m9", p.s.now_ms);
        assert(p.cross().empty() && p.cross().empty() && p.server.zone_ == Server::kPin);
        assert(p.live_y("m1") > 0.0f && p.live_y("m9") < 0.0f); // each once
        p.rest(30);
        assert(p.cross() == "#clips" && p.server.message() == "m9");
        // All read: the focus goes to the messages under it.
        for (discord::Mention &m : p.s.mentions)
            m.unread = false;
        assert(p.cross().empty() && p.server.zone_ == Server::kLive && p.in_view());
        p.rest(30);
        assert(p.cross() == "#clips" && p.server.message() == "m9");
        // One in a room's own chat has no place in the list, but is shown when it is unread.
        p.mention("lounge", "r1", p.s.now_ms + 1);
        discord::Channel chat = p.guild().channels[0];
        chat.id = "lounge";
        chat.kind = discord::ChannelKind::voice;
        p.guild().channels.push_back(chat);
        p.rest(30);
        assert(p.server.view(p.s).pin.message->id == "r1");
        p.s.mentions.back().unread = false;
        p.rest(30);
        assert(!p.server.view(p.s).pin.message && p.live_y("r1") < 0.0f);
    }
    {
        Page p; // a direction and Cross in one frame: only the direction counts
        p.press(Direction::up, true);
        assert(!p.server.take_room() && !p.server.take_open());
        assert(p.cross() == "raid");
    }
    {
        Page p; // a long list that gets short, from far down and from another zone
        p.fill(60);
        for (int i = 0; i < 20; ++i)
            p.press(Direction::down);
        p.mention("announcements", "a1", p.s.now_ms);
        p.rest();
        assert(p.in_view());
        p.to(Server::kPin);
        p.guild().channels.resize(1);
        p.press(Direction::left);
        assert(p.in_view());
        assert(p.cross() == "#announcements");
        p.guild().channels.clear();
        p.guild().rooms.clear();
        assert(p.cross().empty()); // no channels: no messages of theirs, no mentions
        for (const Direction d : {Direction::down, Direction::left, Direction::right, Direction::up})
            p.press(d);
        assert(p.cross().empty());
    }
    for (const int left : {0, 1, 5, 11, 12, 13, 20, 30, 45})
        for (const int wait : {0, 3, 120}) // frames: the list still glides, or stands
        {
            Page p; // many channels go at once: what has the focus then is in view before Cross works
            p.fill(60);
            for (int i = 0; i < 25; ++i)
                p.press(Direction::down);
            for (int i = 0; i < wait; ++i)
                p.press();
            const std::string before = p.cross();
            std::erase_if(p.guild().channels, [&](const auto &c) { return "#" + c.id == before; });
            p.guild().channels.resize(static_cast<std::size_t>(1 + left));
            assert(p.cross().empty());
            assert(p.in_view());
            assert(!p.cross().empty());
        }
    {
        Page p; // the latest messages: loaded channels and those that only had news, newest first
        p.say("clips", "c1");
        p.say("elsewhere", "x1"); // a thread or a room's chat: nothing to open
        p.to(Server::kLive);
        p.rest();
        assert(p.focused() == "c1" && p.in_view());
        assert(p.cross() == "#clips" && p.server.message() == "c1");
        p.press(Direction::down);
        assert(p.cross() == "#gamenight" && p.server.message() == "n3");
        // Mentions are in it too, once each.
        {
            const std::size_t all = p.server.view(p.s).live.size();
            p.mention("gamenight", "n3", p.s.messages["gamenight"]->back().time_ms); // also among the messages
            p.s.mentions.back().unread = false;
            int same = 0, clip = 0;
            const auto v = p.server.view(p.s);
            for (const auto &line : v.live)
                assert(line.message->id != "n3" || (line.mention && line.message == &p.s.mentions.back().message)), // as a mention, edits and all
                same += line.message->id == "n3", clip += line.message->id == "m2" && line.channel->id == "clips";
            assert(same == 1 && clip == 1 && v.live.size() == all);
            p.s.mentions.pop_back();
        }
        // On an older message: news do not move it, nor what Cross does.
        p.rest();
        const float y = p.live_y("n3");
        for (int i = 0; i < 3; ++i)
            p.say("clips", "c2" + std::to_string(i));
        p.press();
        assert(p.focused() == "n3" && std::abs(p.live_y("n3") - y) < 0.5f);
        p.rest();
        assert(p.in_view() && p.cross() == "#gamenight");
        // On the newest: the focus goes along, and Cross waits until that can be seen.
        for (int i = 0; i < 4; ++i)
            p.press(Direction::up);
        assert(p.focused() == "c22");
        p.rest();
        p.say("general", "g9");
        assert(p.cross().empty() && p.focused() == "g9");
        assert(p.cross().empty());
        p.rest(30);
        assert(p.in_view());
        assert(p.cross() == "#general" && p.server.message() == "g9");
        // It is deleted: the next one has the focus, not in the same frame.
        discord::edit_messages(p.s, "general").pop_back();
        assert(p.cross().empty() && p.in_view());
        p.rest(30);
        assert(p.cross() == "#clips");
        p.press(Direction::up);
        assert(p.server.zone_ == Server::kPin);
    }
    {
        Page p; // a busy server: a column full, then the oldest leave
        for (int i = 0; i < 70; ++i)
            p.say("clips", "b" + std::to_string(i));
        p.press();
        assert(p.server.view(p.s).count(Server::kLive) == static_cast<int>(discord::kLiveMessages));
        p.to(Server::kLive);
        for (int i = 0; i < 20; ++i)
            p.press(Direction::down);
        p.rest();
        assert(p.focused() == "b49" && p.in_view());
        const float y = p.live_y("b49");
        for (int i = 70; i < 75; ++i) // the ones above it change nothing on screen
        {
            p.say("clips", "b" + std::to_string(i));
            if (i == 72) // one with two lines
                discord::edit_list(p.s.live["nightshift"]).back().content = std::string(100, 'x');
            p.press();
            assert(p.focused() == "b49" && std::abs(p.live_y("b49") - y) < 0.5f);
        }
        for (int i = 75; i < 130; ++i)
            p.say("clips", "b" + std::to_string(i));
        assert(p.cross().empty() && p.in_view()); // it fell off the end
        // At the very end, the focus on the topmost row: news still move nothing.
        p.rest();
        for (int i = 0; i < 60; ++i)
            p.press(Direction::down);
        for (int i = 0; i < 4; ++i)
            p.press(Direction::up);
        p.rest();
        const std::string top = p.focused();
        const float top_y = p.live_y(top);
        p.say("clips", "b130");
        p.press();
        assert(p.focused() == top && std::abs(p.live_y(top) - top_y) < 0.5f && p.in_view());
        // On the newest, and more news at once than the list holds: Cross waits.
        for (int i = 0; i < 60 && p.server.index_[Server::kLive] > 0; ++i)
            p.press(Direction::up);
        assert(p.server.zone_ == Server::kLive && p.focused() == "b130");
        p.rest();
        for (int i = 131; i < 200; ++i)
            p.say("clips", "b" + std::to_string(i));
        assert(p.cross().empty() && p.cross().empty() && p.in_view());
        p.rest(30);
        assert(p.cross() == "#clips");
        // The histories go (events were missed): the focus goes to a channel, in view at once.
        p.s.messages.clear();
        p.s.live.clear();
        p.s.mentions.clear();
        assert(p.cross().empty() && p.in_view());
        assert(p.cross()[0] == '#' && p.server.zone_ == Server::kChannels);
    }
    {
        Page p; // back from a chat in which the focused channel became the newest
        p.fill(40);
        for (int i = 0; i < 12; ++i)
            p.press(Direction::down);
        p.rest();
        const std::string far = p.focused();
        for (discord::Channel &c : p.guild().channels)
            if (c.id == far)
                c.last_ms = p.s.now_ms + 1;
        p.server.away();
        assert(p.cross().empty() && p.focused() == far && p.in_view());
        assert(p.cross() == "#" + far);
    }
    for (const int down : {0, 1, 4, 7, 20})
        for (const bool pinned : {true, false}) // the mention above the messages comes or goes while one is read
        {
            Page p;
            for (int i = 0; i < 30; ++i)
                p.say("clips", "b" + std::to_string(i));
            const auto set = [&](bool on) {
                for (discord::Mention &m : p.s.mentions)
                    m.unread = on;
            };
            set(pinned);
            p.to(Server::kLive);
            for (int i = 0; i < down; ++i)
                p.press(Direction::down);
            p.rest();
            const std::string old = p.focused();
            set(!pinned);
            for (int i = 0; i < 60; ++i)
            {
                p.press();
                assert(p.focused() == old && p.in_view());
            }
        }
    {
        Page p; // the focused channel becomes the newest, from far down: in view at once
        p.fill(40);
        for (int i = 0; i < 12; ++i)
            p.press(Direction::down);
        p.rest();
        const std::string far = p.focused();
        for (discord::Channel &c : p.guild().channels)
            if (c.id == far)
                c.last_ms = p.s.now_ms + 1;
        p.press();
        assert(p.focused() == far && p.in_view() && p.cross() == "#" + far);
    }
    {
        Page p; // Home's mentions: Cross opens the one that was seen, at its message
        for (hui::ui::FontRef *f : {&p.fonts.regular, &p.fonts.semibold, &p.fonts.display})
            f->font = &p.font;
        screens::Home home(p.ink);
        const auto step = [&](Direction nav, std::uint32_t pressed = 0) {
            hui::InputFrame input;
            input.nav = nav;
            input.pressed = pressed;
            home.update(p.s, input, 1.0f / 60.0f, p.feedback);
            const auto open = home.take_open();
            return open ? open->guild_id + "/" + open->channel_id + "/" + open->message_id : std::string();
        };
        const auto cross = [&] { return step(Direction::none, hui::action_bit(Action::confirm)); };
        for (int i = 0; i < 3; ++i)
            step(Direction::none, hui::action_bit(Action::page_next));
        assert(home.tab() == screens::HomeTab::mentions && cross() == "nightshift/gamenight/m1");
        assert(step(Direction::down, hui::action_bit(Action::confirm)).empty()); // both at once: the next one was not seen yet
        assert(cross() == "nightshift/clips/m2");
        // A new one comes on top: the page stays on the one being read.
        const auto before = p.s.mentions;
        p.s.mentions.insert(p.s.mentions.begin(), 1, before[4]);
        p.s.mentions[0].message_id = "new";
        assert(cross() == "nightshift/clips/m2");
        // It goes in the frame Cross is pressed.
        std::erase_if(p.s.mentions, [](const auto &m) { return m.message_id == "m2"; });
        assert(cross().empty());
        assert(cross() == "nightshift/gamenight/m3");
        // Read far down, and then most of them go: what is left is in view before Cross opens it.
        p.s.mentions.assign(30, before[0]);
        for (std::size_t i = 0; i < 30; ++i)
            p.s.mentions[i].message_id = "k" + std::to_string(i);
        cross();
        for (int i = 0; i < 20; ++i)
            step(Direction::down);
        for (int i = 0; i < 120; ++i)
            step(Direction::none);
        assert(home.mention_id_ >= "k20" && home.tab_scroll_[static_cast<std::size_t>(screens::HomeTab::mentions)].value > 500.0f);
        p.s.mentions.resize(5);
        assert(cross().empty());
        assert(home.tab_scroll_[static_cast<std::size_t>(screens::HomeTab::mentions)].value == 0.0f && cross() == "nightshift/gamenight/k4");
        // Back from another page: the first frame shows the list as it was left, so Cross waits.
        p.s.mentions.insert(p.s.mentions.begin(), 3, before[4]);
        home.enter();
        assert(cross().empty() && cross() == "nightshift/gamenight/k4");
        p.s.mentions.clear();
        assert(cross().empty() && cross().empty());
    }
    std::puts("server page: ok");
}
