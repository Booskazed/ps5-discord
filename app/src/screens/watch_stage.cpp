// ps5-discord - The tiles of a call (see watch_stage.hpp).
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "screens/watch_stage.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/i18n.hpp"
#include "screens/style.hpp"
#include "ui/widgets.hpp"

namespace screens
{

void toggle(DrawList &list, float right, float cy, bool on);
void slider(DrawList &list, const Ink &ink, float right, float cy, float level, int percent, int maximum);

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;
using hui::audio::Cue;

namespace
{

constexpr float kTileRadius = 28.0f;
// On a picture the ground is always dark, whatever the theme: its own green, not the one for a white page.
const Color kSpeaks = Color::rgb(0x43e07f);
const Color kChip = Color::rgb(0x0a0b0f, 0.72f);

std::string key_of(const std::string &user, bool camera)
{
    return user + (camera ? "/camera" : "/stream");
}

std::string key_of(const discord::WatchPicture &p)
{
    return key_of(p.user_id, p.camera);
}

std::string name_of(const discord::Snapshot &s, const std::string &user)
{
    const discord::User *u = discord::find_user(s, user);
    return u ? u->name : std::string(T("Someone"));
}

discord::Request ask(discord::Request::Kind kind, const std::string &user, bool camera)
{
    discord::Request r;
    r.kind = kind;
    r.user_id = user;
    r.content = camera ? "camera" : "stream";
    return r;
}

bool ended(const discord::WatchPicture *p) // only the reason why it ended stands there
{
    return p && p->state == discord::WatchPicture::State::ended;
}

// The pictures one of which has to make room for another stream or camera; none: there is a place. A kind with places of
// its own is asked about its own pictures only.
std::vector<const discord::WatchPicture *> in_the_way(const discord::Snapshot &s, bool camera)
{
    const int each = s.watch_each[camera];
    std::vector<const discord::WatchPicture *> all, kind;
    for (const discord::WatchPicture &p : s.watching)
    {
        all.push_back(&p);
        if (p.camera == camera)
            kind.push_back(&p);
    }
    if (each && static_cast<int>(kind.size()) >= each)
        return kind;
    if (static_cast<int>(all.size()) < s.watch_limit)
        return {};
    return each && !kind.empty() ? kind : all;
}

BigPicture rule_of(const discord::Snapshot &s)
{
    return static_cast<BigPicture>(std::clamp(s.prefs.call_big_picture, 0, 2));
}

void pin_icon(DrawList &list, float cx, float cy, float s, Color c)
{
    list.rounded_rect({cx - s * 0.2f, cy - s * 0.5f, s * 0.4f, s * 0.45f}, s * 0.08f, c);
    list.line(cx - s * 0.34f, cy, cx + s * 0.34f, cy, s * 0.14f, c);
    list.line(cx, cy, cx, cy + s * 0.5f, s * 0.1f, c);
}

float live_chip_width(const Ink &ink, float size)
{
    return ink.fonts.display.measure(T("LIVE"), size) + size;
}

// "LIVE" on the accent; returns its width.
float live_chip(DrawList &list, const Ink &ink, float x, float cy, float size)
{
    const float w = live_chip_width(ink, size);
    list.rounded_rect({x, cy - size * 0.75f, w, size * 1.5f}, size * 0.4f, kAccent);
    ui::text(list, ink.fonts.display, T("LIVE"), x + w * 0.5f, cy + size * 0.36f, size, kOnAccent, gfx::Align::center);
    return w;
}

} // namespace

discord::User person_for(const discord::Snapshot &s, const std::string &id)
{
    if (const discord::User *u = discord::find_user(s, id))
        return *u;
    discord::User u;
    u.id = id;
    u.name = T("Someone");
    return u;
}

const discord::VoiceSeat *WatchStage::seat_of(const discord::Snapshot &s, const std::string &user) const
{
    if (const auto seats = s.seats.find(channel_); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
            if (seat.user_id == user)
                return &seat;
    return nullptr;
}

// Everyone in the room: those in voice, then those a call still rings.
std::vector<WatchStage::Item> WatchStage::items(const discord::Snapshot &s) const
{
    std::vector<Item> out;
    const auto add = [&](const std::string &user, const discord::VoiceSeat *seat) {
        const discord::WatchPicture *stream = nullptr, *camera = nullptr;
        for (const discord::WatchPicture &p : s.watching)
            if (p.user_id == user)
                (p.camera ? camera : stream) = &p;
        out.push_back({user, user, seat, stream ? stream : camera});
        if (stream && camera)
            out.push_back({user + "/camera", user, seat, camera});
    };
    if (const auto seats = s.seats.find(channel_); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
            add(seat.user_id, &seat);
    if (const discord::Call *call = discord::call_in(s, channel_))
        for (const std::string &id : call->ringing)
            if (find(out, id) < 0)
                add(id, nullptr);
    // Who has left while their picture is still listed keeps a tile: it stays reachable.
    if (channel_ == s.voice.channel_id)
        for (const discord::WatchPicture &p : s.watching)
            if (find(out, p.user_id) < 0)
                add(p.user_id, nullptr);
    return out;
}

int WatchStage::find(const std::vector<Item> &all, const std::string &key) const
{
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].key == key)
            return static_cast<int>(i);
    return -1;
}

int WatchStage::showing(const std::vector<Item> &all, const std::string &picture) const
{
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].picture && key_of(*all[i].picture) == picture)
            return static_cast<int>(i);
    return -1;
}

std::vector<WatchStage::Row> WatchStage::rows(const discord::Snapshot &s, const Item &item) const
{
    std::vector<Row> out;
    if (!item.picture->camera)
        out = {Row::volume};
    if (!item.picture->camera && s.watch_each[0] != 1) // which one of several is heard
        out.insert(out.begin(), Row::listen);
    if (!one_ || key_of(*item.picture) != big_)
    {
        if (!ended(item.picture))
            out.push_back(Row::bigger);
    }
    else if (s.watching.size() > 1 && rule_of(s) != BigPicture::by_hand)
        out.push_back(Row::keep);
    if (s.watching.size() > 1)
        out.push_back(Row::rule);
    out.push_back(Row::stop);
    if (person_ok(s, item))
        out.push_back(Row::person);
    return out;
}

