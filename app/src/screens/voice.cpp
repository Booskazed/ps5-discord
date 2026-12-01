// ps5-discord - The voice room and the incoming call (framework frames 10a, 10).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - the title (room or friend), who is in it and for how long, and the
//     connection pill (state, then the ping);
//   - the faces: speaking ring, muted and deafened badges, Ringing for a call
//     that has not been answered yet;
//   - Mute, Deafen, Go Live (the game, through Remote Play) and Leave.
// Square mutes, Triangle deafens, Circle goes back and leaves the call running.
// L1 moves the call's audio between the TV and the DualSense plugged in by USB (its mic
// and its speaker or headphones). While a game covers the app it is always the controller.

#include "screens/voice.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "screens/ambient.hpp"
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

// Measured from the redesign's prototype (ui-refonte/prototype, 1920x1080).
constexpr float kSide = 96.0f;
constexpr float kRight = 1920.0f - kSide;
constexpr std::size_t kMaxCells = 12; // up to 11 faces, then a "+N" tile
constexpr float kStageCy = 465.0f;    // the tiles' row (or two rows) centre on this
constexpr float kBtnR = 52.0f;
constexpr float kBtnStep = 132.0f; // 104 px buttons, 28 px apart
constexpr float kDockW = 60.0f + 4.0f * 104.0f + 3.0f * 28.0f;
constexpr float kDockH = 148.0f;
constexpr float kDockX = 960.0f - kDockW * 0.5f;
constexpr float kDockY = 1080.0f - 116.0f - kDockH;
constexpr float kBtnCy = kDockY + kDockH * 0.5f;
constexpr float kRingPad = 9.0f;

const Color kTalk = Color::rgb(0x3ddc84);
const Color kTalkInk = Color::rgb(0xa6f2c9);
const Color kDanger = Color::rgb(0xef4a50);
const Color kSoftInk = Color::rgb(0xa6acb8);
const Color kWhite = Color::rgb(0xffffff);

float button_x(int c)
{
    return kDockX + 30.0f + kBtnR + kBtnStep * static_cast<float>(c);
}

// A tile's size and what is in it: up to five people in one row of tall tiles, more in
// two rows of smaller ones.
struct TileBox
{
    float w, h, face, name, status, radius, gap;
};
TileBox tile_box(std::size_t cells)
{
    return cells <= 5 ? TileBox{320.0f, 420.0f, 88.0f, 30.0f, 22.0f, 34.0f, 32.0f}
                      : TileBox{236.0f, 204.0f, 50.0f, 24.0f, 19.0f, 28.0f, 22.0f};
}
Rect tile_rect(std::size_t i, std::size_t cells)
{
    const TileBox b = tile_box(cells);
    if (cells <= 5)
    {
        const float total = static_cast<float>(cells) * b.w + static_cast<float>(cells - 1) * b.gap;
        return {960.0f - total * 0.5f + static_cast<float>(i) * (b.w + b.gap), kStageCy - b.h * 0.5f, b.w, b.h};
    }
    // Two rows sit a little lower, clear of the header.
    const std::size_t per = (cells + 1) / 2;
    const std::size_t row = i / per, col = i % per;
    const std::size_t in_row = row == 0 ? per : cells - per;
    const float total = static_cast<float>(in_row) * b.w + static_cast<float>(in_row - 1) * b.gap;
    return {960.0f - total * 0.5f + static_cast<float>(col) * (b.w + b.gap),
            kStageCy + 14.0f - (2.0f * b.h + b.gap) * 0.5f + static_cast<float>(row) * (b.h + b.gap), b.w, b.h};
}

float centred(float cy, float size)
{
    return cy + size * 0.3525f;
}

std::string initial_of(const std::string &name)
{
    return name.empty() ? std::string("?") : std::string(1, static_cast<char>(std::toupper(name[0])));
}

enum Control : int
{
    kMute,
    kDeafen,
    kShare, // Go Live
    kLeave,
    kControls,
};

struct Face
{
    discord::User user;
    bool ringing = false;
    bool muted = false;
    bool deaf = false;
};

// A person in the room; a stranger shows as "Someone" until their name is known.
discord::User person_for(const discord::Snapshot &s, const std::string &id)
{
    if (const discord::User *u = discord::find_user(s, id))
        return *u;
    discord::User u;
    u.id = id;
    u.name = "Someone";
    return u;
}

const discord::Call *call_in(const discord::Snapshot &s, const std::string &channel)
{
    for (const discord::Call &call : s.calls)
        if (call.channel_id == channel)
            return &call;
    return nullptr;
}

