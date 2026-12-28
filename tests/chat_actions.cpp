// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the message action menu when the focused reaction goes while it is open.
// Checked indexing: a stale menu entry aborts instead of reading past the reactions.
#ifndef _GLIBCXX_ASSERTIONS
#define _GLIBCXX_ASSERTIONS 1
#endif
#include <sstream>
#define private public // where a message is drawn
#include "../app/src/screens/chat.cpp"
#undef private
#include "screens/home.hpp"
#include "screens/voice.hpp"
#include <cassert>
#include <cstdio>

// Layout measures reactions and wraps text; the host test has no font atlas.
namespace hui::gfx
{
float Font::measure(std::string_view text, float size, float) const
{
    return static_cast<float>(text.size()) * size * 0.5f;
}
std::vector<std::string> Font::wrap(std::string_view text, float, float) const
{
    return {std::string(text)};
}
} // namespace hui::gfx

namespace discord
{
const User *find_user(const Snapshot &snapshot, const std::string &id)
{
    return snapshot.me.id == id ? &snapshot.me : nullptr;
}
const Guild *find_guild(const Snapshot &, const std::string &)
{
    return nullptr;
}
} // namespace discord

namespace
{
const char *const kHeart = "\xE2\x9D\xA4\xEF\xB8\x8F";
const char *const kThumbs = "\xF0\x9F\x91\x8D";
} // namespace