// Beside the large one: the other pictures first, then the rest as they sit.
std::vector<int> WatchStage::sides(const std::vector<Item> &all) const
{
    const int big = showing(all, big_);
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(all.size()); ++i)
        if (i != big)
            out.push_back(i);
    const auto rank = [&](int i) {
        const discord::WatchPicture *p = all[static_cast<std::size_t>(i)].picture;
        return p ? order_.place(key_of(*p)) : static_cast<std::size_t>(-1);
    };
    std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return rank(a) < rank(b); });
    return out;
}

std::vector<Rect> WatchStage::arranged(const std::vector<Item> &all) const
{
    std::vector<Rect> out(all.size());
    if (const int big = one_ ? showing(all, big_) : -1; big >= 0)
    {
        const std::vector<int> side = sides(all);
        const auto places = tile_side(kTileArea, side.size());
        out[static_cast<std::size_t>(big)] = places[0];
        for (std::size_t i = 0; i < 3 && side_first_ + i < side.size(); ++i)
            out[static_cast<std::size_t>(side[side_first_ + i])] = places[i + 1];
        return out;
    }
    const std::size_t first = page_ * kTilePage;
    if (first >= all.size())
        return out;
    const std::size_t n = std::min(kTilePage, all.size() - first);
    const auto places = tile_grid(n, kTileArea);
    for (std::size_t i = 0; i < n; ++i)
        out[first + i] = places[i];
    return out;
}

bool WatchStage::person_ok(const discord::Snapshot &s, const Item &item) const
{
    return item.seat && eligible(s, channel_, item.user);
}

bool WatchStage::choosable(const discord::Snapshot &s, const Item &item) const
{
    return item.picture || person_ok(s, item);
}

// What Cross can watch on a tile without a picture, or whose picture has ended: -1 nothing, 0 their stream, 1 their camera.
int WatchStage::offered(const discord::Snapshot &s, const Item &item) const
{
    if ((item.picture && !ended(item.picture)) || !person_ok(s, item) || s.watch_limit <= 0)
        return -1;
    const auto seen = [&](bool camera) {
        return std::any_of(s.watching.begin(), s.watching.end(), [&](const discord::WatchPicture &p) {
            return p.user_id == item.user && p.camera == camera && !ended(&p);
        });
    };
    return item.seat->streaming && !seen(false) ? 0 : s.voice.cameras && item.seat->camera && !seen(true) ? 1 : -1;
}

int WatchStage::nearest(const discord::Snapshot &s, const std::vector<Item> &all, const std::vector<Rect> &places, float x, float y) const
{
    int best = -1;
    float distance = 0.0f;
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        const float dx = places[i].cx() - x, dy = places[i].cy() - y, d = dx * dx + dy * dy;
        if (places[i].w > 0.0f && choosable(s, all[i]) && (best < 0 || d < distance))
            best = static_cast<int>(i), distance = d;
    }
    return best;
}

// Off the side of a page: the same row of the next one, else its last tile.
int WatchStage::turn(const discord::Snapshot &s, const std::vector<Item> &all, int at, int dx)
{
    const std::size_t was = page_;
    if ((dx < 0 && !page_) || (dx > 0 && (page_ + 1) * kTilePage >= all.size()))
        return -1;
    const auto columns = [](const std::vector<Rect> &places, std::size_t first) {
        std::size_t n = 1;
        while (first + n < places.size() && places[first + n].y == places[first].y)
            ++n;
        return n;
    };
    const std::size_t row = (static_cast<std::size_t>(at) - page_ * kTilePage) / columns(arranged(all), page_ * kTilePage);
    page_ = dx > 0 ? page_ + 1 : page_ - 1;
    const std::vector<Rect> places = arranged(all);
    const std::size_t first = page_ * kTilePage, n = std::min(kTilePage, all.size() - first), cols = columns(places, first);
    const std::size_t i = first + (row * cols >= n ? n - 1 : dx > 0 ? row * cols : std::min(n, (row + 1) * cols) - 1);
    const int best = choosable(s, all[i]) ? static_cast<int>(i) : nearest(s, all, places, places[i].cx(), places[i].cy());
    if (best < 0)
        page_ = was;
    return best;
}

// The page and the column follow the focus.
void WatchStage::reveal(const discord::Snapshot &s, const std::vector<Item> &all)
{
    const int at = find(all, at_);
    shows_.clear();
    large_ = over_ = false;
    if (at >= 0)
    {
        const Item &item = all[static_cast<std::size_t>(at)];
        shows_ = item.picture ? key_of(*item.picture) : std::to_string(offered(s, item));
        large_ = one_ && item.picture && key_of(*item.picture) == big_;
        over_ = ended(item.picture);
    }
    if (!one_ && active_ && at >= 0)
        page_ = static_cast<std::size_t>(at) / kTilePage;
    page_ = std::min(page_, all.empty() ? 0 : (all.size() - 1) / kTilePage);
    const std::vector<int> side = one_ ? sides(all) : std::vector<int>();
    if (const auto chosen = std::find(side.begin(), side.end(), at); active_ && chosen != side.end())
    {
        const std::size_t i = static_cast<std::size_t>(chosen - side.begin());
        side_first_ = std::clamp(side_first_, i > 2 ? i - 2 : 0, i);
    }
    side_first_ = std::min(side_first_, side.size() > 3 ? side.size() - 3 : 0);
}

// The one to follow, by the user's own press: its sound comes with it. A camera has none, so the sound stays.
void WatchStage::bigger(const Item &item, bool keeps, std::vector<discord::Request> &requests)
{
    big_ = key_of(*item.picture);
    order_.pick(big_, keeps);
    one_ = true;
    if (item.picture->camera || item.picture->heard)
        return;
    discord::Request r = ask(discord::Request::Kind::watch_listen, item.user, false);
    r.on = true;
    requests.push_back(r);
}