// Everyone in the room: those in voice, then those a call still rings.
std::vector<Face> faces_in(const discord::Snapshot &s, const std::string &channel)
{
    std::vector<Face> out;
    if (const auto seats = s.seats.find(channel); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
        {
            discord::User who = person_for(s, seat.user_id);
            who.speaking = seat.speaking; // the seat knows (strangers have no User entry to flag)
            out.push_back({who, false, seat.muted, seat.deafened});
        }
    if (const discord::Call *call = call_in(s, channel))
        for (const std::string &id : call->ringing)
            if (std::none_of(out.begin(), out.end(), [&](const Face &f) { return f.user.id == id; }))
                out.push_back({person_for(s, id), true, false, false});
    return out;
}

// The other person, while a call we started is still ringing them; empty otherwise.
std::string calling_who(const discord::Snapshot &s, const std::string &channel)
{
    const discord::Call *call = call_in(s, channel);
    if (!call)
        return {};
    for (const std::string &id : call->ringing)
        if (id != s.me.id)
            return person_for(s, id).name;
    return {};
}

// 42:10, or 1:02:03 past an hour.
std::string elapsed_text(std::int64_t ms)
{
    const long total = static_cast<long>(std::max<std::int64_t>(0, ms) / 1000);
    char out[16];
    if (total >= 3600)
        std::snprintf(out, sizeof out, "%ld:%02ld:%02ld", total / 3600, (total % 3600) / 60, total % 60);
    else
        std::snprintf(out, sizeof out, "%ld:%02ld", total / 60, total % 60);
    return out;
}

// The connection pill's words.
std::string connection_text(const discord::Voice &v)
{
    switch (v.state)
    {
    case discord::VoiceState::idle:
        return "Not connected";
    case discord::VoiceState::joining:
        return "Joining…";
    case discord::VoiceState::connecting:
        return "Connecting…";
    case discord::VoiceState::securing:
        return "Securing…";
    case discord::VoiceState::connected:
        return v.ping_ms > 0 ? "Connected · " + std::to_string(v.ping_ms) + " ms" : std::string("Connected");
    case discord::VoiceState::error:
        return "Connection lost";
    }
    return {};
}

Color connection_dot(const discord::Voice &v)
{
    switch (v.state)
    {
    case discord::VoiceState::connected:
        return kOnline;
    case discord::VoiceState::error:
        return kDnd;
    case discord::VoiceState::idle:
        return kFaint;
    default:
        return kIdle;
    }
}

// A small round badge on a face: the icon drawn by icon on a ground-coloured disc.
template <typename Icon>
void badge(DrawList &list, float cx, float cy, float r, Icon icon)
{
    list.circle(cx, cy, r + 5.0f, kGround);
    list.circle(cx, cy, r, kRaisedHigh);
    icon(list, cx, cy, r * 1.25f);
}

// A monitor with its stand: the screen share the milestone does not have yet.
void monitor(DrawList &list, float cx, float cy, float s, Color c)
{
    list.bordered_rect({cx - s * 0.5f, cy - s * 0.4f, s, s * 0.66f}, s * 0.08f, Color::rgb(0, 0.0f), s * 0.07f, c);
    list.line(cx, cy + s * 0.26f, cx, cy + s * 0.44f, s * 0.07f, c);
    list.line(cx - s * 0.25f, cy + s * 0.44f, cx + s * 0.25f, cy + s * 0.44f, s * 0.07f, c);
}

// A person's glass tile: the face, the name and what they are doing. While they talk the
// tile turns green, a ring holds the face and two ripples leave it; muted or deafened
// shows as a red badge on the face.
void draw_tile(DrawList &list, const Ink &ink, const Face &f, const Rect &r, const TileBox &b, bool you,
               const discord::PersonAudio &pa)
{
    // Muted for us (the people menu): no talking light, the face dimmed.
    const bool talking = f.user.speaking && !f.ringing && !f.muted && !f.deaf && !pa.muted;
    if (f.ringing || pa.muted)
        list.push_opacity(pa.muted && !f.ringing ? 0.62f : 0.5f);
    if (talking)
        list.shadow(r, b.radius, 35.0f, kTalk.with_alpha(0.18f));
    glass_panel(list, r, b.radius, talking ? Color::rgb(0x1c382c, 0.42f) : kGlassCard);
    if (talking)
        list.bordered_rect(r, b.radius, Color::rgb(0, 0.0f), 2.0f, kTalk.with_alpha(0.55f));

    const float k = b.face / 88.0f;
    const float block = 2.0f * b.face + 8.0f * k + 18.0f * k + b.name * 1.364f + 18.0f * k + b.status * 1.27f;
    const float top = r.cy() - block * 0.5f;
    const float cx = r.cx(), cy = top + b.face;
    if (talking)
    {
        for (int i = 0; i < 2; ++i) // two ripples, half a beat apart
        {
            const float p = look().motion ? std::fmod(look().time / 1.5f + 0.5f * static_cast<float>(i), 1.0f) : 0.35f;
            const float s = 1.0f + 0.34f * hui::tween::cubic_out(p);
            list.ring(cx, cy, (b.face + 4.0f * k) * s, 4.0f * k * s, kTalk.with_alpha(0.85f * (1.0f - p)));
        }
        list.ring(cx, cy, b.face + 5.0f * k, 5.0f * k, kTalk);
    }
    art_circle(list, ink, f.user.art, initial_of(f.user.name), cx, cy, b.face, f.user.avatar_url);
    if (f.muted || f.deaf)
    {
        const float br = b.face * 0.307f;
        const float bx = cx + b.face - 2.0f * k - br, by = cy + b.face - 2.0f * k - br;
        list.circle(bx, by, br, Color::rgb(0x1b1d25));
        list.circle(bx, by, br - 5.0f * k, kDanger);
        if (f.deaf)
            headphones(list, bx, by, br * 1.05f, kWhite, true);
        else
            mic_off(list, bx, by, br * 1.05f, kWhite);
    }

    const float name_top = top + 2.0f * b.face + 26.0f * k;
    const float name_y = name_top + 1.011f * b.name;
    const std::string name = fit(ink.fonts.display, you ? f.user.name + " (you)" : f.user.name, b.name, r.w - 40.0f - (talking ? 44.0f : 0.0f));
    const float name_w = ink.fonts.display.measure(name, b.name);
    const float bars_w = (4.0f * 5.0f + 3.0f * 4.0f) * k;
    const float x0 = cx - (name_w + (talking ? 12.0f * k + bars_w : 0.0f)) * 0.5f;
    ui::text(list, ink.fonts.display, name, x0, name_y, b.name, kText);
    if (talking)
        talk_bars(list, x0 + name_w + 12.0f * k, name_top + b.name * 0.682f + 11.0f * k, 22.0f * k, 5.0f * k, 4.0f * k,
                  kTalk, 4);
    char volume[32];
    std::snprintf(volume, sizeof volume, "Volume %d%%", pa.volume);
    const char *status = f.ringing          ? "Ringing…"
                         : pa.muted         ? "Muted for you"
                         : talking          ? "Speaking"
                         : f.deaf           ? "Deafened"
                         : f.muted          ? "Muted"
                         : pa.volume != 100 ? volume
                                            : "In voice";
    ui::text(list, ink.fonts.regular, status, cx, name_top + b.name * 1.364f + 18.0f * k + b.status * 1.0f, b.status,
             talking ? kTalkInk : pa.muted || pa.volume != 100 ? Color::rgb(0xc9b8ff) : kSoftInk, gfx::Align::center);
    if (f.ringing || pa.muted)
        list.pop_opacity();
}

} // namespace

