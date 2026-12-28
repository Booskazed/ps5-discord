// SPDX-License-Identifier: AGPL-3.0-or-later
// The tiles of a call: where they stand, every way through them by controller, then a long random walk.
#include "../app/src/screens/voice.cpp"
#include "discord/sample.hpp"

#include <cassert>
#include <cstdio>
#include <random>

namespace hui::ui
{
const Theme &default_theme()
{
    static const Theme theme{};
    return theme;
}
void ToastStack::update(float, Feedback &) {}
void ToastStack::clear(bool) {}
int ToastStack::push(StatusKind, std::string, std::string, float) { return 0; }
} // namespace hui::ui
namespace screens
{
namespace style
{
hui::ui::Theme widget_theme() { return hui::ui::default_theme(); }
} // namespace style
struct VoiceRoomTestAccess
{
    static const WatchStage &stage(const VoiceRoom &r) { return r.stage_; }
    static int control(const VoiceRoom &r) { return r.focus_; }
    static const std::string &person(const VoiceRoom &r) { return r.person_.id; }
    static int panel(const VoiceRoom &r) { return r.person_.at; }
    static void watch(VoiceRoom &r, const discord::Snapshot &s, const char *user, bool camera, std::vector<discord::Request> &out) { r.stage_.watch(s, user, camera, out); }
};
struct WatchStageTestAccess
{
    static const std::string &at(const WatchStage &s) { return s.at_; }
    static const std::string &big(const WatchStage &s) { return s.big_; }
    static bool full(const WatchStage &s) { return !s.full_.empty(); }
    static bool menu(const WatchStage &s) { return !s.menu_.empty(); }
    static bool asks(const WatchStage &s) { return !s.ask_at_.empty(); }
    static const std::string &pointed(const WatchStage &s) { return s.ask_at_; }
    static const std::string &picked(const WatchStage &s) { return s.order_.picked(); }
    static bool one(const WatchStage &s) { return s.one_; }
    static bool peeks(const WatchStage &s) { return s.peek_; }
    static std::size_t page(const WatchStage &s) { return s.page_; }
    static std::size_t tiles(const WatchStage &w, const discord::Snapshot &s) { return w.items(s).size(); }
    static std::vector<Rect> shown(const WatchStage &w, const discord::Snapshot &s)
    {
        std::vector<Rect> out;
        for (const Rect &r : w.arranged(w.items(s)))
            if (r.w > 0.0f)
                out.push_back(r);
        return out;
    }
    // The tile with the focus is there, can be chosen and is on the screen.
    static bool focus_ok(const WatchStage &w, const discord::Snapshot &s)
    {
        const auto all = w.items(s);
        const int i = w.find(all, w.at_);
        return i >= 0 && w.choosable(s, all[static_cast<std::size_t>(i)]) && w.arranged(all)[static_cast<std::size_t>(i)].w > 0.0f;
    }
};
} // namespace screens

using namespace hui;
using Look = screens::WatchStageTestAccess;
using Room = screens::VoiceRoomTestAccess;
using Kind = discord::Request::Kind;

// Where the tiles stand, for 1 to 10 people and every page: inside the area, apart, 16:9, all one size.
constexpr bool inside(const screens::Rect &r)
{
    const screens::Rect &a = screens::kTileArea;
    return r.x >= a.x - 0.1f && r.y >= a.y - 0.1f && r.x + r.w <= a.x + a.w + 0.1f && r.y + r.h <= a.y + a.h + 0.1f &&
           r.w * 9.0f - r.h * 16.0f < 0.1f && r.h * 16.0f - r.w * 9.0f < 0.1f;
}
constexpr bool apart(const screens::Rect &a, const screens::Rect &b)
{
    return a.x >= b.x + b.w || b.x >= a.x + a.w || a.y >= b.y + b.h || b.y >= a.y + a.h;
}
constexpr bool tiles_hold()
{
    for (std::size_t n = 1; n <= 10; ++n)
        for (std::size_t first = 0; first < n; first += screens::kTilePage)
        {
            const std::size_t count = n - first < screens::kTilePage ? n - first : screens::kTilePage;
            const auto r = screens::tile_grid(count, screens::kTileArea);
            for (std::size_t i = 0; i < count; ++i)
            {
                if (!inside(r[i]) || r[i].w != r[0].w || r[i].h != r[0].h)
                    return false;
                for (std::size_t k = 0; k < i; ++k)
                    if (!apart(r[i], r[k]))
                        return false;
            }
        }
    // Page two of ten: one tile of the size of one alone, in the middle.
    const screens::Rect alone = screens::tile_grid(1, screens::kTileArea)[0];
    if (alone.h < screens::kTileArea.h - 0.1f || alone.x + alone.w * 0.5f - 960.0f > 0.1f || 960.0f - alone.x - alone.w * 0.5f > 0.1f)
        return false;
    for (std::size_t rest = 0; rest <= 9; ++rest)
    {
        const auto r = screens::tile_side(screens::kTileArea, rest);
        for (std::size_t i = 0; i <= (rest < 3 ? rest : 3); ++i)
        {
            if (!inside(r[i]))
                return false;
            for (std::size_t k = 0; k < i; ++k)
                if (!apart(r[i], r[k]))
                    return false;
        }
    }
    return true;
}
static_assert(tiles_hold());