void WatchStage::reset(bool same_call, const std::string &channel)
{
    channel_ = channel;
    at_ = shows_ = big_ = full_ = menu_ = ask_user_ = ask_at_ = want_ = person_ = {};
    active_ = peek_ = large_ = over_ = false;
    one_ = same_call && !order_.picked().empty(); // what was pinned is shown large again
    page_ = side_first_ = 0;
    places_.clear();
    glow_.clear();
    if (!same_call)
        order_.reset();
}

bool WatchStage::enter(const discord::Snapshot &s, float x)
{
    const std::vector<Item> all = items(s);
    const std::vector<Rect> places = arranged(all);
    int at = find(all, at_);
    if (at < 0 || places[static_cast<std::size_t>(at)].w <= 0.0f || !choosable(s, all[static_cast<std::size_t>(at)]))
        at = nearest(s, all, places, x, kTileArea.y + kTileArea.h);
    if (at < 0)
        return false;
    at_ = all[static_cast<std::size_t>(at)].key;
    active_ = true;
    reveal(s, all);
    return true;
}

void WatchStage::watch(const discord::Snapshot &s, const std::string &user, bool camera, std::vector<discord::Request> &requests)
{
    const auto here = std::find_if(s.watching.begin(), s.watching.end(),
                                   [&](const discord::WatchPicture &p) { return p.user_id == user && p.camera == camera; });
    want_ = key_of(user, camera);
    if (here != s.watching.end() && here->state != discord::WatchPicture::State::ended)
        return; // the next tick goes there
    if (here != s.watching.end()) // only the reason why it ended stands there: its place is free
        return requests.push_back(ask(discord::Request::Kind::watch_open, user, camera));
    const std::vector<const discord::WatchPicture *> way = in_the_way(s, camera);
    if (way.empty())
    {
        if (s.watch_limit > 0) // 0: no place at all
            requests.push_back(ask(discord::Request::Kind::watch_open, user, camera));
        return;
    }
    // A kind with one place, or a picture that shows only why it ended: the new one takes it, there is nothing to ask.
    if (const int each = s.watch_each[camera]; each)
        if (const auto over = std::find_if(way.begin(), way.end(), [](const discord::WatchPicture *p) { return ended(p); });
            each == 1 || over != way.end())
        {
            const discord::WatchPicture &old = **(over != way.end() ? over : way.begin());
            requests.push_back(ask(discord::Request::Kind::watch_close, old.user_id, old.camera));
            return requests.push_back(ask(discord::Request::Kind::watch_open, user, camera));
        }
    ask_user_ = user;
    ask_camera_ = camera;
    // Points at the one that costs least to lose: the newest that is not heard.
    ask_at_ = key_of(*way.front());
    for (const discord::WatchPicture *p : way)
        if (!p->heard)
            ask_at_ = key_of(*p);
}

void WatchStage::follow(const discord::Snapshot &s, bool hold, float dt)
{
    std::vector<StageOrder::Picture> all;
    for (const discord::WatchPicture &p : s.watching)
        if (const discord::VoiceSeat *seat = seat_of(s, p.user_id); seat || channel_ == s.voice.channel_id) // as in items()
            all.push_back({key_of(p), p.user_id, p.camera, p.heard, seat && seat->speaking, ended(&p)});
    if (const auto seats = s.seats.find(channel_); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
        {
            float &glow = glow_[seat.user_id]; // quick to come, slower to go: it does not flicker between words
            glow = std::clamp(glow + (seat.speaking ? 10.0f : -4.0f) * dt, 0.0f, 1.0f);
        }
    std::erase_if(glow_, [&](const auto &g) { return !seat_of(s, g.first); });
    // Under a menu, a question or a full picture a change would come unseen; in the grid there is no big one.
    order_.step(all, rule_of(s), hold || !one_ || !menu_.empty() || !ask_at_.empty() || !full_.empty() || peek_, dt);
}

void WatchStage::tick(const discord::Snapshot &s, const std::string &channel, const hui::InputFrame &input, bool covered, float dt)
{
    bool gone = false;
    if ((!channel_.empty() && channel != channel_) || (live_ && !s.voice.active())) // another call, or this one is over
    {
        gone = active();
        reset();
    }
    channel_ = channel;
    live_ = s.voice.active();
    const float l2 = input.trigger_l;
    // Before anything may change: a press means what the user has just seen.
    const bool pressed = input.nav != Direction::none || input.is_pressed(Action::confirm) || input.is_pressed(Action::back) ||
                         input.is_pressed(Action::menu) || input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev);
    if (active_ && (pressed || l2 > 0.3f))
        order_.touched();
    follow(s, covered || pressed, dt);
    // What it was meant for may end or leave in this very moment, or a picture asked for come: then it does nothing.
    const std::string before = aim();
    settle(s, covered, l2, dt);
    slipped_ = pressed && (gone || aim() != before);
}

// What a press is for just now. A menu knows itself when its rows change as its picture becomes the large one.
std::string WatchStage::aim() const
{
    if (!active_)
        return {};
    return at_ + ' ' + shows_ + ' ' + menu_ + ' ' + full_ + ' ' + ask_at_ + (one_ ? " 1" : " ") + (large_ && menu_.empty() ? "L" : "") + (over_ ? "E" : "");
}