std::string room_title(const discord::Snapshot &s, const std::string &channel)
{
    if (s.voice.active() && s.voice.channel_id == channel && !s.voice.room_name.empty())
        return s.voice.room_name;
    for (const discord::Guild &g : s.guilds)
        for (const discord::Room &r : g.rooms)
            if (r.id == channel)
                return r.name;
    for (const auto &[user_id, dm] : s.dm_by_user)
        if (dm == channel)
            if (const discord::User *u = discord::find_user(s, user_id))
                return u->name;
    if (const discord::Call *call = call_in(s, channel); call && !call->peer_id.empty())
        return person_for(s, call->peer_id).name;
    return "Voice";
}

void VoiceRoom::open(const std::string &channel_id)
{
    channel_ = channel_id;
    focus_ = kMute;
    enter_ = 0.0f;
    placed_ = false;
    tiles_.clear();
    stage_ = false;
    person_ = 0;
    sheet_.clear();
}

namespace
{

// The people on the stage and how many tiles they take (a "+N" tile past eleven).
std::size_t stage_cells(std::size_t people, std::size_t &shown)
{
    const bool chip = people > kMaxCells;
    shown = chip ? kMaxCells - 1 : people;
    return shown + (chip ? 1 : 0);
}

// The people on the stage with our own state where the seat lags behind (what draw shows).
std::vector<Face> stage_faces(const discord::Snapshot &s, const std::string &channel)
{
    const discord::Voice &v = s.voice;
    const bool here = v.active() && v.channel_id == channel;
    std::vector<Face> people = faces_in(s, channel);
    for (Face &f : people)
        if (here && f.user.id == s.me.id)
        {
            f.muted = v.muted;
            f.deaf = v.deafened;
            f.user.speaking = v.speaking.count(s.me.id) > 0;
        }
    return people;
}

discord::PersonAudio person_audio(const discord::Snapshot &s, const std::string &id)
{
    const auto found = s.voice.people.find(id);
    return found != s.voice.people.end() ? found->second : discord::PersonAudio{};
}

const char *control_label(const discord::Voice &v, int c)
{
    switch (c)
    {
    case kMute:
        return v.muted ? "Unmute" : "Mute";
    case kDeafen:
        return v.deafened ? "Undeafen" : "Deafen";
    case kShare:
        return v.broadcast == "live" || v.broadcast == "starting" ? "Stop Go Live" : "Go Live";
    default:
        return "Leave";
    }
}

} // namespace

void VoiceRoom::animate(const discord::Snapshot &s, float dt)
{
    time_ += dt;
    enter_ += dt;
    label_t_ += dt;
    const discord::Voice &v = s.voice;
    // The tiles: new faces pop in, the others slide to their new places.
    const std::string channel = v.active() ? v.channel_id : channel_;
    const std::vector<Face> people = faces_in(s, channel);
    std::size_t shown = 0;
    const std::size_t cells = stage_cells(people.size(), shown);
    std::map<std::string, Tile> next;
    for (std::size_t i = 0; i < shown; ++i)
    {
        const Rect r = tile_rect(i, cells);
        const std::string &id = people[i].user.id;
        Tile t;
        if (const auto found = tiles_.find(id); found != tiles_.end())
            t = found->second;
        else if (!placed_)
        {
            t.x.snap(r.x);
            t.y.snap(r.y);
            t.pop.snap(1.0f);
        }
        else
        {
            t.x.snap(r.x);
            t.y.snap(r.y);
            t.pop.snap(0.0f);
        }
        t.x.target = r.x;
        t.y.target = r.y;
        t.pop.target = 1.0f;
        t.x.update(dt, 10.0f, 0.8f);
        t.y.update(dt, 10.0f, 0.8f);
        t.pop.update(dt, 9.0f, 0.55f);
        next[id] = t;
    }
    tiles_ = std::move(next);
    // The dock: the focused control grows, the ring glides to it, its name pops up.
    for (int c = 0; c < kControls; ++c)
    {
        zoom_[static_cast<std::size_t>(c)].target = c == focus_ && !stage_ ? 1.14f : 1.0f;
        if (!placed_)
            zoom_[static_cast<std::size_t>(c)].snap(zoom_[static_cast<std::size_t>(c)].target);
        zoom_[static_cast<std::size_t>(c)].update(dt, 15.0f, 0.5f);
    }
    // The ring: around the focused face, or the focused control.
    if (!shown)
        stage_ = false;
    person_ = std::clamp(person_, 0, std::max(0, static_cast<int>(shown) - 1));
    Rect target;
    float radius;
    if (stage_)
    {
        Rect r = tile_rect(static_cast<std::size_t>(person_), cells);
        if (const auto found = tiles_.find(people[static_cast<std::size_t>(person_)].user.id); found != tiles_.end())
            r.x = found->second.x.value, r.y = found->second.y.value;
        target = r.inset(-kRingPad);
        radius = tile_box(cells).radius + kRingPad;
    }
    else
    {
        const float rr = kBtnR * zoom_[static_cast<std::size_t>(focus_)].value + kRingPad;
        target = {button_x(focus_) - rr, kBtnCy - rr, rr * 2.0f, rr * 2.0f};
        radius = rr;
    }
    ring_x_.target = target.x;
    ring_y_.target = target.y;
    ring_w_.target = target.w;
    ring_h_.target = target.h;
    for (hui::tween::Bounce *b : {&ring_x_, &ring_y_, &ring_w_, &ring_h_})
    {
        if (!placed_)
            b->snap(b->target);
        b->update(dt, 22.0f, 0.78f);
    }
    ring_r_ = placed_ ? ring_r_ + (radius - ring_r_) * std::min(1.0f, dt * 14.0f) : radius;
    sheet_t_ += dt;
    const std::string label = stage_ ? (people[static_cast<std::size_t>(person_)].user.id == s.me.id
                                            ? std::string("You")
                                            : people[static_cast<std::size_t>(person_)].user.name)
                                     : std::string(control_label(v, focus_));
    if (label != label_)
    {
        label_ = label;
        label_t_ = 0.0f;
    }
    placed_ = true;
}