// A picture keeps its proportions on every tile, wide or upright (a turned phone), and stays inside it.
constexpr bool pictures_hold()
{
    const screens::Rect tiles[] = {screens::tile_grid(1, screens::kTileArea)[0], screens::tile_grid(4, screens::kTileArea)[0],
                                   screens::tile_grid(9, screens::kTileArea)[0], screens::tile_side(screens::kTileArea, 3)[0],
                                   screens::tile_side(screens::kTileArea, 3)[1], {0.0f, 0.0f, 1920.0f, 1080.0f}};
    for (const screens::Rect &r : tiles)
        for (const float aspect : {16.0f / 9.0f, 9.0f / 16.0f, 4.0f / 3.0f, 3.0f / 4.0f, 1.0f, 416.0f / 234.0f, 21.0f / 9.0f, 9.0f / 21.0f})
            for (const bool camera : {false, true})
                for (const bool whole : {false, true})
                {
                    const auto [at, part] = screens::picture_in(r, aspect, camera, whole);
                    const float stretched = (at.w / (part.w * aspect)) / (at.h / part.h);
                    if (stretched < 0.999f || stretched > 1.001f)
                        return false;
                    if (at.x < r.x - 0.1f || at.y < r.y - 0.1f || at.x + at.w > r.x + r.w + 0.1f || at.y + at.h > r.y + r.h + 0.1f)
                        return false;
                    if (part.x < 0.0f || part.y < 0.0f || part.x + part.w > 1.001f || part.y + part.h > 1.001f)
                        return false;
                    if (aspect < 0.6f && part.h < 1.0f) // upright: the whole face
                        return false;
                }
    return true;
}
static_assert(pictures_hold());

// One call screen and its controller.
struct Driver
{
    screens::VoiceRoom &room;
    discord::Snapshot &s;
    ui::Feedback &feedback;
    std::vector<discord::Request> asked = {};

    bool run(InputFrame input)
    {
        asked.clear();
        input.connected = true;
        const bool stays = room.update(s, input, 1.0f / 60.0f, feedback, asked);
        for (const discord::Request &r : asked) discord::apply_sample(s, r);
        assert(static_cast<int>(s.watching.size()) <= s.watch_limit);
        assert(std::count_if(s.watching.begin(), s.watching.end(), [](const auto &p) { return p.heard; }) <= 1);
        return stays;
    }
    // A press and the frame after it; asked keeps what the press asked for.
    bool press(Action a)
    {
        InputFrame i;
        i.pressed = action_bit(a);
        const bool stays = run(i);
        const auto kept = asked;
        run({});
        asked = kept;
        return stays;
    }
    void move(Direction d)
    {
        InputFrame i;
        i.nav = d;
        run(i);
        run({});
    }
    // Frames for so long, the press in the first one; asked keeps all of it.
    void go(float seconds, std::uint32_t pressed = 0, Direction d = Direction::none, float l2 = 0.0f)
    {
        std::vector<discord::Request> all;
        for (int i = 0; i < std::max(1, static_cast<int>(seconds * 60.0f)); ++i)
        {
            InputFrame in;
            in.trigger_l = l2;
            if (!i) in.pressed = pressed, in.nav = d;
            assert(run(in));
            all.insert(all.end(), asked.begin(), asked.end());
        }
        asked = all;
    }
};

static discord::Snapshot call_of(std::initializer_list<const char *> people)
{
    discord::Snapshot s;
    s.me.id = "me";
    s.voice.state = discord::VoiceState::connected;
    s.voice.channel_id = "raid";
    s.watch_limit = 2;
    for (const char *id : people)
        s.seats["raid"].push_back({id});
    return s;
}