void WatchStage::settle(const discord::Snapshot &s, bool covered, float l2, float dt)
{
    const std::vector<Item> all = items(s);
    if (menu_.empty() && full_.empty()) // not under a menu or a full picture: those belong to at_
        if (const int i = showing(all, want_); i >= 0 && !ended(all[static_cast<std::size_t>(i)].picture))
        {
            if (!one_)
                order_.pick(want_, false);
            one_ = active_ = true;
            at_ = all[static_cast<std::size_t>(i)].key;
            want_.clear();
        }
    if (std::none_of(all.begin(), all.end(), [](const Item &item) { return item.picture; }))
        one_ = false; // the last picture went
    if (one_)
    {
        // The focus on the big place stays there; on a small picture it goes with that one.
        const int was = showing(all, big_), now = showing(all, order_.big());
        if (was >= 0 && now >= 0 && at_ == all[static_cast<std::size_t>(was)].key && order_.picked().empty())
            at_ = all[static_cast<std::size_t>(now)].key;
        big_ = order_.big();
    }
    else
        big_.clear();
    if (showing(all, menu_) < 0)
        menu_.clear();
    if (showing(all, full_) < 0)
        full_.clear();
    page_ = std::min(page_, all.empty() ? 0 : (all.size() - 1) / kTilePage);
    if (const int at = find(all, at_); active_ && (at < 0 || !choosable(s, all[static_cast<std::size_t>(at)])))
    {
        // The same picture under another key (a second tile became the only one), else the same person, else the
        // nearest one to where it stood.
        int next = showing(all, shows_);
        if (next < 0)
            next = find(all, at_.substr(0, at_.find('/')));
        if (next < 0 || !choosable(s, all[static_cast<std::size_t>(next)]))
        {
            const auto old = places_.find(at_);
            const Rect r = old == places_.end() ? kTileArea
                                                : Rect{old->second.x.target, old->second.y.target, old->second.w.target, old->second.h.target};
            next = nearest(s, all, arranged(all), r.cx(), r.cy());
        }
        if (next >= 0)
            at_ = all[static_cast<std::size_t>(next)].key;
        else
            active_ = false;
    }
    reveal(s, all);
    const int at = find(all, at_);
    peek_ = active_ && !covered && ask_at_.empty() && menu_.empty() && full_.empty() && at >= 0 && !over_ && all[static_cast<std::size_t>(at)].picture &&
            l2 > (peek_ ? 0.3f : 0.5f);
    // A new tile grows out of its middle.
    const std::vector<Rect> places = arranged(all);
    std::erase_if(places_, [&](const auto &p) {
        const int i = find(all, p.first);
        return i < 0 || places[static_cast<std::size_t>(i)].w <= 0.0f;
    });
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        if (places[i].w <= 0.0f)
            continue;
        const auto [place, fresh] = places_.try_emplace(all[i].key);
        if (fresh)
            place->second.snap(places[i].inset(places[i].h * 0.08f));
        place->second.target(places[i]);
        place->second.update(dt);
    }
}