bool VoiceRoom::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                       std::vector<discord::Request> &requests)
{
    animate(s, dt);
    const discord::Voice &v = s.voice;
    const bool live = v.active();
    if (v.backend != "remote_play")
        need_pair_ = need_replug_ = false;
    if (need_pair_) // the note over the room: Cross opens Settings, Circle closes it
    {
        if (input.is_pressed(Action::confirm))
        {
            need_pair_ = false;
            open_settings_ = true;
        }
        else if (input.is_pressed(Action::back))
        {
            need_pair_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
    auto go_live = [&](bool on) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_broadcast;
        r.on = on;
        requests.push_back(r);
    };
    if (need_replug_) // the question over the room: Cross goes live anyway, Circle waits
    {
        if (input.is_pressed(Action::confirm))
        {
            need_replug_ = false;
            go_live(true);
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (input.is_pressed(Action::back))
        {
            need_replug_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
    auto set = [&](bool mute, bool deaf) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_set;
        r.mute = mute;
        r.deaf = deaf;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    };
    // A person's menu: Mute for me (Cross) and Volume (left and right), Circle closes it.
    auto send_person = [&]() {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_person;
        r.user_id = sheet_;
        r.value = sheet_volume_;
        r.mute = sheet_muted_;
        requests.push_back(r);
    };
    if (!sheet_.empty())
    {
        if (input.is_pressed(Action::back))
        {
            sheet_.clear();
            feedback.play(hui::audio::Cue::modal_close);
        }
        else if (input.nav == Direction::up || input.nav == Direction::down)
        {
            sheet_row_ ^= 1;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.03f * static_cast<float>(sheet_row_));
        }
        else if (sheet_row_ == 0 && input.is_pressed(Action::confirm))
        {
            sheet_muted_ = !sheet_muted_;
            send_person();
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (sheet_row_ == 1 && (input.nav == Direction::left || input.nav == Direction::right))
        {
            const int next = std::clamp(sheet_volume_ + (input.nav == Direction::right ? 10 : -10), 10, 200);
            if (next != sheet_volume_)
            {
                sheet_volume_ = next;
                send_person();
                feedback.play(hui::audio::Cue::slider, 0.8f + 0.4f * static_cast<float>(next) / 200.0f);
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        return true;
    }
    if (input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        return false; // the call goes on, on the screen behind
    }
    // The faces: Up from the dock moves onto them, Down from the bottom row goes back.
    const std::vector<Face> people = stage_faces(s, live ? v.channel_id : channel_);
    std::size_t shown = 0;
    const std::size_t cells = stage_cells(people.size(), shown);
    const int per = cells <= 5 ? static_cast<int>(cells) : static_cast<int>((cells + 1) / 2);
    auto nearest = [&](float x, int from, int to) { // the face whose centre is nearest x, in [from, to)
        int best = from;
        for (int i = from; i < to; ++i)
            if (std::fabs(tile_rect(static_cast<std::size_t>(i), cells).cx() - x) <
                std::fabs(tile_rect(static_cast<std::size_t>(best), cells).cx() - x))
                best = i;
        return best;
    };
    if (stage_)
    {
        const int n = static_cast<int>(shown);
        if (input.nav == Direction::left || input.nav == Direction::right)
        {
            const int next = person_ + (input.nav == Direction::right ? 1 : -1);
            if (next >= 0 && next < n)
            {
                person_ = next;
                feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(next % 6));
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        else if (input.nav == Direction::up)
        {
            if (person_ >= per)
            {
                person_ = nearest(tile_rect(static_cast<std::size_t>(person_), cells).cx(), 0, per);
                feedback.play(hui::audio::Cue::focus, 0.97f);
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        else if (input.nav == Direction::down)
        {
            if (person_ < per && n > per)
                person_ = nearest(tile_rect(static_cast<std::size_t>(person_), cells).cx(), per, n);
            else
            {
                stage_ = false; // back to the dock, under the face
                const float x = tile_rect(static_cast<std::size_t>(person_), cells).cx();
                int best = 0;
                for (int c = 1; c < kControls; ++c)
                    if (std::fabs(button_x(c) - x) < std::fabs(button_x(best) - x))
                        best = c;
                focus_ = best;
            }
            feedback.play(hui::audio::Cue::focus, 1.0f);
        }
        if (input.is_pressed(Action::confirm) && person_ < n)
        {
            const Face &f = people[static_cast<std::size_t>(person_)];
            if (f.user.id == s.me.id || f.ringing)
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
            else
            {
                const discord::PersonAudio pa = person_audio(s, f.user.id);
                sheet_ = f.user.id;
                sheet_name_ = f.user.name;
                sheet_volume_ = std::clamp(pa.volume, 10, 200);
                sheet_muted_ = pa.muted;
                sheet_row_ = 0;
                sheet_t_ = 0.0f;
                feedback.play(hui::audio::Cue::modal_open);
            }
        }
        if (input.is_pressed(Action::west) && live)
            set(!v.muted, v.deafened);
        if (input.is_pressed(Action::north) && live)
            set(v.muted, !v.deafened);
        return true;
    }
    if (input.nav == Direction::up && shown > 0)
    {
        stage_ = true; // onto the faces: the bottom row, above the focused control
        const int first = cells <= 5 ? 0 : per;
        person_ = nearest(button_x(focus_), first, static_cast<int>(shown) > first ? static_cast<int>(shown) : per);
        feedback.play(hui::audio::Cue::focus, 1.03f);
    }
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        int next = focus_ + (input.nav == Direction::right ? 1 : -1);
        if (next >= 0 && next < kControls)
        {
            focus_ = next;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(focus_));
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    if (input.is_pressed(Action::west) && live)
        set(!v.muted, v.deafened);
    if (input.is_pressed(Action::north) && live)
        set(v.muted, !v.deafened);
    if (false && input.is_pressed(Action::page_prev) && live) // parked with controller audio
    {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_output;
        r.tv = !v.output_tv;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    }
    if (input.is_pressed(Action::confirm))
    {
        if (focus_ == kMute && live)
            set(!v.muted, v.deafened);
        else if (focus_ == kDeafen && live)
            set(v.muted, !v.deafened);
        else if (focus_ == kShare && live && v.backend == "remote_play" && !v.paired &&
                 v.broadcast != "live" && v.broadcast != "starting")
        {
            need_pair_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live && v.backend == "remote_play" &&
                 v.broadcast != "live" && v.broadcast != "starting" &&
                 (v.replug == "replug" || v.replug == "unknown"))
        {
            need_replug_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live)
        {
            go_live(v.broadcast != "live" && v.broadcast != "starting");
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (focus_ == kLeave)
        {
            discord::Request r;
            r.kind = discord::Request::Kind::voice_leave;
            requests.push_back(r);
            feedback.play(hui::audio::Cue::back);
            return false;
        }
    }
    return true;
}

void VoiceRoom::draw(const discord::Snapshot &s, DrawList &list) const
{
    const discord::Voice &v = s.voice;
    const std::string channel = v.active() ? v.channel_id : channel_;
    const bool dm = v.active() ? v.dm() : call_in(s, channel) != nullptr;
    const bool here = v.active() && v.channel_id == channel;
    const bool connected = here && v.state == discord::VoiceState::connected;
    // The ground is the app's: the call's room, blurred and slowly drifting. The screen
    // settles from a little larger as it opens.
    const float settle = hui::tween::quint_out(enter_ / 0.6f);
    list.push_transform(1.0f + 0.05f * (1.0f - settle), 960.0f, 540.0f, 0.0f, 0.0f);

    // ---- The header: the server, the room, who and how long; the connection on the right.
    {
        std::string place = dm ? std::string("Direct call") : v.guild_name;
        discord::ArtIndex art = 0;
        for (const discord::Guild &g : s.guilds)
            for (const discord::Room &room : g.rooms)
                if (room.id == channel)
                {
                    art = room.art;
                    if (place.empty())
                        place = g.name;
                }
        for (const discord::Room &room : s.live_rooms)
            if (room.id == channel)
            {
                art = room.art;
                if (place.empty())
                    place = room.guild_name;
            }
        const SceneColors &colors = scene_colors(art);
        list.gradient_rect({kSide, 52.0f, 40.0f, 40.0f}, 12.0f, colors.tint[0], colors.tint[1]);
        ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, place, 24.0f, 900.0f), kSide + 54.0f,
                 centred(72.0f, 24.0f), 24.0f, Color::rgb(0xd5d8df));
    }
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room_title(s, channel), 68.0f, 1180.0f), kSide, 159.8f,
             68.0f, kText, gfx::Align::left, -1.8f);
    {
        const float mcy = 204.8f;
        const Color meta = Color::rgb(0xc3c7d0);
        const std::string calling = calling_who(s, channel);
        if (!calling.empty())
            ui::text(list, ink_.fonts.regular, "Calling " + calling + "…", kSide, centred(mcy, 24.0f), 24.0f, meta);
        else if (here)
        {
            const float x = kSide + voice_tag(list, ink_, kSide, mcy - 20.0f, 40.0f, 19.0f, 16.0f) + 16.0f;
            std::string line = std::to_string(v.member_count) + (dm ? " in call" : " in voice");
            if (connected)
                line += "  ·  " + elapsed_text(s.now_ms - v.since_ms);
            ui::text(list, ink_.fonts.regular, line, x, centred(mcy, 24.0f), 24.0f, meta);
        }
        else
            ui::text(list, ink_.fonts.regular, "Not in voice", kSide, centred(mcy, 24.0f), 24.0f, meta);
    }
    float right = kRight;
    {
        std::string link = "Not connected";
        if (here)
            link = connected ? (v.ping_ms > 0 ? std::to_string(v.ping_ms) + " ms" : std::string("Connected"))
                             : connection_text(v);
        const float w = 24.0f + 14.0f + 12.0f + ink_.fonts.display.measure(link, 22.0f) + 24.0f;
        const Rect chip{right - w, 52.0f, w, 56.0f};
        glass_panel(list, chip, 28.0f, kGlassCard);
        const Color dot = here ? connection_dot(v) : kFaint;
        list.shadow({chip.x + 24.0f - 2.0f, chip.cy() - 9.0f, 18.0f, 18.0f}, 9.0f, 8.0f, dot.with_alpha(0.7f));
        list.circle(chip.x + 31.0f, chip.cy(), 7.0f, dot);
        ui::text(list, ink_.fonts.display, link, chip.x + 50.0f, centred(chip.cy(), 22.0f), 22.0f, kText);
        right -= w + 14.0f;
    }
    if (here && (v.broadcast == "live" || v.broadcast == "starting"))
    {
        const char *word = v.broadcast == "live" ? "LIVE" : "STARTING";
        const float w = 24.0f + 12.0f + 12.0f + ink_.fonts.display.measure(word, 22.0f, 1.0f) + 24.0f;
        const Rect chip{right - w, 52.0f, w, 56.0f};
        glass_panel(list, chip, 28.0f, kGlassCard);
        const float dx = chip.x + 30.0f, dy = chip.cy();
        const float p = look().motion ? std::fmod(time_ / 1.6f, 1.0f) : 0.0f;
        list.ring(dx, dy, 6.0f + 14.0f * p, 3.0f, kCoral.with_alpha(0.75f * (1.0f - p)));
        list.circle(dx, dy, 6.0f, kCoral);
        ui::text(list, ink_.fonts.display, word, chip.x + 48.0f, centred(dy, 22.0f), 22.0f, Color::rgb(0xffc0ad),
                 gfx::Align::left, 1.0f);
    }
    // Why the call or Go Live stopped, or what Go Live is doing, under the chips.
    if (here && v.state == discord::VoiceState::error)
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, v.error, 22.0f, 900.0f), kRight, 150.0f, 22.0f, kDanger,
                 gfx::Align::right);
    else if (here && !v.broadcast.empty() && v.broadcast != "off" && v.broadcast != "live")
    {
        const bool failed = v.broadcast == "error";
        const std::string line = v.broadcast == "starting" ? "Going live…" : v.broadcast_error;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 22.0f, 900.0f), kRight, 150.0f, 22.0f,
                 failed ? kDanger : kSoftInk, gfx::Align::right);
    }
    else if (here && v.broadcast == "live" && v.effective_owner != "app")
        ui::text(list, ink_.fonts.regular,
                 v.effective_owner == "remote_play" ? "Controller mic, speaker and game input"
                                                    : "Call audio on the controller",
                 kRight, 150.0f, 22.0f, kSoftInk, gfx::Align::right);

    // ---- The stage: a glass tile per person.
    const std::vector<Face> people = stage_faces(s, channel);
    std::size_t shown = 0;
    const std::size_t cells = stage_cells(people.size(), shown);
    const TileBox box = tile_box(cells);
    for (std::size_t i = 0; i < shown; ++i)
    {
        Rect r = tile_rect(i, cells);
        float pop = 1.0f;
        if (const auto found = tiles_.find(people[i].user.id); found != tiles_.end())
        {
            r.x = found->second.x.value;
            r.y = found->second.y.value;
            pop = found->second.pop.value;
        }
        list.push_opacity(std::clamp(pop, 0.0f, 1.0f));
        list.push_transform(0.7f + 0.3f * pop, r.cx(), r.cy(), 0.0f, 40.0f * (1.0f - pop));
        draw_tile(list, ink_, people[i], r, box, people[i].user.id == s.me.id, person_audio(s, people[i].user.id));
        list.pop_transform();
        list.pop_opacity();
    }
    if (cells > shown)
    {
        const Rect r = tile_rect(shown, cells);
        glass_panel(list, r, box.radius, kGlassCard);
        ui::text(list, ink_.fonts.display, "+" + std::to_string(people.size() - shown), r.cx(), centred(r.cy(), 54.0f),
                 54.0f, kText, gfx::Align::center);
    }

    // ---- Our mic: a row of bars that move with our voice, red while muted.
    if (connected)
    {
        const float my = 1080.0f - 150.0f - 24.0f;
        const bool muted = v.muted || v.deafened;
        const Color ink = muted ? kDanger : kSoftInk;
        if (muted)
            mic_off(list, kSide + 17.0f, my, 34.0f, ink);
        else
            mic(list, kSide + 17.0f, my, 34.0f, ink);
        const float level = std::sqrt(std::clamp(v.mic_level, 0.0f, 1.0f));
        const float t = look().motion ? time_ : 0.0f;
        const float x0 = kSide + 34.0f + 16.0f;
        for (int i = 0; i < 30; ++i)
        {
            float h = 0.08f;
            if (!muted)
            {
                const float wave = 0.5f + 0.5f * std::fabs(std::sin(static_cast<float>(i) * 0.45f + t * 6.25f));
                h = std::max(0.08f, level * (0.3f + 0.7f * wave));
            }
            const float bh = 44.0f * h;
            list.rounded_rect({x0 + 11.0f * static_cast<float>(i), my - bh * 0.5f, 6.0f, bh}, 3.0f,
                              muted ? Color::rgb(0x4a4f5c) : kTalk);
        }
        ui::text(list, ink_.fonts.semibold, muted ? "Mic muted" : "Mic", x0 + 30.0f * 11.0f - 5.0f + 16.0f,
                 centred(my, 22.0f), 22.0f, ink);
    }

    // ---- The dock: Mute, Deafen, Go Live and Leave on glass; the focused one grows,
    // the ring glides to it and its name pops up underneath.
    glass_panel(list, {kDockX, kDockY, kDockW, kDockH}, kDockH * 0.5f, kGlassCard);
    const bool usable = v.active();
    auto button = [&](int c) {
        const float z = zoom_[static_cast<std::size_t>(c)].value, cx = button_x(c);
        Color fill = kWhite.with_alpha(0.12f);
        Color ink = kWhite;
        if (c == kLeave || (c == kMute && v.muted) || (c == kDeafen && v.deafened))
            fill = kDanger;
        else if (c == kShare && (v.broadcast == "live" || v.broadcast == "starting"))
        {
            fill = kCoral;
            ink = Color::rgb(0x1d0f0a);
        }
        list.push_opacity(!usable && c != kLeave ? 0.4f : 1.0f);
        list.push_transform(z, cx, kBtnCy, 0.0f, 0.0f);
        // The dock's own glass under the button, so the ring's light stays outside it.
        const Rect disc{cx - kBtnR, kBtnCy - kBtnR, kBtnR * 2.0f, kBtnR * 2.0f};
        if (look().glass != 0)
            list.glass(look().glass, disc, kBtnR, kWhite);
        list.rounded_rect(disc, kBtnR, kGlassCard);
        list.circle(cx, kBtnCy, kBtnR, fill);
        switch (c)
        {
        case kMute:
            if (v.muted)
                mic_off(list, cx, kBtnCy, 46.0f, ink);
            else
                mic(list, cx, kBtnCy, 46.0f, ink);
            break;
        case kDeafen:
            headphones(list, cx, kBtnCy, 46.0f, ink, v.deafened);
            break;
        case kShare:
            monitor(list, cx, kBtnCy, 44.0f, ink);
            break;
        default:
            hang_up(list, cx, kBtnCy, 44.0f, ink);
            break;
        }
        list.pop_transform();
        list.pop_opacity();
    };
    for (int c = 0; c < kControls; ++c)
        button(c);
    // The ring, on a face or a control; its light stays outside it.
    const Rect ring{ring_x_.value, ring_y_.value, ring_w_.value, ring_h_.value};
    focus_glow(list, ring, ring_r_, 1.0f);
    focus_outline(list, ring, ring_r_, 1.0f);
    {
        const float p = std::clamp(label_t_ / 0.45f, 0.0f, 1.0f);
        list.push_opacity(std::min(1.0f, p * 2.0f));
        ui::text(list, ink_.fonts.display, label_, 960.0f, 1014.0f + 12.0f * (1.0f - hui::tween::back_out(p)), 28.0f,
                 kText, gfx::Align::center);
        list.pop_opacity();
    }
    list.pop_transform();

    const ui::Hint hints[] = {{ui::Button::cross, stage_ ? "Options" : "Select"},
                              {ui::Button::circle, "Back"},
                              {ui::Button::square, "Mute"},
                              {ui::Button::triangle, "Deafen"}};
    ui::HintLayout layout;
    layout.size = 38.0f;
    layout.text_size = 24.0f;
    layout.cy = 1080.0f - 32.0f - 19.0f;
    layout.item_gap = 40.0f;
    layout.font = &ink_.fonts.semibold;
    // A person's card brings its own hints: the room's fade out under it.
    list.push_opacity(sheet_.empty() ? 1.0f : 1.0f - hui::tween::quint_out(sheet_t_ / 0.35f));
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 4, kRight, true, layout);
    list.pop_opacity();

    // ---- A person's menu, over the room: Mute for me and their Volume, on this console only.
    if (!sheet_.empty())
    {
        const float p = hui::tween::quint_out(sheet_t_ / 0.35f);
        list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0x08090d, 0.55f * p));
        const Rect card{650.0f, 300.0f, 620.0f, 400.0f};
        list.push_opacity(std::min(1.0f, p * 1.4f));
        list.push_transform(0.92f + 0.08f * p, card.cx(), card.cy(), 0.0f, 0.0f);
        list.shadow({card.x, card.y + 24.0f, card.w, card.h}, 34.0f, 40.0f, Color::rgb(0, 0.5f));
        glass_panel(list, card, 34.0f, Color::rgb(0x1c1e26, 0.66f));
        const discord::User who = person_for(s, sheet_);
        art_circle(list, ink_, who.art, initial_of(sheet_name_), card.x + 40.0f + 36.0f, card.y + 40.0f + 36.0f, 36.0f,
                   who.avatar_url);
        ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, sheet_name_, 36.0f, card.w - 200.0f), card.x + 136.0f,
                 card.y + 70.0f, 36.0f, kText, gfx::Align::left, -0.6f);
        ui::text(list, ink_.fonts.regular, "Only on this console", card.x + 136.0f, card.y + 104.0f, 21.0f, kSoftInk);
        const Rect rows[2] = {{card.x + 32.0f, card.y + 150.0f, card.w - 64.0f, 80.0f},
                              {card.x + 32.0f, card.y + 244.0f, card.w - 64.0f, 80.0f}};
        for (const Rect &r : rows)
            glass_panel(list, r, 22.0f, kWhite.with_alpha(0.06f));
        // Mute for me: a switch in the focus ring's colours when on.
        ui::text(list, ink_.fonts.display, "Mute for me", rows[0].x + 28.0f, centred(rows[0].cy(), 26.0f), 26.0f, kText);
        {
            const Rect track{rows[0].x + rows[0].w - 28.0f - 72.0f, rows[0].cy() - 20.0f, 72.0f, 40.0f};
            if (sheet_muted_)
                list.gradient_rect_h(track, 20.0f, look().ring[0], look().ring[2]);
            else
                list.rounded_rect(track, 20.0f, kWhite.with_alpha(0.18f));
            const float kx = sheet_muted_ ? track.x + track.w - 20.0f : track.x + 20.0f;
            list.shadow({kx - 15.0f, track.cy() - 13.0f, 30.0f, 30.0f}, 15.0f, 6.0f, Color::rgb(0, 0.3f));
            list.circle(kx, track.cy(), 15.0f, kWhite);
        }
        // Volume: a slider from 10 to 200 %, filled violet to pink.
        {
            char value[16];
            std::snprintf(value, sizeof value, "%d%%", sheet_volume_);
            ui::text(list, ink_.fonts.display, "Volume", rows[1].x + 28.0f, centred(rows[1].cy(), 26.0f), 26.0f, kText);
            ui::text(list, ink_.fonts.display, value, rows[1].x + rows[1].w - 28.0f, centred(rows[1].cy(), 24.0f), 24.0f,
                     Color::rgb(0xc9b8ff), gfx::Align::right);
            const Rect track{rows[1].x + 170.0f, rows[1].cy() - 4.0f, rows[1].w - 170.0f - 110.0f, 8.0f};
            list.rounded_rect(track, 4.0f, kWhite.with_alpha(0.18f));
            const float t = static_cast<float>(sheet_volume_ - 10) / 190.0f;
            list.gradient_rect_h({track.x, track.y, track.w * t + 4.0f, track.h}, 4.0f, look().ring[0], look().ring[1]);
            const float kx = track.x + track.w * t;
            list.shadow({kx - 14.0f, track.cy() - 14.0f, 28.0f, 28.0f}, 14.0f, 10.0f, look().ring[1].with_alpha(0.55f));
            list.circle(kx, track.cy(), 13.0f, kWhite);
            // 100 % (as received) is marked on the track.
            const float mark = track.x + track.w * (90.0f / 190.0f);
            list.rounded_rect({mark - 1.5f, track.y - 8.0f, 3.0f, track.h + 16.0f}, 1.5f, kWhite.with_alpha(0.35f));
        }
        const Rect focus = rows[sheet_row_].inset(-kRingPad);
        focus_glow(list, focus, 22.0f + kRingPad, 1.0f);
        focus_outline(list, focus, 22.0f + kRingPad, 1.0f);
        const ui::Hint sheet_hints[] = {{sheet_row_ == 0 ? ui::Button::cross : ui::Button::dpad,
                                         sheet_row_ == 0 ? (sheet_muted_ ? "Unmute" : "Mute") : "Volume"},
                                        {ui::Button::circle, "Close"}};
        ui::HintLayout l = layout;
        l.cy = card.y + card.h - 36.0f;
        l.size = 32.0f;
        l.text_size = 22.0f;
        ui::draw_hints(list, ink_.fonts, hint_glyphs(), sheet_hints, 2, card.x + card.w - 36.0f, true, l);
        list.pop_transform();
        list.pop_opacity();
    }

    if (need_pair_ && v.backend == "remote_play") // Remote Play needs pairing: Cross goes there
    {
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.78f));
        const Rect card{510.0f, 300.0f, 900.0f, 440.0f};
        list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(card, 28.0f, kRaised);
        ui::text(list, ink_.fonts.display, "Pair Go Live first", card.x + 56.0f, card.y + 92.0f, 48.0f, kText);
        ui::paragraph(list, ink_.fonts.regular,
                      "Remote Play needs pairing once with this console. Open "
                      "Settings, Go Live, Pairing, and enter the PIN from the PS5's Link Device "
                      "screen. Remote Play must be on for a console user signed in to PSN.",
                      card.x + 58.0f, card.y + 150.0f, 26.0f, card.w - 116.0f, 38.0f, kDim, 6, gfx::Align::left);
        const ui::Hint pair_hints[] = {{ui::Button::cross, "Open Settings"}, {ui::Button::circle, "Close"}};
        ui::HintLayout l = layout;
        l.cy = card.y + card.h - 44.0f;
        ui::draw_hints(list, ink_.fonts, hint_glyphs(), pair_hints, 2, card.x + card.w - 48.0f, true, l);
    }
    if (need_replug_ && v.backend == "remote_play") // Includes the controller-audio worker's handback.
        confirm_card(list, ink_, "Replug your controller",
                     v.replug == "unknown"
                         ? "The console can't tell how your controller is connected. If USB call audio used it since it "
                           "was plugged in, unplug and replug it first, or the PS button may end the stream."
                         : "USB call audio has used your controller since it was last plugged in. Unplug its USB cable "
                           "and plug it back in first, or the PS button may ask who is using it and end the "
                           "stream.",
                     "Go Live");
}