int main()
{
    assert(screens::initial("nova") == "N" && screens::initial("éva") == "É" && screens::initial("Кто-то") == "К" &&
           screens::initial("അഭി") == "അ" && screens::initial("") == "?");
    hui::gfx::Font font;
    hui::ui::Fonts fonts;
    fonts.regular.font = fonts.semibold.font = fonts.display.font = &font;
    hui::app::ArtSet art; // no system keyboard, nothing to forget
    screens::Ink ink{fonts, art};
    discord::Snapshot s;
    s.me.id = "me";
    auto messages = std::make_shared<std::vector<discord::Message>>(1);
    discord::Message &m = (*messages)[0];
    m.id = "m1";
    m.channel_id = "dm1";
    m.author_id = "them"; // someone else's: Reply, React; then the quick row; then its reactions
    s.messages["dm1"] = messages;
    hui::ui::Feedback feedback;
    std::vector<discord::Request> requests;
    screens::Chat chat(ink);
    auto frame = [&](hui::Direction nav, hui::Action press, bool pressed) {
        hui::InputFrame input;
        input.nav = nav;
        if (pressed)
            input.pressed = hui::action_bit(press);
        assert(chat.update(s, input, 0.016f, feedback, requests));
    };
    auto move = [&](hui::Direction nav) { frame(nav, hui::Action::confirm, false); };
    auto confirm = [&] { frame(hui::Direction::none, hui::Action::confirm, true); };
    auto idle = [&] { frame(hui::Direction::none, hui::Action::confirm, false); };
    auto reacts = [&] {
        std::vector<discord::Request> out;
        for (const discord::Request &r : requests)
            if (r.kind == discord::Request::Kind::react)
                out.push_back(r);
        return out;
    };
    // Opens the message's menu and walks down to its first reaction.
    auto to_first_reaction = [&] {
        chat.open(s, "", "dm1", requests);
        move(hui::Direction::up); // composer to the message
        confirm();                // its menu
        move(hui::Direction::down); // React
        move(hui::Direction::down); // the quick row
        move(hui::Direction::down); // the message's reactions
    };

    // Whichever row has the focus, Cross stands there and nowhere else.
    {
        const std::vector<screens::Action_> rows = screens::actions_for(m, true);
        assert(rows.size() == 4 && rows[0].act == screens::Act::reply);
        for (std::size_t focus = 0; focus <= rows.size(); ++focus) // the last: in the reactions below
            for (std::size_t i = 0; i < rows.size(); ++i)
                assert((screens::row_button(rows[i], i == focus) == hui::ui::Button::cross) == (i == focus));
    }

    // The focused (last) of two reactions goes: the focus falls back onto the remaining one.
    m.reactions = {{kHeart, "", 1, false}, {kThumbs, "", 2, true}};
    to_first_reaction();
    move(hui::Direction::right); // the thumbs
    m.reactions.pop_back();
    idle(); // the gateway's removal lands a frame before the press
    requests.clear();
    confirm();
    {
        const std::vector<discord::Request> r = reacts();
        assert(r.size() == 1 && r[0].message_id == "m1" && r[0].emoji == kHeart && !r[0].remove);
    }

    // The sole reaction goes: no reaction is sent for an entry that no longer exists.
    m.reactions = {{kThumbs, "", 1, true}};
    to_first_reaction();
    m.reactions.clear();
    idle();
    requests.clear();
    confirm(); // lands on More (the picker), still in the menu's range
    assert(reacts().empty());
    // Even with no frame between the removal and the press.
    m.reactions = {{kThumbs, "", 1, true}};
    to_first_reaction();
    m.reactions.clear();
    requests.clear();
    confirm();
    assert(reacts().empty());

    // Opened at a message: the focus goes there once the history is here, and a chat opened
    // without one starts at the message bar again.
    m.reactions = {{kThumbs, "", 1, true}};
    {
        auto three = std::make_shared<std::vector<discord::Message>>(3, m);
        for (int i = 0; i < 3; ++i)
            (*three)[static_cast<std::size_t>(i)].id = "x" + std::to_string(i);
        const auto react = [&](bool up) {
            if (up)
                move(hui::Direction::up);
            confirm();
            for (int i = 0; i < 3; ++i)
                move(hui::Direction::down);
            requests.clear();
            confirm();
            const std::vector<discord::Request> r = reacts();
            assert(r.size() == 1);
            return r[0].message_id;
        };
        chat.open(s, "", "dm2", requests, "x1");
        idle(); // still loading
        s.messages["dm2"] = std::make_shared<std::vector<discord::Message>>(1, m); // only one of ours, not sent
        discord::edit_messages(s, "dm2")[0].failed = true;
        idle();
        s.messages["dm2"] = three;
        confirm(); // in the very frame it arrives: nobody has seen it, so no menu opens
        assert(react(false) == "x1");
        chat.open(s, "", "dm2", requests);
        idle();
        assert(react(true) == "x2");
        // Tall messages on the way: the one it opens at is in view from the first frame on.
        auto tall = std::make_shared<std::vector<discord::Message>>(45, m);
        for (int i = 0; i < 45; ++i)
        {
            (*tall)[static_cast<std::size_t>(i)].id = "t" + std::to_string(i);
            (*tall)[static_cast<std::size_t>(i)].attachments.resize(4);
        }
        s.messages["dm3"] = tall;
        chat.open(s, "", "dm3", requests, "t12");
        for (int i = 0; i < 3; ++i)
        {
            confirm();
            const auto [lo, hi] = chat.focus_range(chat.layout(s)[static_cast<std::size_t>(chat.focus_)]);
            assert(chat.focus_ == 12 && chat.scroll_.value >= lo - 0.5f && chat.scroll_.value <= hi + 0.5f);
            chat.mode_ = screens::Chat::Mode::browse;
        }
        // The newest, as the history arrives: the button was not for it.
        requests.clear();
        chat.open(s, "", "dm2", requests, "x2");
        confirm();
        assert(chat.mode_ == screens::Chat::Mode::browse);
        chat.open(s, "", "dm2", requests, "long gone");
        idle();
        assert(react(true) == "x2");
        // Read far back before: only the newest 50 stay once it is loaded, and an older one opens at the newest.
        auto many = std::make_shared<std::vector<discord::Message>>(100, m);
        for (int i = 0; i < 100; ++i)
            (*many)[static_cast<std::size_t>(i)].id = "o" + std::to_string(i);
        s.messages["dm4"] = many;
        chat.open(s, "", "dm4", requests, "o10");
        idle();
        assert(chat.focus_ == -1 && chat.start_id_ == "o10");
        s.messages["dm4"] = std::make_shared<std::vector<discord::Message>>(many->begin() + 50, many->end());
        ++s.loads["dm4"];
        idle();
        idle();
        assert(chat.focus_ == -1 && chat.start_id_.empty());
        // After missed events, only what came in since is there: that is not the history yet.
        s.messages["dm4"] = std::make_shared<std::vector<discord::Message>>(1, m);
        chat.open(s, "", "dm4", requests, "o60");
        idle();
        s.messages["dm4"] = many;
        ++s.loads["dm4"];
        idle();
        assert(chat.focus_id_ == "o60");
        // The oldest of the newest 50, with one of ours below that was not sent.
        auto full = std::make_shared<std::vector<discord::Message>>(many->begin() + 50, many->end());
        full->push_back(m);
        full->back().id = "mine";
        full->back().failed = true;
        s.messages["dm4"] = full;
        chat.open(s, "", "dm4", requests, "o50");
        idle();
        assert(chat.focus_id_ == "o50");
        // On another message by the time it is loaded: that one keeps the focus.
        s.messages["dm4"] = std::make_shared<std::vector<discord::Message>>(1, m);
        chat.open(s, "", "dm4", requests, "o60");
        idle();
        move(hui::Direction::up);
        idle();
        s.messages["dm4"] = many;
        discord::edit_messages(s, "dm4").push_back(m);
        ++s.loads["dm4"];
        idle();
        assert(chat.focus_id_ == m.id);
        // It does not load: nothing is waited for.
        s.messages.erase("dm4");
        chat.open(s, "", "dm4", requests, "o60");
        idle();
        ++s.loads["dm4"];
        idle();
        assert(chat.start_id_.empty());
    }

    // Editing starts from what Discord has. A banner's chat opened over it gives the edit up: the
    // next text goes out as a new message, not onto the old one.
    {
        discord::Message own;
        own.id = "own";
        own.author_id = "me";
        own.content = "plan";
        own.raw = "[plan](https://x.y)";
        s.messages["dm1"] = std::make_shared<std::vector<discord::Message>>(1, own);
        chat.open(s, "", "dm1", requests);
        move(hui::Direction::up);
        confirm();
        frame(hui::Direction::none, hui::Action::north, true);
        assert(chat.mode_ == screens::Chat::Mode::keys && chat.editing_id_ == "own" && chat.keys_.text() == own.raw);
        chat.older_asked_for_ = "own";
        chat.open(s, "", "dm2", requests);
        assert(chat.editing_id_.empty() && chat.keys_.text().empty() && chat.older_asked_for_.empty());

        // A picture without words: its edit starts empty, and the draft stays out of it.
        own.content = own.raw = "";
        own.attachments.resize(1);
        s.messages["dm1"] = std::make_shared<std::vector<discord::Message>>(1, own);
        chat.open(s, "", "dm1", requests);
        chat.keys_.set_text("not for them");
        move(hui::Direction::up);
        confirm();
        frame(hui::Direction::none, hui::Action::north, true);
        assert(chat.editing_id_ == "own" && chat.keys_.text().empty() && chat.draft_before_edit_ == "not for them");
        frame(hui::Direction::none, hui::Action::back, true);
        assert(chat.editing_id_.empty() && chat.keys_.text() == "not for them");

        // The system keyboard goes on with the draft.
        std::string given;
        art.keyboard_open = [&](const std::string &, const std::string &text) { given = text; return true; };
        frame(hui::Direction::none, hui::Action::north, true);
        assert(given == "not for them" && chat.mode_ == screens::Chat::Mode::typing);
        // Cancelled it keeps the draft, accepted it is the draft: with its last space, or empty.
        int state = 2;
        std::string text = "dropped";
        art.keyboard_poll = [&](std::string &out) { out = text; return state; };
        idle();
        assert(chat.mode_ == screens::Chat::Mode::browse && chat.keys_.text() == "not for them");
        state = 1;
        for (const char *accepted : {"hello ", " ", ""})
        {
            frame(hui::Direction::none, hui::Action::north, true);
            assert(chat.mode_ == screens::Chat::Mode::typing);
            chat.reply_to_ = "own";
            text = accepted;
            idle();
            assert(chat.mode_ == screens::Chat::Mode::browse && chat.keys_.text() == accepted);
            assert(chat.reply_to_.empty() == text.empty()); // nothing written: no reply either
            requests.clear();
            frame(hui::Direction::none, hui::Action::jump_next, true);
            assert(requests.size() == (text == "hello " ? 1u : 0u)); // spaces alone are not sent
            assert(requests.empty() || requests[0].content == "hello");
        }
        // A draft it cannot take whole: the app's own keyboard goes on with all of it.
        chat.keys_.set_text("too long");
        art.keyboard_open = [](const std::string &, const std::string &) { return false; };
        frame(hui::Direction::none, hui::Action::north, true);
        assert(chat.mode_ == screens::Chat::Mode::keys && chat.keys_.text() == "too long");
        art.keyboard_open = nullptr;
        art.keyboard_poll = nullptr;
        chat.mode_ = screens::Chat::Mode::browse;
        chat.reply_to_.clear();
        chat.keys_.clear();

        // The message goes while its reaction is being picked: the pick is not for its neighbour.
        s.messages["dm1"] = std::make_shared<std::vector<discord::Message>>(2, own);
        (*s.messages["dm1"])[0].id = "other";
        chat.open(s, "", "dm1", requests);
        move(hui::Direction::up);
        confirm();
        assert(chat.focus_id_ == "own");
        chat.picker_.open(s, "", "React", false, false);
        chat.pick_for_ = screens::Chat::PickFor::react;
        chat.mode_ = screens::Chat::Mode::emoji;
        s.messages["dm1"] = std::make_shared<std::vector<discord::Message>>(1, s.messages["dm1"]->front());
        idle();
        assert(chat.mode_ == screens::Chat::Mode::browse);
    }

    // The ninth card is reachable. Cross during a Recent reorder still opens its chat.
    screens::Home home(ink);
    s.live_rooms.resize(1);
    s.live_rooms.front().id = "raid";
    s.live_rooms.front().guild_id = "guild";
    s.recent.resize(9);
    for (int i = 0; i < 9; ++i)
        s.recent[i].channel_id = "dm" + std::to_string(i);
    s.recent.back().type = 3;
    auto home_frame = [&](hui::Direction nav, bool press) {
        hui::InputFrame input;
        input.nav = nav;
        if (press)
            input.pressed = hui::action_bit(hui::Action::confirm);
        home.update(s, input, 0.016f, feedback);
        return home.take_open();
    };
    auto recent = [&] {
        const auto open = home_frame(hui::Direction::none, true);
        assert(open && !open->join && open->channel_id == "dm8");
    };
    home_frame(hui::Direction::down, false);
    for (int i = 0; i < 8; ++i)
        home_frame(hui::Direction::right, false);
    recent();
    std::rotate(s.recent.begin(), s.recent.end() - 1, s.recent.end());
    s.calls = {{"dm8", "", {}}};
    recent();
    assert(std::string(screens::call_label(s, "dm8")) == "Join");
    s.voice.state = discord::VoiceState::connected;
    s.voice.channel_id = "dm8";
    assert(std::string(screens::call_label(s, "dm8")) == "Open call");
    s.voice = {};
    s.calls.clear();
    std::rotate(s.recent.begin(), s.recent.begin() + 1, s.recent.end());
    recent();
    assert(std::string(screens::call_label(s, "dm8")) == "Call");

    // The last friend goes offline under the focus: it moves to the tabs, where a late Cross joins and opens nothing.
    {
        const auto before = s;
        s.friends.resize(1);
        s.friends.front().presence = discord::Presence::online;
        s.friends_online = 1;
        screens::Home alone(ink);
        auto frame = [&](hui::Direction nav, bool press) {
            hui::InputFrame input;
            input.nav = nav;
            input.pressed = press ? hui::action_bit(hui::Action::confirm) : 0;
            alone.update(s, input, 0.016f, feedback);
            return alone.take_open();
        };
        frame(hui::Direction::up, false);
        const auto friend_open = frame(hui::Direction::none, true);
        assert(friend_open && !friend_open->join);
        s.friends.front().presence = discord::Presence::offline; // the count may still say one
        assert(!frame(hui::Direction::none, true));
        s.friends.front().presence = discord::Presence::online; // back again: the focus stays on the tabs
        assert(!frame(hui::Direction::none, true));
        s.friends.front().presence = discord::Presence::offline;
        frame(hui::Direction::down, false); // past the empty row
        const auto room_open = frame(hui::Direction::none, true);
        assert(room_open && room_open->join && room_open->channel_id == "raid");
        s = before;
    }

    // Inserting a call under the cursor must not steal Cross from a server room.
    home_frame(hui::Direction::up, false);
    discord::Room group;
    group.id = "dm8";
    s.live_rooms.insert(s.live_rooms.begin(), group);
    s.calls = {{"dm8", "", {}}};
    auto cross = [&] { return home_frame(hui::Direction::none, true); };
    auto dispatch = [&](const screens::HomeOpen &open) {
        assert(open.join);
        requests.clear();
        return screens::request_voice(s, open.guild_id, open.channel_id, requests);
    };
    auto open = cross();
    assert(open && open->channel_id == "raid" && dispatch(*open));
    assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::voice_join &&
           requests[0].guild_id == "guild");

    // Follow a focused group by id too. Join never rings, Open sends nothing.
    home_frame(hui::Direction::left, false);
    group.id = "dm7";
    s.recent[7].type = 3;
    s.calls.push_back({"dm7", "", {}});
    s.live_rooms.insert(s.live_rooms.begin(), group);
    open = cross();
    assert(open && open->channel_id == "dm8" && dispatch(*open));
    assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::voice_call &&
           requests[0].channel_id == "dm8" && requests[0].join_only);
    s.voice.state = discord::VoiceState::connected;
    s.voice.channel_id = "dm8";
    open = cross();
    assert(open && open->channel_id == "dm8" && dispatch(*open) && requests.empty());
    s.voice = {};
    s.calls.erase(s.calls.begin()); // ended between selection and dispatch
    assert(!dispatch(*open) && requests.empty());

    // The call ended while joining: only a join the core has not taken up is dropped.
    assert(screens::live_join_ended(s, "dm8") && !screens::live_join_ended(s, "dm7"));
    s.voice.state = discord::VoiceState::connecting;
    s.voice.channel_id = "dm8";
    assert(!screens::live_join_ended(s, "dm8"));
    s.voice.state = discord::VoiceState::error; // an earlier call's failure is not this join
    assert(screens::live_join_ended(s, "dm8"));
    s.voice = {};

    // End on Cross: consume the press, then use the same index, clamping at the end.
    s.live_rooms.erase(s.live_rooms.begin() + 1);
    assert(!cross());
    open = cross();
    assert(open && open->channel_id == "raid");
    s.live_rooms.pop_back();
    assert(!cross());
    open = cross();
    assert(open && open->channel_id == "dm7");
    s.live_rooms.clear();
    s.calls.clear();
    assert(!cross() && !cross());

    // The newest message is seen only while its end is on screen and nothing of the chat lies over it.
    {
        const auto many = std::make_shared<std::vector<discord::Message>>(40);
        s.messages["dm11"] = many;
        for (int i = 0; i < 40; ++i)
        {
            (*many)[i].id = std::to_string(100 + i);
            (*many)[i].content = "x";
        }
        chat.open(s, "", "dm11", requests);
        idle();
        assert(chat.newest_seen(s) == "139");
        many->back().pending = true; // Discord does not know it yet
        assert(chat.newest_seen(s) == "138");
        many->back().pending = false;
        chat.scroll_.snap(400.0f); // reading further up
        assert(chat.newest_seen(s).empty());
        chat.scroll_.snap(0.0f);
        for (int mode = 1; mode <= static_cast<int>(screens::Chat::Mode::emoji); ++mode)
        {
            chat.mode_ = static_cast<screens::Chat::Mode>(mode);
            assert(chat.newest_seen(s).empty());
        }
        chat.mode_ = screens::Chat::Mode::browse;
        many->clear();
        assert(chat.newest_seen(s).empty());
    }

    puts("Chat actions: removed focused reaction clamps the menu focus, no out-of-range react passed");
    return 0;
}