int main()
{
    ui::Fonts fonts;
    app::ArtSet art;
    const screens::Ink ink{fonts, art};
    ui::Feedback feedback;

    // Three places, one for a stream and two for cameras: the third camera asks and lists the cameras only, the stream is
    // not touched; a camera that shows only why it ended makes room without a word.
    {
        discord::Snapshot s = call_of({"me", "a", "b", "c", "d"});
        s.voice.cameras = true;
        s.watch_limit = 3, s.watch_each[0] = 1, s.watch_each[1] = 2;
        for (std::size_t i = 1; i < 5; ++i)
            s.seats["raid"][i].camera = s.seats["raid"][i].streaming = true;
        s.watching = {{"a"}, {"a", true}, {"b", true}};
        s.watching[0].heard = true;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        std::vector<discord::Request> more;
        const auto watch = [&](const char *user, bool camera) {
            more.clear();
            Room::watch(room, s, user, camera, more);
            for (const discord::Request &r : more) discord::apply_sample(s, r);
            d.run({});
        };
        d.run({});
        watch("c", true);
        assert(Look::asks(stage) && more.empty() && Look::pointed(stage) == "b/camera");
        d.move(Direction::right);
        assert(Look::pointed(stage) == "b/camera");
        d.move(Direction::left), d.move(Direction::left);
        assert(Look::pointed(stage) == "a/camera"); // the stream is not among them
        d.press(Action::confirm);
        assert(d.asked.size() == 2 && d.asked[0].kind == Kind::watch_close && d.asked[0].user_id == "a" && d.asked[0].content == "camera" &&
               d.asked[1].user_id == "c" && !Look::asks(stage));
        assert(s.watching.size() == 3 && !s.watching[0].camera && s.watching[0].user_id == "a");
        watch("d", false); // a stream has one place: nothing to ask
        assert(more.size() == 2 && more[0].user_id == "a" && more[0].content == "stream" && more[1].user_id == "d" && !Look::asks(stage));
        // The stream going away is no place for a camera; a camera going away is.
        watch("a", true);
        assert(Look::asks(stage));
        std::erase_if(s.watching, [](const auto &p) { return !p.camera; });
        d.run({});
        assert(Look::asks(stage) && d.asked.empty());
        std::erase_if(s.watching, [](const auto &p) { return p.user_id == "b"; });
        d.run({});
        assert(!Look::asks(stage) && s.watching.size() == 2);
        s.watching[0].state = discord::WatchPicture::State::ended;
        const std::string old = s.watching[0].user_id;
        watch("b", true);
        assert(!Look::asks(stage) && more.size() == 2 && more[0].user_id == old && more[1].user_id == "b" && s.watching.size() == 2);
        // One of them ends while the question is open: that one makes room, the other stays.
        const std::string stays = s.watching[0].user_id, over = s.watching[1].user_id;
        watch("d", true);
        assert(Look::asks(stage));
        s.watching[1].state = discord::WatchPicture::State::ended;
        d.run({});
        assert(!Look::asks(stage) && d.asked.size() == 2 && d.asked[0].kind == Kind::watch_close && d.asked[0].user_id == over &&
               d.asked[1].user_id == "d" && s.watching.size() == 2 && s.watching[0].user_id == stays);
    }

    // Cross, Options, Circle and L2 over streams.
    {
        discord::Snapshot s = call_of({"me", "mira", "theo", "ana", "jo"});
        for (int i : {1, 2, 3}) s.seats["raid"][static_cast<std::size_t>(i)].streaming = true;
        s.seats["raid"][4].camera = true;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};

        // Up from the controls: the nearest tile. Cross on somebody who is live watches, and it comes large.
        d.run({});
        assert(!stage.active() && Look::tiles(stage, s) == 5);
        d.move(Direction::up);
        assert(stage.active() && Look::at(stage) == "ana");
        d.move(Direction::up);
        assert(Look::at(stage) == "mira");
        d.press(Action::confirm);
        assert(s.watching.size() == 1 && s.watching[0].heard && Look::one(stage) && Look::big(stage) == "mira/stream" && Look::at(stage) == "mira");
        // The others stand beside it; one press watches the next, silent.
        d.move(Direction::right);
        assert(Look::at(stage) == "theo");
        d.press(Action::confirm);
        assert(s.watching.size() == 2 && s.watching[0].heard && !s.watching[1].heard && Look::at(stage) == "theo" && Look::big(stage) == "mira/stream");
        // A small one becomes the big one, and its sound comes with it. Only then full screen.
        d.press(Action::confirm);
        assert(Look::big(stage) == "theo/stream" && !Look::full(stage) && !s.watching[0].heard && s.watching[1].heard);
        d.press(Action::confirm);
        assert(Look::full(stage) && stage.covers());
        d.press(Action::west);
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::voice_set && Look::full(stage));
        // Two buttons at once must not reach the hidden controls.
        InputFrame both;
        both.pressed = action_bit(Action::north) | action_bit(Action::confirm);
        assert(d.run(both) && d.asked.size() == 1 && d.asked[0].kind == Kind::voice_set && !Look::full(stage));
        d.press(Action::confirm);
        assert(Look::full(stage));
        d.press(Action::back);
        assert(!Look::full(stage) && stage.active());
        // L2 only while held.
        InputFrame hold;
        hold.trigger_l = 1.0f;
        d.run(hold);
        assert(Look::peeks(stage));
        d.run({});
        assert(!Look::peeks(stage) && !stage.covers());
        // Its menu: listen moves the sound, volume.
        d.press(Action::menu);
        assert(Look::menu(stage));
        d.press(Action::confirm);
        assert(!s.watching[0].heard && !s.watching[1].heard); // off, and on again
        d.press(Action::confirm);
        assert(!s.watching[0].heard && s.watching[1].heard);
        d.move(Direction::down), d.move(Direction::right);
        assert(s.watching[1].volume == 70 && s.watching[0].volume == 60);
        d.press(Action::west);
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::voice_set && Look::menu(stage)); // own mute, in the menu too
        d.press(Action::back);
        // Under L2 the menu does not open unseen; with the menu open L2 shows nothing.
        d.run(hold);
        InputFrame options = hold;
        options.pressed = action_bit(Action::menu);
        d.run(options);
        assert(!Look::menu(stage) && Look::peeks(stage));
        d.run({});
        d.press(Action::menu), d.run(hold);
        assert(Look::menu(stage) && !Look::peeks(stage));
        d.run({}), d.press(Action::back);
        assert(!Look::menu(stage) && !stage.covers());
        // The third: the limit asks, Circle changes nothing, Cross replaces one.
        d.move(Direction::right); // into the column; its top one is mira
        d.move(Direction::up), d.move(Direction::up);
        assert(Look::at(stage) == "mira");
        d.move(Direction::down);
        assert(Look::at(stage) == "ana");
        d.press(Action::confirm);
        assert(Look::asks(stage) && s.watching.size() == 2);
        d.press(Action::back);
        assert(!Look::asks(stage) && s.watching.size() == 2);
        d.press(Action::confirm), d.press(Action::confirm);
        assert(!Look::asks(stage) && s.watching.size() == 2 && d.asked.size() == 2);
        // Asked for, but gone before the answer: nothing is given up for it.
        {
            const auto before = s.watching;
            const auto seats = s.seats["raid"];
            for (auto &seat : s.seats["raid"])
                seat.streaming = true, seat.camera = false;
            d.run({});
            d.move(Direction::down);
            assert(Look::at(stage) == "mira");
            d.press(Action::confirm);
            assert(Look::asks(stage));
            for (auto &seat : s.seats["raid"])
                seat.streaming = std::any_of(before.begin(), before.end(), [&](const auto &p) { return p.user_id == seat.user_id; });
            d.press(Action::confirm);
            assert(!Look::asks(stage) && s.watching.size() == before.size() && s.watching[0].user_id == before[0].user_id && d.asked.empty());
            s.seats["raid"] = seats;
            d.run({});
        }
        // Full screen, and the picture ends while its person stays: nothing is hidden or stuck.
        {
            const auto before = s.watching;
            d.move(Direction::left); // the large one
            assert(Look::at(stage) + "/stream" == Look::big(stage));
            d.press(Action::confirm);
            assert(Look::full(stage));
            std::erase_if(s.watching, [&](const auto &p) { return p.user_id == Look::at(stage); });
            d.run({});
            assert(!Look::full(stage) && !stage.covers() && stage.active());
            s.watching = before;
            d.run({});
        }
        // Down the column, which scrolls, then the controls; up again: the tile that had the focus.
        for (int i = 0; i < 6; ++i)
        {
            d.move(Direction::down);
            assert(!stage.active() || Look::focus_ok(stage, s));
        }
        assert(!stage.active());
        d.move(Direction::up);
        assert(stage.active() && Look::at(stage) == "jo");
        // Circle: full, large, all, the controls, and once more leaves the screen, not the call.
        d.move(Direction::left);
        d.press(Action::confirm);
        assert(Look::full(stage));
        d.press(Action::back);
        assert(!Look::full(stage) && Look::one(stage));
        d.press(Action::back);
        assert(!Look::one(stage) && stage.active());
        d.press(Action::back);
        assert(!stage.active());
        InputFrame leave;
        leave.pressed = action_bit(Action::back);
        assert(!d.run(leave) && d.asked.empty());
    }

    // The first picture comes to a tile with the focus, and one asked for under a menu.
    {
        discord::Snapshot s = call_of({"me", "mira", "theo", "ana", "jo"});
        s.seats["raid"][2].streaming = true;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up), d.move(Direction::up), d.move(Direction::right);
        assert(Look::at(stage) == "theo");
        s.watching = {{"theo", true}};
        d.press(Action::confirm); // meant for what was there before
        assert(d.asked.empty() && !Look::one(stage) && !Look::full(stage) && Look::at(stage) == "theo");
        d.press(Action::confirm);
        assert(d.asked.empty() && Look::one(stage) && Look::big(stage) == "theo/camera");
        d.press(Action::confirm);
        assert(Look::full(stage));
        d.press(Action::back);
        std::vector<discord::Request> more;
        Room::watch(room, s, "mira", false, more);
        d.press(Action::menu);
        assert(Look::menu(stage) && Look::at(stage) == "theo");
        s.watching.push_back({"mira"});
        d.run({});
        assert(Look::menu(stage) && Look::at(stage) == "theo");
        d.press(Action::back);
        d.run({});
        assert(Look::at(stage) == "mira");
        // It is there: nothing to ask. It ended and only its reason stands there: the way out and in again.
        more.clear();
        Room::watch(room, s, "mira", false, more);
        assert(more.empty());
        s.watching.back().state = discord::WatchPicture::State::ended;
        Room::watch(room, s, "mira", false, more);
        assert(!more.empty() && more.back().kind == Kind::watch_open);
        // They stop: back to all, nothing is left over the call.
        s.watching.clear();
        d.run({});
        assert(!Look::one(stage) && !stage.covers() && !Look::menu(stage));
    }

    // Nothing to see: the person's panel. With a picture Options reaches it; a camera is watched; two tiles for both.
    {
        discord::Snapshot s = call_of({"me", "mira"});
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        assert(Look::at(stage) == "mira");
        d.press(Action::confirm);
        assert(Room::panel(room) == 0 && Room::person(room) == "mira" && d.asked.empty());
        d.press(Action::back);
        assert(Room::panel(room) == -1 && stage.active());
        d.press(Action::menu);
        assert(Room::panel(room) == 0);
        d.press(Action::back);
        s.voice.cameras = true;
        s.seats["raid"][1].camera = true;
        d.run({});
        d.press(Action::confirm);
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::watch_open && d.asked[0].content == "camera" && Look::one(stage));
        d.press(Action::menu);
        assert(Look::menu(stage));
        for (int i = 0; i < 4; ++i) d.move(Direction::down); // the last row: their voice
        d.press(Action::confirm);
        assert(!Look::menu(stage) && Room::panel(room) == 0 && Room::person(room) == "mira");
        d.press(Action::back);
        s.watching.push_back({"mira"});
        d.run({});
        assert(Look::tiles(stage, s) == 3);
    }

    // The focus is the person's, not the place's; a press as they leave does nothing.
    {
        discord::Snapshot s = call_of({"me", "mira", "theo", "ana"});
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        auto &seats = s.seats["raid"];
        d.run({});
        d.move(Direction::up);
        assert(Look::at(stage) == "theo");
        seats.insert(seats.begin(), {"new"});
        d.run({});
        assert(Look::at(stage) == "theo");
        seats.erase(seats.begin());
        d.run({});
        assert(Look::at(stage) == "theo");
        seats.erase(seats.begin() + 2);
        d.press(Action::confirm);
        assert(d.asked.empty() && Room::panel(room) == -1 && stage.active() && Look::at(stage) == "ana");
    }

    // Ten people: two pages.
    {
        discord::Snapshot s = call_of({"me", "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8", "p9"});
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        assert(Look::at(stage) == "p6" && Look::shown(stage, s).size() == 9);
        d.press(Action::page_next);
        assert(Look::page(stage) == 1 && Look::at(stage) == "p9");
        const auto last = Look::shown(stage, s);
        assert(last.size() == 1 && last[0].w == screens::tile_grid(1, screens::kTileArea)[0].w);
        d.press(Action::page_prev);
        assert(Look::page(stage) == 0 && Look::at(stage) == "p3"); // our own place cannot be chosen: the nearest
        d.move(Direction::down), d.move(Direction::right), d.move(Direction::right);
        assert(Look::at(stage) == "p8");
        d.move(Direction::right); // off the last column: the same row, or the last tile
        assert(Look::page(stage) == 1 && Look::at(stage) == "p9");
        d.move(Direction::left);
        assert(Look::page(stage) == 0 && Look::at(stage) == "p2");
        d.press(Action::back);
        d.press(Action::page_next); // from the controls too
        assert(!stage.active() && Look::page(stage) == 1);
        d.move(Direction::up);
        assert(Look::at(stage) == "p9");
    }

    // Nobody but me, a call we are not in yet, and somebody who still rings.
    {
        discord::Snapshot s = call_of({"me"});
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        assert(Look::tiles(stage, s) == 1 && !stage.active());
        s.calls = {{"raid", "mira", {"mira"}}};
        d.run({});
        d.move(Direction::up);
        assert(Look::tiles(stage, s) == 2 && !stage.active());
        s.voice = {};
        s.seats["raid"] = {{"mira"}, {"theo"}};
        s.calls.clear();
        d.move(Direction::up);
        assert(Look::tiles(stage, s) == 2 && !stage.active());
        s.voice.state = discord::VoiceState::connecting, s.voice.channel_id = "raid";
        d.move(Direction::up);
        assert(Look::tiles(stage, s) == 2 && !stage.active());
    }

    // A long walk: any press at any time while people, streams and pictures come and go. Once with any number of places,
    // once with three, as a call with cameras has them.
    for (const bool three : {false, true})
    {
        discord::Snapshot s = call_of({"me", "mira", "theo", "ana", "jo"});
        s.voice.cameras = true;
        if (three)
            s.watch_limit = 3, s.watch_each[0] = 1, s.watch_each[1] = 2;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        std::mt19937 dice(1);
        const Action keys[] = {Action::confirm, Action::back, Action::west, Action::north, Action::menu, Action::page_next, Action::page_prev};
        unsigned opened = 0, fulls = 0, questions = 0, menus = 0, panels = 0, joined = 0;
        for (int i = 0; i < 120000; ++i)
        {
            InputFrame in;
            const unsigned roll = dice() % 24;
            if (roll < 7) in.pressed = action_bit(keys[roll]);
            else if (roll < 15) in.nav = static_cast<Direction>(1 + roll % 4);
            in.trigger_l = dice() % 9 ? 0.0f : 1.0f;
            if (dice() % 40 == 0)
            {
                auto &all = s.seats["raid"];
                const std::size_t who = dice() % all.size();
                all[dice() % all.size()].speaking ^= true;
                switch (dice() % 6)
                {
                case 0: all[who].streaming = !all[who].streaming; break;
                case 1: all[who].camera = !all[who].camera; break;
                case 2: if (!s.watching.empty()) s.watching.erase(s.watching.begin() + static_cast<long>(dice() % s.watching.size())); break;
                case 3: if (all.size() > 1 && all[who].user_id != "me") all.erase(all.begin() + static_cast<long>(who)); break;
                case 4:
                    if (three) // one shows only why it ended
                    {
                        if (!s.watching.empty()) s.watching[dice() % s.watching.size()].state = discord::WatchPicture::State::ended;
                        break;
                    }
                    s.watch_limit = 1 + static_cast<int>(dice() % 4);
                    while (static_cast<int>(s.watching.size()) > s.watch_limit) s.watching.pop_back();
                    break;
                default: if (all.size() < 12) all.push_back({"p" + std::to_string(joined++)}), all.back().streaming = true;
                }
            }
            const bool stays = d.run(in);
            if (three) // only a camera is ever asked about, and only cameras are offered
                assert(!Look::asks(stage) || Look::pointed(stage).ends_with("/camera"));
            assert(!three || std::count_if(s.watching.begin(), s.watching.end(), [](const auto &p) { return p.camera; }) <= 2);
            const int control = Room::control(room);
            if (!stays) room.open("raid");
            for (const auto &r : d.asked) assert(r.kind != Kind::voice_leave || control == 4), opened += r.kind == Kind::watch_open;
            if (std::any_of(d.asked.begin(), d.asked.end(), [](const auto &r) { return r.kind == Kind::voice_leave; }))
            {
                const auto keep = s.seats["raid"];
                s.voice.state = discord::VoiceState::connected, s.voice.channel_id = "raid", s.watching.clear();
                s.voice.cameras = true;
                s.seats["raid"] = keep;
                if (keep.empty() || keep[0].user_id != "me") s.seats["raid"].insert(s.seats["raid"].begin(), {"me"});
                room.open("raid");
            }
            fulls += Look::full(stage), questions += Look::asks(stage), menus += Look::menu(stage), panels += Room::panel(room) >= 0;
            assert(!s.watching.empty() || !d.asked.empty() || (!stage.covers() && !Look::one(stage)));
            assert(!stage.active() || Look::asks(stage) || !d.asked.empty() || !stays || Look::focus_ok(stage, s));
        }
        assert(opened > 50 && fulls > 50 && questions > (three ? 0u : 20u) && menus > 50 && panels > 50);
        // Another room: no picture comes along.
        s.watch_limit = 2, s.watching = {{"mira"}};
        discord::Request leave_room;
        leave_room.kind = Kind::voice_leave;
        discord::apply_sample(s, leave_room);
        assert(s.watching.empty());
    }

    // Under the look with L2 nothing is pressed unseen; the big one ends.
    {
        discord::Snapshot s = call_of({"me", "a", "b", "c", "d", "e", "f", "g"});
        s.watching = {{"a"}, {"b"}};
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up), d.move(Direction::up);
        assert(Look::at(stage) == "a");
        d.press(Action::confirm);
        assert(Look::one(stage) && Look::big(stage) == "a/stream");
        d.go(0, 0, Direction::none, 1.0f), d.go(0, action_bit(Action::back), Direction::down, 1.0f);
        assert(stage.active() && Look::one(stage) && Look::peeks(stage) && Look::at(stage) == "a");
        // Full screen knows no look.
        d.go(0), d.go(0, action_bit(Action::confirm)), d.go(0, 0, Direction::none, 1.0f);
        assert(Look::full(stage) && !Look::peeks(stage));
        d.go(0, action_bit(Action::back));
        // The big one is closed, its person stays: the other one is the big one.
        s.watching.erase(s.watching.begin());
        d.go(0);
        assert(Look::big(stage) == "b/stream" && Look::at(stage) == "a");
        // "Make it big" is chosen for the small one when the big one ends: Cross must not land on "Stop watching".
        s.watching = {{"a"}, {"b"}};
        d.go(0);
        assert(Look::big(stage) == "b/stream" && Look::at(stage) == "a");
        d.go(0, action_bit(Action::menu)), d.go(0, 0, Direction::down), d.go(0, 0, Direction::down);
        assert(Look::menu(stage));
        std::erase_if(s.watching, [](const auto &p) { return p.user_id == "b"; });
        d.go(0, action_bit(Action::confirm));
        assert(d.asked.empty() && !Look::menu(stage) && !Look::full(stage));
    }

    // Cameras: who talks gets the big place, and the focus on it stays there; on a small one it goes with that picture.
    {
        discord::Snapshot s = call_of({"me", "a", "b", "c"});
        s.watch_limit = 4;
        s.prefs.call_big_picture = 0;
        s.watching = {{"b", true}, {"c", true}};
        screens::VoiceRoom calls(ink);
        calls.open("raid");
        const auto &st = Room::stage(calls);
        Driver d{calls, s, feedback};
        const auto talk = [&](const std::string &who) { for (auto &seat : s.seats["raid"]) seat.speaking = seat.user_id == who; };
        d.go(0.1f);
        std::vector<discord::Request> asked;
        Room::watch(calls, s, "a", true, asked);
        for (const discord::Request &r : asked) discord::apply_sample(s, r);
        d.go(6.0f);
        assert(Look::one(st) && Look::big(st) == "a/camera" && Look::at(st) == "a");
        talk("b"), d.go(3.0f);
        assert(Look::big(st) == "b/camera" && Look::at(st) == "b" && d.asked.empty()); // no sound moves by itself
        d.go(0, 0, Direction::right);
        const std::string mine = Look::at(st);
        assert(mine != "b");
        talk(mine == "a" ? "c" : "a"), d.go(8.0f);
        assert(Look::big(st) != "b/camera" && Look::big(st) != mine + "/camera" && Look::at(st) == mine);
        // Cross: mine is big and stays; its menu lets go of it.
        d.go(0, action_bit(Action::confirm)), d.go(20.0f);
        assert(Look::big(st) == mine + "/camera" && Look::picked(st) == mine + "/camera");
        d.go(0, action_bit(Action::menu)), d.go(20.0f), d.go(0, action_bit(Action::confirm)); // the first row: Keep it big
        assert(Look::menu(st) && Look::picked(st).empty() && Look::big(st) == mine + "/camera");
        // The row below: which one is big by itself. Left at the first: nothing; Cross goes round.
        d.go(0, 0, Direction::down), d.go(0, 0, Direction::left);
        assert(d.asked.empty());
        d.go(0, 0, Direction::right);
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::set_pref && d.asked[0].content == "call_big_picture" && s.prefs.call_big_picture == 1);
        d.go(0, action_bit(Action::confirm));
        assert(s.prefs.call_big_picture == 2 && Look::menu(st));
        d.go(0, action_bit(Action::back)), talk("b"), d.go(20.0f);
        assert(Look::big(st) == mine + "/camera"); // "I choose"
        s.prefs.call_big_picture = 1, d.go(0.1f);
        assert(Look::big(st) == "b/camera" && Look::at(st) == "b");
        // All as equals: nothing moves. Then Cross on one.
        d.go(0, action_bit(Action::back)), talk("c"), d.go(20.0f);
        assert(!Look::one(st) && Look::at(st) == "b");
        d.go(0, 0, Direction::right), d.go(0, action_bit(Action::confirm));
        assert(Look::big(st) == "c/camera");
        d.go(0, action_bit(Action::menu)), d.go(0, action_bit(Action::confirm)), d.go(0, action_bit(Action::back)); // let go
        assert(Look::picked(st).empty());
        // A press means what was seen: whoever is due in this very moment waits.
        d.go(6.0f), talk("a"), d.go(4.4f);
        const std::string seen = Look::big(st);
        assert(seen == "a/camera" && Look::at(st) == "a");
        talk("b");
        for (int i = 0; i < 400 && Look::big(st) == seen; ++i)
        {
            screens::VoiceRoom copy = calls; // press in this frame, whatever it is
            InputFrame in;
            in.pressed = action_bit(Action::confirm);
            std::vector<discord::Request> none_yet;
            copy.update(s, in, 1.0f / 60.0f, feedback, none_yet);
            assert(Look::full(Room::stage(copy)) && Look::at(Room::stage(copy)) == "a");
            d.go(0);
        }
        assert(Look::big(st) != seen);
        // The same call opened again: what was picked stays. Another one: not.
        d.go(0, 0, Direction::right), d.go(0, action_bit(Action::confirm));
        const std::string pin = Look::picked(st);
        calls.open("raid"), d.go(0.1f);
        assert(!pin.empty() && Look::picked(st) == pin && Look::one(st) && Look::big(st) == pin);
        calls.open("other"), calls.open("raid"), d.go(0.1f);
        assert(Look::picked(st).empty());
        // The picture ends in the moment of a press: it does nothing. Nor when it comes back.
        {
            const auto all = s.watching;
            d.go(0, 0, Direction::up);
            assert(st.active());
            s.watching.clear();
            d.go(0, action_bit(Action::confirm));
            assert(d.asked.empty() && Room::panel(calls) == -1);
            d.go(0.1f), s.watching = all;
            d.go(0, action_bit(Action::confirm));
            assert(d.asked.empty() && !Look::one(st) && !Look::full(st));
        }
        // We go live: a friend's camera is not shown from the first step on, a stream is. An unknown state counts as live.
        {
            const discord::WatchPicture camera{"a", true, discord::WatchPicture::State::playing, 900}, stream{"b", false, discord::WatchPicture::State::playing, 901};
            for (const char *state : {"off", "error", "", "starting", "live", "stopping"})
            {
                s.voice.broadcast = state;
                const bool out = state[0] == 's' || state[0] == 'l';
                assert(screens::WatchStage::drawable(s, camera) == (out ? 0u : 900u) && screens::WatchStage::drawable(s, stream) == 901u);
            }
            s.voice.broadcast.clear();
        }
        // One picture: no rows about which is big.
        s.watching = {{"a", true}};
        calls.open("other"), calls.open("raid"), d.go(1.0f);
        d.go(0, 0, Direction::up), d.go(0, 0, Direction::up);
        assert(Look::at(st) == "a");
        d.go(0, action_bit(Action::confirm)), d.go(0, action_bit(Action::menu)), d.go(0, action_bit(Action::confirm));
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::watch_close);
    }
    // A second tile becomes the only one: the focus goes with its picture.
    {
        discord::Snapshot s = call_of({"me", "a", "b"});
        s.watching = {{"a"}, {"a", true}};
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        assert(Look::at(stage) == "a/camera");
        s.watching.erase(s.watching.begin());
        d.run({});
        assert(Look::at(stage) == "a");
    }

    // The large one goes in the frame of a Cross on a small one: that one comes large by itself, not full.
    // From all to one large: the picture of the tile that was shown, by Cross or asked for.
    {
        discord::Snapshot s = call_of({"me", "a", "b"});
        s.watching = {{"a"}, {"b"}};
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        assert(Look::at(stage) == "b");
        d.press(Action::confirm), d.move(Direction::right);
        assert(Look::big(stage) == "b/stream" && Look::at(stage) == "a");
        s.watching.pop_back();
        d.press(Action::confirm);
        assert(Look::big(stage) == "a/stream" && !Look::full(stage) && d.asked.empty());
        // Both pictures of one person: the tile's own is taken.
        d.press(Action::back);
        s.watching = {{"a"}, {"a", true}};
        d.run({});
        d.move(Direction::down), d.move(Direction::down), d.move(Direction::up);
        d.move(Direction::left);
        assert(!Look::one(stage) && Look::at(stage) == "a/camera");
        d.press(Action::confirm);
        assert(Look::big(stage) == "a/camera");
        d.press(Action::back);
        std::vector<discord::Request> more;
        Room::watch(room, s, "a", false, more);
        d.run({});
        assert(more.empty() && Look::one(stage) && Look::big(stage) == "a/stream");
    }

    // A picture that has ended: Cross never makes its reason large; it watches again while they are live.
    {
        discord::Snapshot s = call_of({"me", "a"});
        s.seats["raid"][1].streaming = true;
        s.watching = {{"a"}};
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        s.watching[0].state = discord::WatchPicture::State::ended;
        d.press(Action::confirm);
        assert(d.asked.empty() && !Look::one(stage) && !Look::full(stage));
        d.press(Action::confirm);
        assert(d.asked.size() == 1 && d.asked[0].kind == Kind::watch_open && !Look::one(stage) && !Look::full(stage));
        s.seats["raid"][1].streaming = false;
        d.run({});
        d.press(Action::confirm);
        assert(d.asked.empty() && !Look::one(stage) && !Look::full(stage) && Room::panel(room) == -1);
    }

    // Which one makes room: the picture pointed at, wherever it stands now; gone, the press does nothing.
    {
        discord::Snapshot s = call_of({"me", "a", "b", "c"});
        for (int i : {1, 2, 3}) s.seats["raid"][static_cast<std::size_t>(i)].streaming = true;
        s.watching = {{"a"}, {"b"}};
        s.watching[0].heard = true;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        std::vector<discord::Request> more;
        d.run({});
        Room::watch(room, s, "c", false, more);
        d.run({});
        assert(Look::asks(stage) && Look::pointed(stage) == "b/stream" && more.empty());
        std::swap(s.watching[0], s.watching[1]);
        d.press(Action::confirm);
        assert(d.asked.size() == 2 && d.asked[0].kind == Kind::watch_close && d.asked[0].user_id == "b" && d.asked[1].user_id == "c");
        Room::watch(room, s, "b", false, more);
        d.run({});
        assert(Look::pointed(stage) == "c/stream");
        s.watching[1].user_id = "x";
        d.press(Action::confirm);
        assert(d.asked.empty() && Look::asks(stage) && Look::pointed(stage) == "a/stream");
        d.press(Action::confirm);
        assert(d.asked.size() == 2 && d.asked[0].user_id == "a" && d.asked[1].user_id == "b");
    }

    // Another room on the screen: its people from the first frame. A watched picture stays reachable after everybody
    // else has left. The volume row of a panel stays the chosen one when the Watch row above it goes.
    {
        discord::Snapshot s = call_of({"me", "mira"});
        s.seats["other"] = {{"x"}, {"y"}, {"z"}};
        s.seats["raid"][1].streaming = true;
        screens::VoiceRoom room(ink);
        room.open("raid");
        const auto &stage = Room::stage(room);
        Driver d{room, s, feedback};
        d.run({});
        d.move(Direction::up);
        d.press(Action::menu);
        d.move(Direction::down);
        assert(Room::panel(room) == 1);
        s.seats["raid"][1].streaming = false;
        d.press(Action::confirm);
        assert(Room::panel(room) == 0 && d.asked.empty());
        d.press(Action::back), d.press(Action::back);
        room.open("other");
        assert(Look::tiles(stage, s) == 3);
        room.open("raid");
        d.run({});
        s.watching = {{"mira"}};
        s.seats["raid"] = {{"me"}};
        d.run({});
        d.move(Direction::up);
        assert(stage.active() && Look::at(stage) == "mira");
        d.press(Action::confirm);
        assert(Look::big(stage) == "mira/stream");
    }
    std::printf("watch stage: ok\n");
}