void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Call &call)
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.72f));
    const Rect card{560.0f, 268.0f, 800.0f, 520.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const discord::User caller = person_for(s, call.peer_id);
    const float cx = card.cx(), cy = card.y + 136.0f;
    list.ring(cx, cy, 104.0f, 5.0f, kCoral);
    discord::User face = caller;
    face.voice_room.clear();
    avatar(list, ink, face, cx, cy, 94.0f, false);
    ui::text(list, ink.fonts.semibold, "Incoming call", cx, card.y + 292.0f, 26.0f, kCoral, gfx::Align::center);
    ui::text(list, ink.fonts.display, fit(ink.fonts.display, caller.name, 52.0f, card.w - 80.0f), cx, card.y + 364.0f,
             52.0f, kText, gfx::Align::center);
    ui::text(list, ink.fonts.regular, "Direct voice call", cx, card.y + 410.0f, 25.0f, kDim, gfx::Align::center);
    const ui::Hint hints[] = {{ui::Button::cross, "Answer"}, {ui::Button::circle, "Decline"}};
    ui::HintLayout layout;
    layout.size = 32.0f;
    layout.text_size = 22.0f;
    layout.cy = card.y + card.h - 50.0f;
    layout.item_gap = 34.0f;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 2, card.x + card.w - 40.0f, true, layout);
}

} // namespace screens