WatchStage::Result WatchStage::update(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                                      std::vector<discord::Request> &requests)
{
    using Kind = discord::Request::Kind;
    const std::vector<Item> all = items(s);
    const int at = find(all, at_);
    const int dx = input.nav == Direction::left ? -1 : input.nav == Direction::right ? 1 : 0;
    const int dy = input.nav == Direction::up ? -1 : input.nav == Direction::down ? 1 : 0;

    if (!ask_at_.empty()) // which one makes room?
    {
        const std::vector<const discord::WatchPicture *> way = in_the_way(s, ask_camera_);
        const int n = static_cast<int>(way.size());
        int here = 0;
        while (here < n && key_of(*way[static_cast<std::size_t>(here)]) != ask_at_)
            ++here;
        const discord::VoiceSeat *seat = seat_of(s, ask_user_);
        if (!seat || !(ask_camera_ ? seat->camera : seat->streaming) || s.watch_limit <= 0) // gone while the question was open
        {
            feedback.play(Cue::modal_close);
            ask_at_.clear();
            want_.clear();
        }
        else if (!n || (s.watch_each[ask_camera_] && std::any_of(way.begin(), way.end(), [](const discord::WatchPicture *p) { return ended(p); })))
        { // one ended meanwhile: nothing has to make room any more
            ask_at_.clear();
            watch(s, std::string(ask_user_), ask_camera_, requests);
        }
        else if (here == n) // the one pointed at is gone: the press was for it, so only the choice moves
            ask_at_ = key_of(*way.front());
        else if (dx)
        {
            const int next = std::clamp(here + dx, 0, n - 1);
            feedback.play(next == here ? Cue::error : Cue::focus);
            ask_at_ = key_of(*way[static_cast<std::size_t>(next)]);
        }
        else if (input.is_pressed(Action::confirm))
        {
            const discord::WatchPicture &p = *way[static_cast<std::size_t>(here)];
            requests.push_back(ask(Kind::watch_close, p.user_id, p.camera));
            requests.push_back(ask(Kind::watch_open, ask_user_, ask_camera_));
            feedback.play(Cue::toggle);
            ask_at_.clear();
        }
        else if (input.is_pressed(Action::back))
        {
            feedback.play(Cue::modal_close);
            ask_at_.clear();
            want_.clear();
        }
        return Result::used;
    }
    if (active_ && !menu_.empty())
        if (const int of = showing(all, menu_); of >= 0)
        {
            const Item &item = all[static_cast<std::size_t>(of)];
            const std::vector<Row> list = rows(s, item);
            // The rows change under it when this one becomes the big one by itself: never another action at the same place.
            const auto chosen = std::find(list.begin(), list.end(), menu_action_);
            if (chosen == list.end())
            {
                menu_.clear();
                feedback.play(Cue::modal_close);
                return Result::used;
            }
            menu_row_ = static_cast<int>(chosen - list.begin());
            const Row row = *chosen;
            if (dy)
            {
                const int next = std::clamp(menu_row_ + dy, 0, static_cast<int>(list.size()) - 1);
                feedback.play(next == menu_row_ ? Cue::error : Cue::focus);
                menu_row_ = next;
                menu_action_ = list[static_cast<std::size_t>(next)];
            }
            else if (row == Row::volume && dx)
            {
                discord::Request r = ask(Kind::watch_volume, item.user, false);
                r.value = std::clamp(item.picture->volume + 10 * dx, 0, 200);
                if (r.value != item.picture->volume)
                    requests.push_back(r), feedback.play(Cue::slider);
            }
            else if (row == Row::rule && (dx || input.is_pressed(Action::confirm)))
            {
                const int is = static_cast<int>(rule_of(s)), next = dx ? std::clamp(is + dx, 0, 2) : (is + 1) % 3;
                feedback.play(next == is ? Cue::error : Cue::toggle);
                if (next != is)
                {
                    discord::Request r;
                    r.kind = Kind::set_pref;
                    r.content = "call_big_picture";
                    r.value = next;
                    requests.push_back(r);
                }
            }
            else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
            {
                menu_.clear();
                feedback.play(Cue::modal_close);
            }
            else if (input.is_pressed(Action::confirm) && row != Row::volume)
            {
                if (row == Row::listen)
                {
                    discord::Request r = ask(Kind::watch_listen, item.user, false);
                    r.on = !item.picture->heard; // the core silences the other one
                    requests.push_back(r);
                }
                else if (row == Row::bigger)
                    bigger(item, rule_of(s) != BigPicture::by_hand, requests);
                else if (row == Row::keep)
                    order_.picked().empty() ? order_.pick(big_) : order_.let_go();
                else if (row == Row::stop)
                    requests.push_back(ask(Kind::watch_close, item.user, item.picture->camera));
                if (row != Row::listen && row != Row::keep)
                    menu_.clear();
                feedback.play(Cue::toggle);
                reveal(s, all);
                if (row == Row::person)
                {
                    person_ = item.user;
                    return Result::person;
                }
            }
            return Result::used;
        }
    menu_.clear();

    if (!full_.empty())
    {
        if (input.is_pressed(Action::back) || input.is_pressed(Action::confirm))
        {
            full_.clear();
            feedback.play(Cue::back);
        }
        else if (dx) // the next picture, still full
        {
            for (int i = showing(all, full_) + dx; i >= 0 && i < static_cast<int>(all.size()); i += dx)
                if (const Item &next = all[static_cast<std::size_t>(i)]; next.picture)
                {
                    at_ = next.key;
                    full_ = key_of(*next.picture);
                    reveal(s, all);
                    feedback.play(Cue::focus);
                    break;
                }
        }
        return Result::used;
    }
    if (peek_) // what is pressed under it would happen unseen
        return Result::used;
    const bool forward = input.is_pressed(Action::page_next);
    if (!one_ && all.size() > kTilePage && (forward || input.is_pressed(Action::page_prev)))
    {
        if (forward ? (page_ + 1) * kTilePage >= all.size() : !page_)
        {
            feedback.play(Cue::error);
            return Result::used;
        }
        const std::size_t slot = active_ && at >= 0 ? static_cast<std::size_t>(at) % kTilePage : 0;
        page_ = forward ? page_ + 1 : page_ - 1;
        if (active_) // the same place on the new page
        {
            const std::vector<Rect> places = arranged(all);
            const std::size_t i = std::min(page_ * kTilePage + slot, all.size() - 1);
            const int next = choosable(s, all[i]) ? static_cast<int>(i) : nearest(s, all, places, places[i].cx(), places[i].cy());
            if (next >= 0)
                at_ = all[static_cast<std::size_t>(next)].key;
            else
                active_ = false;
        }
        reveal(s, all);
        feedback.play(Cue::flip);
        return Result::used;
    }
    if (!active_ || at < 0)
        return Result::idle;
    const Item &item = all[static_cast<std::size_t>(at)];
    if (dx || dy)
    {
        const std::vector<Rect> places = arranged(all);
        const std::vector<int> side = one_ ? sides(all) : std::vector<int>();
        const auto column = std::find(side.begin(), side.end(), at);
        int best = -1;
        if (column != side.end())
        {
            // The column scrolls: up and down go by its order, not by what is on the screen.
            if (dx < 0)
                best = showing(all, big_);
            for (int i = static_cast<int>(column - side.begin()) + dy; dy && i >= 0 && i < static_cast<int>(side.size()); i += dy)
                if (choosable(s, all[static_cast<std::size_t>(side[static_cast<std::size_t>(i)])]))
                {
                    best = side[static_cast<std::size_t>(i)];
                    break;
                }
        }
        else
        {
            // The nearest one in that direction, by the middle of each.
            const Rect from = places[static_cast<std::size_t>(at)];
            float distance = 0.0f;
            for (std::size_t i = 0; i < places.size(); ++i)
            {
                const float x = places[i].cx() - from.cx(), y = places[i].cy() - from.cy();
                const float along = dx ? x * static_cast<float>(dx) : y * static_cast<float>(dy), beside = dx ? y : x;
                if (places[i].w <= 0.0f || !choosable(s, all[i]) || along < 1.0f || (dy && std::fabs(beside) > along * 2.0f))
                    continue;
                const float d = along * along + 4.0f * beside * beside;
                if (best < 0 || d < distance)
                    best = static_cast<int>(i), distance = d;
            }
            if (best < 0 && dx && !one_)
                best = turn(s, all, at, dx);
        }
        if (best >= 0)
            at_ = all[static_cast<std::size_t>(best)].key;
        else if (dy > 0)
            active_ = false; // down to the controls
        feedback.play(best >= 0 || dy > 0 ? Cue::focus : Cue::error);
        reveal(s, all);
        return Result::used;
    }
    const bool confirm = input.is_pressed(Action::confirm);
    const bool over = ended(item.picture);
    if (confirm && item.picture && !over)
    {
        if (one_ && key_of(*item.picture) == big_)
            full_ = big_, feedback.play(Cue::open);
        else
            bigger(item, rule_of(s) != BigPicture::by_hand, requests), feedback.play(Cue::select);
        reveal(s, all);
    }
    else if (const int live = offered(s, item); confirm && live >= 0)
        watch(s, item.user, live == 1, requests), feedback.play(Cue::toggle);
    else if (confirm && over) // nothing to make large
        feedback.play(Cue::error);
    else if (input.is_pressed(Action::menu) && item.picture)
    {
        menu_ = key_of(*item.picture);
        menu_row_ = 0;
        menu_action_ = rows(s, item).front();
        peek_ = false;
        feedback.play(Cue::modal_open);
    }
    else if (confirm || input.is_pressed(Action::menu)) // nothing to see: their voice
    {
        person_ = item.user;
        return Result::person;
    }
    else if (input.is_pressed(Action::back))
    {
        if (one_)
            one_ = false;
        else
            active_ = false;
        feedback.play(Cue::back);
        reveal(s, all);
    }
    return Result::used; // nothing pressed over the tiles reaches the controls below
}

// whole: all of it, with black beside it where the shape differs. A camera may lose its edges, a game never does.
void WatchStage::picture(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r, float radius, bool whole) const
{
    const discord::WatchPicture &p = *item.picture;
    list.rounded_rect(r, radius, Color::rgb(0x0a0b0f));
    const std::uint32_t texture = drawable(s, p);
    if (!texture)
    {
        const discord::User *u = discord::find_user(s, item.user);
        const float face = std::min(76.0f, r.h * 0.2f), size = std::clamp(r.w * 0.045f, 20.0f, 30.0f);
        if (u)
        {
            discord::User who = *u;
            who.voice_room.clear();
            avatar(list, ink_, who, r.cx(), r.cy() - face * 0.4f - size * 0.8f, face, false);
        }
        const std::string line = hidden(s, p) && p.state != discord::WatchPicture::State::ended ? std::string(T("Camera hidden while you're live"))
                                 : p.state != discord::WatchPicture::State::ended ? std::string(T("Connecting…"))
                                 : !p.error.empty() ? p.error
                                 : p.camera ? Tf("{0} turned the camera off", {name_of(s, item.user)})
                                            : Tf("{0} stopped streaming", {name_of(s, item.user)});
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, size, r.w - 30.0f), r.cx(), r.cy() + face * 0.6f + size, size,
                 kLetter, gfx::Align::center);
        return;
    }
    const Fitted f = picture_in(r, p.aspect, p.camera, whole);
    list.image(texture, f.at, f.part, Color::rgb(0xffffff), f.at.w == r.w && f.at.h == r.h ? radius : 0.0f);
}

// The name on a tile, with what there is to know about it.
void WatchStage::chip(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r) const
{
    const float size = r.w > 900.0f ? 30.0f : r.w > 500.0f ? 26.0f : 22.0f;
    const float h = size * 1.9f, pad = size * 0.6f, gap = size * 0.45f;
    const discord::VoiceSeat *seat = item.seat;
    const discord::WatchPicture *p = item.picture;
    const bool stream = p && !p->camera, deaf = seat && seat->deafened, muted = seat && seat->muted;
    const bool live = seat && seat->streaming && item.key == item.user;
    const bool unseen = seat && seat->camera && std::none_of(s.watching.begin(), s.watching.end(), [&](const auto &w) {
                            return w.camera && w.user_id == item.user;
                        });
    const bool pinned = one_ && p && key_of(*p) == big_ && big_ == order_.picked(); // it stays, by the user's own choice
    const std::string ringing = seat || p ? std::string() : std::string(T("Ringing…"));
    const float before = (deaf || muted ? size + gap : 0.0f) + (live ? live_chip_width(ink_, size * 0.66f) + gap : 0.0f);
    const float after = (unseen ? size + gap : 0.0f) + (stream ? size * 1.4f + gap : 0.0f) + (pinned ? size + gap : 0.0f) +
                        (ringing.empty() ? 0.0f : ink_.fonts.regular.measure(ringing, size) + gap);
    const std::string name = fit(ink_.fonts.semibold, name_of(s, item.user), size, std::max(40.0f, r.w - 24.0f - 2.0f * pad - before - after));
    const Rect box{r.x + 12.0f, r.y + r.h - 12.0f - h, 2.0f * pad + before + ink_.fonts.semibold.measure(name, size) + after, h};
    list.rounded_rect(box, size * 0.5f, kChip);
    const float cy = box.cy();
    float x = box.x + pad;
    if (deaf)
        headphones(list, x + size * 0.5f, cy, size, kViewerText, true);
    else if (muted)
        mic_off(list, x + size * 0.5f, cy, size, kDnd);
    if (deaf || muted)
        x += size + gap;
    if (live)
        x += live_chip(list, ink_, x, cy, size * 0.66f) + gap;
    ui::text(list, ink_.fonts.semibold, name, x, cy + size * 0.36f, size, kLetter);
    x += ink_.fonts.semibold.measure(name, size) + gap;
    if (!ringing.empty())
        ui::text(list, ink_.fonts.regular, ringing, x, cy + size * 0.36f, size, kViewerText);
    if (unseen)
        camera(list, x + size * 0.5f, cy, size, kLetter), x += size + gap;
    if (stream)
    {
        const float sx = x + size * 0.6f;
        const Color c = p->heard ? kLetter : kLetter.with_alpha(0.55f);
        speaker(list, sx, cy, size * 1.1f, c);
        if (!p->heard)
            list.line(sx - size * 0.5f, cy - size * 0.5f, sx + size * 0.5f, cy + size * 0.5f, 3.0f, c);
        x += size * 1.4f + gap;
    }
    if (pinned)
        pin_icon(list, x + size * 0.5f, cy, size, kLetter);
}

void WatchStage::tile(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r, bool large, const Playback &mine) const
{
    if (!item.seat && !item.picture) // still ringing
        list.push_opacity(0.5f);
    lift(list, r, kTileRadius);
    if (item.picture)
        picture(list, s, item, r, kTileRadius, large);
    else
    {
        list.rounded_rect(r, kTileRadius, kRaised);
        discord::User who = person_for(s, item.user);
        who.voice_room.clear(); // the tile's own ring says who is talking, not the green "in voice"
        avatar(list, ink_, who, r.cx(), r.cy(), std::min(r.h * 0.23f, 128.0f), false);
    }
    chip(list, s, item, r);
    // What I set for this person.
    const discord::PersonAudio audio = item.key == item.user && person_ok(s, item) ? mine(item.user) : discord::PersonAudio{};
    if (audio.muted)
    {
        const float x = r.x + r.w - 40.0f, y = r.y + 40.0f;
        list.circle(x, y, 24.0f, kChip);
        speaker(list, x, y, 26.0f, kLetter);
        list.line(x - 11.0f, y - 11.0f, x + 11.0f, y + 11.0f, 3.0f, kLetter);
    }
    else if (audio.volume != 100)
    {
        const Rect box{r.x + r.w - 124.0f, r.y + 16.0f, 108.0f, 44.0f};
        list.rounded_rect(box, 22.0f, kChip);
        speaker(list, box.x + 24.0f, box.cy(), 22.0f, kLetter);
        ui::text(list, ink_.fonts.semibold, std::to_string(audio.volume) + "%", box.x + 70.0f, box.cy() + 8.0f, 22.0f, kLetter,
                 gfx::Align::center);
    }
    if (const auto glow = glow_.find(item.user); glow != glow_.end() && glow->second > 0.0f)
        list.bordered_rect(r.inset(-10.0f), kTileRadius + 10.0f, kAccent.with_alpha(0.0f), 6.0f, kAccent.with_alpha(glow->second));
    if (!item.seat && !item.picture)
        list.pop_opacity();
}

void WatchStage::draw(const discord::Snapshot &s, DrawList &list, const Playback &mine, bool focus) const
{
    const std::vector<Item> all = items(s);
    const std::vector<Rect> places = arranged(all);
    const int big = one_ ? showing(all, big_) : -1;
    Rect chosen{};
    for (std::size_t i = all.size(); i-- > 0;)
    {
        if (places[i].w <= 0.0f)
            continue;
        const auto place = places_.find(all[i].key);
        const Rect r = place == places_.end() ? places[i] : place->second.value();
        tile(list, s, all[i], r, static_cast<int>(i) == big, mine);
        if (focus && active_ && all[i].key == at_)
            chosen = r;
    }
    if (chosen.w > 0.0f) // over its neighbours
        list.bordered_rect(chosen.inset(-20.0f), kTileRadius + 20.0f, kStrong.with_alpha(0.0f), 5.0f, kStrong); // not the colour of who talks
    if (!one_ && all.size() > kTilePage)
    {
        const std::size_t first = page_ * kTilePage;
        const std::string range = Tf("{0} of {1}", {std::to_string(first + 1) + "–" + std::to_string(std::min(first + kTilePage, all.size())),
                                                    std::to_string(all.size())});
        ui::text(list, ink_.fonts.regular, range, 1920.0f - kMargin, 890.0f, 23.0f, kDim, gfx::Align::right);
    }
}

void WatchStage::draw_over(const discord::Snapshot &s, DrawList &list) const
{
    const std::vector<Item> all = items(s);
    const int at = find(all, at_);
    const int shown = peek_ ? at : showing(all, full_);
    if (shown >= 0 && all[static_cast<std::size_t>(shown)].picture)
    {
        const Item &item = all[static_cast<std::size_t>(shown)];
        const Rect screen{0.0f, 0.0f, 1920.0f, 1080.0f};
        list.rounded_rect(screen, 0.0f, Color::rgb(0x000000));
        picture(list, s, item, screen, 0.0f, true);
        // One quiet line: who this is, who talks, how to get back.
        const std::string name = name_of(s, item.user), way = peek_ ? T("Let go to return") : T("Circle to return");
        const float nw = ink_.fonts.semibold.measure(name, 28.0f), ww = ink_.fonts.regular.measure(way, 23.0f);
        const Rect pill{48.0f, 44.0f, nw + ww + 170.0f, 72.0f};
        list.rounded_rect(pill, 20.0f, Color::rgb(0x14161b, 0.82f));
        ui::text(list, ink_.fonts.semibold, name, pill.x + 26.0f, pill.cy() + 10.0f, 28.0f, kLetter);
        if (const discord::VoiceSeat *seat = seat_of(s, item.user); seat && seat->speaking)
            speaking_bars(list, pill.x + nw + 56.0f, pill.cy(), 26.0f, kSpeaks);
        ui::text(list, ink_.fonts.regular, way, pill.x + pill.w - 26.0f, pill.cy() + 9.0f, 23.0f, kViewerText, gfx::Align::right);
        float x = 78.0f;
        if (const auto seats = s.seats.find(channel_); seats != s.seats.end())
            for (const discord::VoiceSeat &seat : seats->second)
                if (const discord::User *u = seat.speaking ? discord::find_user(s, seat.user_id) : nullptr)
                {
                    discord::User who = *u;
                    who.voice_room.clear();
                    list.circle(x, 1006.0f, 37.0f, kSpeaks);
                    avatar(list, ink_, who, x, 1006.0f, 32.0f, false);
                    x += 88.0f;
                }
    }
    if (!menu_.empty())
        if (const int of = showing(all, menu_); of >= 0)
        {
            const Item &item = all[static_cast<std::size_t>(of)];
            const std::vector<Row> list_rows = rows(s, item);
            list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.6f));
            const Rect panel{550.0f, 360.0f, 820.0f, 150.0f + 68.0f * static_cast<float>(list_rows.size())};
            list.shadow(panel, 20.0f, 40.0f, Color::rgb(0, 0.5f));
            list.rounded_rect(panel, 20.0f, kRaised);
            const std::string title = item.picture->camera ? Tf("{0}’s camera", {name_of(s, item.user)}) : Tf("{0}’s stream", {name_of(s, item.user)});
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, title, 30.0f, 760.0f), panel.x + 28.0f, panel.y + 50.0f, 30.0f, kText);
            for (std::size_t i = 0; i < list_rows.size(); ++i)
            {
                const Rect r{panel.x + 16.0f, panel.y + 74.0f + 68.0f * static_cast<float>(i), panel.w - 32.0f, 60.0f};
                const bool on = static_cast<int>(i) == menu_row_;
                if (on && list_rows[i] != Row::listen && list_rows[i] != Row::keep) // a switch that is off has the colour of this ground
                    list.rounded_rect(r, 12.0f, kRaisedHigh);
                const char *label = list_rows[i] == Row::listen   ? T("Listen to this one")
                                    : list_rows[i] == Row::volume ? T("Stream volume")
                                    : list_rows[i] == Row::bigger ? T("Make it big")
                                    : list_rows[i] == Row::keep   ? T("Keep it big")
                                    : list_rows[i] == Row::rule   ? T("Big picture")
                                    : list_rows[i] == Row::person ? T("Voice volume")
                                    : item.picture->camera        ? T("Hide camera")
                                                                  : T("Stop watching");
                const float beside = list_rows[i] == Row::volume || list_rows[i] == Row::rule ? 460.0f : list_rows[i] == Row::listen || list_rows[i] == Row::keep ? 120.0f : 40.0f;
                ui::text(list, ink_.fonts.regular, label, r.x + 16.0f, r.cy() + 9.0f, fit_size(ink_.fonts.regular, label, 26.0f, r.w - beside), kText);
                if (list_rows[i] == Row::listen)
                    toggle(list, r.x + r.w - 16.0f, r.cy(), item.picture->heard);
                if (list_rows[i] == Row::keep)
                    toggle(list, r.x + r.w - 16.0f, r.cy(), !order_.picked().empty());
                if (list_rows[i] == Row::rule) // the value between two arrows
                {
                    const int is = static_cast<int>(rule_of(s));
                    const float right = r.x + r.w - 26.0f, left = right - 400.0f;
                    const char *value = T(kBigPictures[is]);
                    ui::text(list, ink_.fonts.regular, value, (left + right) * 0.5f, r.cy() + 9.0f, fit_size(ink_.fonts.regular, value, 26.0f, 330.0f), kText,
                             gfx::Align::center);
                    for (const float d : {-1.0f, 1.0f})
                    {
                        const float x = d < 0.0f ? left : right;
                        const Color c = is == (d < 0.0f ? 0 : 2) ? kFaint : kText;
                        list.line(x - 5.0f * d, r.cy() - 9.0f, x + 4.0f * d, r.cy(), 3.0f, c);
                        list.line(x + 4.0f * d, r.cy(), x - 5.0f * d, r.cy() + 9.0f, 3.0f, c);
                    }
                }
                if (list_rows[i] == Row::person)
                    chevron(list, r.x + r.w - 22.0f, r.cy(), kDim);
                if (list_rows[i] == Row::volume)
                    slider(list, ink_, r.x + r.w - 16.0f, r.cy(), static_cast<float>(item.picture->volume) / 10.0f, 10, 20);
                if (on)
                    focus_outline(list, r, 12.0f, 1.0f);
            }
            panel_hints(list, panel, menu_action_ == Row::volume || menu_action_ == Row::rule ? nullptr : T("Select"), T("Back"));
        }
    if (!ask_at_.empty())
    {
        const std::vector<const discord::WatchPicture *> way = in_the_way(s, ask_camera_);
        const std::size_t n = way.size();
        const float w = n > 2 ? 300.0f : 368.0f, h = w * 9.0f / 16.0f;
        const float wide = std::max(820.0f, static_cast<float>(n) * (w + 20.0f) + 60.0f);
        const Rect panel{960.0f - wide * 0.5f, 300.0f, wide, h + 210.0f};
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.78f));
        list.shadow(panel, 24.0f, 50.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(panel, 24.0f, kRaised);
        const float room = panel.w - 80.0f;
        const std::string title = Tn("{0} picture is the limit", "{0} pictures are the limit", static_cast<int>(n));
        ui::text(list, ink_.fonts.semibold, title, panel.x + 40.0f, panel.y + 64.0f, fit_size(ink_.fonts.semibold, title, 34.0f, room), kText);
        const std::string line = Tf("Which one should make room for {0}?", {name_of(s, ask_user_)});
        const float small = fit_size(ink_.fonts.regular, line, 25.0f, room);
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, small, room), panel.x + 40.0f, panel.y + 106.0f, small, kDim);
        for (std::size_t i = 0; i < n; ++i)
        {
            const discord::WatchPicture &p = *way[i];
            const Item item{p.user_id, p.user_id, seat_of(s, p.user_id), &p};
            const Rect r{960.0f + (static_cast<float>(i) - static_cast<float>(n) * 0.5f) * (w + 20.0f) + 10.0f, panel.y + 144.0f, w, h};
            picture(list, s, item, r, 14.0f, false);
            chip(list, s, item, r);
            if (key_of(p) == ask_at_)
                focus_outline(list, r.inset(-4.0f), 18.0f, 1.0f);
        }
        panel_hints(list, panel, T("Replace"), T("Keep all"));
    }
}

// In the panel itself: the screen behind it is dark, and a light theme's words would vanish there.
void WatchStage::panel_hints(DrawList &list, const Rect &panel, const char *cross, const char *circle) const
{
    const ui::Hint hints[] = {cross ? ui::Hint{ui::Button::cross, cross} : ui::Hint{ui::Button::dpad, T("Adjust")}, {ui::Button::circle, circle}};
    ui::HintLayout layout;
    layout.size = 30.0f;
    layout.text_size = 22.0f;
    layout.cy = panel.y + panel.h - 36.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 2, panel.x + panel.w - 30.0f, true, layout);
}

int WatchStage::hints(const discord::Snapshot &s, ui::Hint *out) const
{
    int n = 0;
    const std::vector<Item> all = items(s);
    const int at = find(all, at_);
    if (at < 0)
        return n;
    const Item &item = all[static_cast<std::size_t>(at)];
    if (item.picture && !ended(item.picture))
    {
        const bool large = one_ && key_of(*item.picture) == big_;
        out[n++] = {ui::Button::cross, large ? T("Full screen") : T("Make it big")};
        if (!large)
            out[n++] = {ui::Button::l2, T("Peek")};
    }
    else if (offered(s, item) >= 0)
        out[n++] = {ui::Button::cross, T("Watch")};
    else if (!item.picture)
        out[n++] = {ui::Button::cross, T("Volume")};
    if (item.picture)
        out[n++] = {ui::Button::options, T("Sound and more")};
    out[n++] = {ui::Button::circle, one_ ? T("Back to all") : T("Controls")};
    return n;
}

} // namespace screens
