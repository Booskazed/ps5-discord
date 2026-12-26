// ps5-discord - The voice room and the incoming call (framework frames 10a, 10).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - the title (room or friend), who is in it and for how long, and the
//     connection pill (state, then the ping);
//   - the faces: speaking ring, muted and deafened badges, Ringing for a call
//     that has not been answered yet;
//   - Mute, Deafen, Audio, Go Live (the game, through Remote Play) and Leave.
// Square mutes, Triangle deafens, Circle goes back and leaves the call running.
// Audio opens the connected input/output device choices.

#include "screens/voice.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "screens/style.hpp"
#include "discord/audio_devices.hpp"
#include "discord/golive_health.hpp"
#include "ui/glyphs.hpp"
#include "core/i18n.hpp"

namespace screens
{

// Shared with Settings.
void toggle(DrawList &list, float right, float cy, bool on);
void slider(DrawList &list, const Ink &ink, float right, float cy, float level, int percent, int maximum);

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

constexpr float kCellW = (1920.0f - 2.0f * kMargin) / 6.0f;
constexpr int kCols = 6;
constexpr float kRowY = 316.0f; // first row's centre
constexpr float kRowGap = 262.0f; // room for a face, its name and its state
constexpr float kFaceR = 76.0f;
constexpr int kMaxCells = 2 * kCols;
constexpr float kCtrlY = 860.0f;
constexpr float kCtrlR = 62.0f;
constexpr float kCtrlX[] = {480.0f, 720.0f, 960.0f, 1200.0f, 1440.0f};

enum Control : int
{
    kMute,
    kDeafen,
    kAudio,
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

float face_x(int i)
{
    return kMargin + kFaceR + (i % kCols) * kCellW;
}

bool eligible(const discord::Snapshot &s, const std::string &id)
{
    return s.voice.state == discord::VoiceState::connected && !s.voice.channel_id.empty() &&
           !s.me.id.empty() && !id.empty() && id != s.me.id;
}

// A person in the room; a stranger shows as "Someone" until their name is known.
discord::User person_for(const discord::Snapshot &s, const std::string &id)
{
    if (const discord::User *u = discord::find_user(s, id))
        return *u;
    discord::User u;
    u.id = id;
    u.name = T("Someone");
    return u;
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
        {
            if (const auto *group = discord::find_group(s, channel))
                return group->title;
            return person_for(s, id).name;
        }
    return {};
}

// 42:10, or 1:02:03 past an hour.
std::string elapsed_text(std::int64_t ms)
{
    const long total = static_cast<long>(std::max<std::int64_t>(0, ms) / 1000);
    char out[32]; // GCC's format-truncation check needs room for any long; hours are capped too
    if (total >= 3600)
        std::snprintf(out, sizeof out, "%ld:%02ld:%02ld", std::min(total / 3600, 99999L), (total % 3600) / 60,
                      total % 60);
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
        return T("Not connected");
    case discord::VoiceState::joining:
        return T("Joining…");
    case discord::VoiceState::connecting:
        return T("Connecting…");
    case discord::VoiceState::securing:
        return T("Securing…");
    case discord::VoiceState::connected:
        return v.ping_ms > 0 ? std::string(T("Connected")) + " · " + std::to_string(v.ping_ms) + " ms" : std::string(T("Connected"));
    case discord::VoiceState::error:
        return T("Connection lost");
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
    list.circle(cx, cy, r + 5.0f, page_at(cx, cy));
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

void draw_face(DrawList &list, const Ink &ink, const Face &f, float cx, float cy, discord::PersonAudio audio)
{
    if (f.ringing)
        list.push_opacity(0.5f);
    const bool speaking = f.user.speaking && !f.ringing;
    if (speaking) // the speaking ring: audio will drive it; the hook is the User's flag
        list.ring(cx, cy, kFaceR + 7.0f, 5.0f, kAccent);
    discord::User face = f.user;
    face.voice_room.clear(); // the room's own ring says who is talking, not the green "in voice"
    avatar(list, ink, face, cx, cy, kFaceR, false);
    if (f.muted)
        badge(list, cx + kFaceR * 0.72f, cy + kFaceR * 0.72f, 22.0f,
              [](DrawList &l, float x, float y, float s) { mic_off(l, x, y, s, kDim); });
    if (f.deaf)
        badge(list, cx - kFaceR * 0.72f, cy + kFaceR * 0.72f, 22.0f,
              [](DrawList &l, float x, float y, float s) { headphones(l, x, y, s, kDim, true); });
    if (audio.muted)
    {
        const float x = cx + 55.0f, y = cy - 55.0f;
        list.circle(x, y, 22.0f, page_at(x, y));
        speaker(list, x, y, 26.0f, kAccentInk);
        list.line(x - 11.0f, y - 11.0f, x + 11.0f, y + 11.0f, 3.0f, kAccentInk);
    }
    else if (audio.volume != 100)
    {
        list.rounded_rect({cx + 12.0f, cy - 76.0f, 104.0f, 40.0f}, 20.0f, kGround);
        speaker(list, cx + 34.0f, cy - 56.0f, 20.0f, kStrong);
        ui::text(list, ink.fonts.semibold, std::to_string(audio.volume) + "%", cx + 78.0f, cy - 48.0f,
                 22.0f, kText, gfx::Align::center);
    }
    ui::text(list, ink.fonts.semibold, fit(ink.fonts.semibold, f.user.name, 28.0f, kCellW - 30.0f), cx,
             cy + kFaceR + 46.0f, 28.0f, kText, gfx::Align::center);
    const char *status = f.ringing ? T("Ringing…")
                         : speaking ? T("Speaking")
                         : f.deaf   ? T("Deafened")
                         : f.muted  ? T("Muted")
                                    : T("In voice");
    ui::text(list, ink.fonts.regular, status, cx, cy + kFaceR + 78.0f, 23.0f, kDim, gfx::Align::center);
    if (f.ringing)
        list.pop_opacity();
}

} // namespace

std::string room_title(const discord::Snapshot &s, const std::string &channel)
{
    if (s.voice.active() && s.voice.channel_id == channel && !s.voice.room_name.empty())
        return s.voice.room_name;
    if (const auto *group = discord::find_group(s, channel))
        return group->title;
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
    return T("Voice");
}

int VoiceRoom::find_audio_focus(const std::vector<discord::AudioDeviceChoice> &devices) const
{
    if (audio_focus_.choice < 0)
        return -1;
    for (std::size_t i = 0; i < devices.size(); ++i)
    {
        const auto &d = devices[i];
        if (d.choice != audio_focus_.choice)
            continue;
        if (d.choice == 4 && (d.vid != audio_focus_.vid || d.pid != audio_focus_.pid))
            continue;
        if (d.choice == 3 && d.name != audio_focus_.bt_name)
            continue;
        return static_cast<int>(i);
    }
    return -1;
}

void VoiceRoom::set_audio_focus(const discord::AudioDeviceChoice &device)
{
    audio_focus_.choice = device.choice;
    audio_focus_.vid = device.choice == 4 ? device.vid : 0;
    audio_focus_.pid = device.choice == 4 ? device.pid : 0;
    audio_focus_.bt_name = device.choice == 3 ? device.name : std::string();
}

void VoiceRoom::open(const std::string &channel_id)
{
    // A pick the core still holds shows through s.overlay_pick (see core_loading below).
    relay_input_ = relay_wait_ = relay_pending_ = relay_uncertain_ = relay_error_ = false;
    relay_seen_ = relay_reply_ = 0;
    relay_notice_ = relay_wait_left_ = 0.0f;
    channel_ = channel_id;
    focus_ = kMute;
    face_ = {};
    toasts_.clear(true);
    audio_open_ = audio_list_ = relay_prompt_ = false;
    need_pair_ = open_setup_ = false;
    audio_focus_ = {};
}

discord::PersonAudio VoiceRoom::playback(const discord::Snapshot &s, const std::string &id) const
{
    if (auto edit = edits_.find(id); edit != edits_.end() && edit->second.seq > s.person_reply)
        return edit->second.audio;
    if (auto saved = s.people.find(id); saved != s.people.end())
        return saved->second;
    return {};
}

// Seats are the prefix of faces_in() before the ringing invitees. Only the id
// identifies the target; its old cell is used solely to recover after a departure.
bool VoiceRoom::update_faces(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                             std::vector<discord::Request> &requests)
{
    using hui::audio::Cue;
    const auto seats = s.seats.find(s.voice.channel_id);
    const int count = seats == s.seats.end() ? 0 : static_cast<int>(seats->second.size());
    auto id = [&](int i) -> const std::string & { return seats->second[i].user_id; };
    auto find = [&](const std::string &user) {
        for (int i = 0; i < count; ++i)
            if (id(i) == user && eligible(s, user)) return i;
        return -1;
    };
    // GET replaces saved values but only a POST reply retires a local edit.
    std::erase_if(edits_, [&](const auto &item) {
        if (item.second.seq == s.person_failed && item.first == s.person_failed_id &&
            channel_ == s.voice.channel_id && find(item.first) >= 0)
            toasts_.push(ui::StatusKind::danger, T("Couldn't save audio settings"));
        return item.second.seq <= s.person_reply;
    });
    const bool changed = channel_ != s.voice.channel_id || s.voice.state != discord::VoiceState::connected;
    if (s.voice.active()) channel_ = s.voice.channel_id;
    if (changed || count == 0)
    {
        const bool consumed = face_.active;
        face_ = {};
        return consumed;
    }

    const int last_row = (count - 1) / kCols;
    face_.first_row = std::min(face_.first_row, std::max(0, last_row - 1));
    auto select = [&](int i) {
        if (i < 0)
        {
            face_ = {};
            return;
        }
        face_.active = true;
        face_.id = id(i);
        face_.at = i;
        face_.first_row = std::clamp(face_.first_row, i / kCols - 1, i / kCols);
    };
    // Search one row at a time, left to right so ties go left.
    auto nearest = [&](int row, int step, float x) {
        for (; row >= 0 && row <= last_row; row += step)
        {
            int best = -1;
            for (int i = row * kCols; i < std::min(count, (row + 1) * kCols); ++i)
                if (eligible(s, id(i)) && (best < 0 || std::abs(face_x(i) - x) < std::abs(face_x(best) - x)))
                    best = i;
            if (best >= 0) return best;
        }
        return -1;
    };
    const int at = face_.id.empty() ? -1 : find(face_.id);
    if (!face_.active)
    {
        if (at < 0) face_.id.clear();
        if (input.nav != Direction::up) return false;
        select(at >= 0 ? at : nearest(std::min(last_row, face_.first_row + 1), -1, kCtrlX[focus_]));
        if (face_.active) feedback.play(Cue::focus);
        return face_.active;
    }
    if (at < 0)
    {
        face_.panel = -1;
        int best = -1;
        float distance = 0.0f;
        for (int i = 0; i < count; ++i)
        {
            const float dx = face_x(i) - face_x(face_.at), dy = (i / kCols - face_.at / kCols) * kRowGap;
            if (eligible(s, id(i)) && (best < 0 || dx * dx + dy * dy < distance))
            {
                best = i;
                distance = dx * dx + dy * dy;
            }
        }
        select(best);
        return true; // discard input meant for the departed person
    }
    if (at != face_.at) select(at);
    if (input.is_pressed(Action::back))
    {
        if (face_.panel >= 0)
            face_.panel = -1;
        else
            face_.active = false;
        feedback.play(Cue::back);
        return true;
    }
    const int dx = input.nav == Direction::left ? -1 : input.nav == Direction::right ? 1 : 0;
    const int dy = input.nav == Direction::up ? -1 : input.nav == Direction::down ? 1 : 0;
    if (face_.panel >= 0)
    {
        if (dy)
        {
            const int row = std::clamp(face_.panel + dy, 0, 1);
            if (row != face_.panel) feedback.play(Cue::focus);
            face_.panel = row;
            return true;
        }
        auto audio = playback(s, face_.id);
        if (face_.panel == 0 && dx)
        {
            const int volume = std::clamp(audio.volume + 10 * dx, 0, 200);
            if (volume == audio.volume) return true;
            audio.volume = volume;
            feedback.play(Cue::slider);
        }
        else if (face_.panel == 1 && input.is_pressed(Action::confirm))
        {
            audio.muted = !audio.muted;
            feedback.play(Cue::toggle);
        }
        else
            return true;

        discord::Request r;
        r.kind = discord::Request::Kind::voice_person;
        r.user_id = face_.id;
        r.value = audio.volume;
        r.mute = audio.muted;
        r.person_seq = ++person_seq_;
        edits_[r.user_id] = {audio, r.person_seq};
        requests.push_back(r);
        return true;
    }
    if (dx || dy)
    {
        int next = -1;
        if (dx)
        {
            for (int i = at + dx; i >= 0 && i < count && i / kCols == at / kCols; i += dx)
                if (eligible(s, id(i)))
                {
                    next = i;
                    break;
                }
        }
        else
            next = nearest(at / kCols + dy, dy, face_x(at));
        if (next >= 0)
            select(next);
        else if (dy > 0)
            face_.active = false;
        feedback.play(next >= 0 || dy > 0 ? Cue::focus : Cue::error);
        return true;
    }
    if (input.is_pressed(Action::confirm))
    {
        face_.panel = 0;
        feedback.play(Cue::modal_open);
        return true;
    }
    return false; // Square and Triangle still control our own mic and headphones.
}

bool VoiceRoom::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                       std::vector<discord::Request> &requests)
{
    const discord::Voice &v = s.voice;
    const bool live = v.active();
    if (account_ != s.account)
    {
        account_ = s.account;
        face_ = {};
        edits_.clear();
        toasts_.clear(true);
    }
    person_seq_ = std::max(person_seq_, s.person_reply);
    toasts_.style.theme = widget_theme();
    toasts_.update(dt, feedback);
    // The overlay can start Go Live while the card is open.
    if (!live || v.broadcast == "live" || v.broadcast == "starting" ||
        !discord::golive_remote_play_wanted(s) || discord::golive_remote_play_ready(s))
        need_pair_ = false;
    relay_notice_ = std::max(0.0f, relay_notice_ - dt);
    if (!live) {
        relay_prompt_ = relay_wait_ = relay_pending_ = relay_uncertain_ = relay_error_ = false;
        relay_notice_ = relay_wait_left_ = 0.0f;
    }
    const bool pick_direction = s.overlay_pick.dir == (relay_input_ ? "input" : "output");
    if (relay_wait_ && s.overlay_pick.seq != relay_seen_ && pick_direction &&
        !s.overlay_pick.result.empty())
    {
        relay_seen_ = s.overlay_pick.seq;
        relay_wait_ = false;
        relay_pending_ = s.overlay_pick.result == "pending";
        if (s.overlay_pick.result == "failed") relay_notice_ = 5.0f;
    }
    if (relay_pending_ && (s.overlay_pick.seq != relay_seen_ || !pick_direction ||
                           s.overlay_pick.result != "pending"))
    {
        relay_pending_ = false;
        if (s.overlay_pick.seq == relay_seen_ && pick_direction && s.overlay_pick.result == "failed")
            relay_notice_ = 5.0f;
    }
    if (relay_wait_ && s.relay_pick_reply != relay_reply_ && !s.relay_pick_error.empty())
    {
        relay_wait_ = false;
        relay_error_ = true; // the request never reached the core: show why
        relay_notice_ = 5.0f;
    }
    if (relay_wait_ && (relay_wait_left_ -= dt) <= 0.0f)
    {
        relay_wait_ = false;
        relay_uncertain_ = true;
        relay_notice_ = 5.0f;
    }
    // A pick the core still holds (screen reopened, or confirmed late): follow it, so
    // a failure is still reported. An open question keeps its direction, and a message
    // its 5 s, first.
    if (live && !relay_prompt_ && relay_notice_ <= 0.0f && !relay_wait_ && !relay_pending_ &&
        s.overlay_pick.result == "pending")
    {
        relay_pending_ = true;
        relay_seen_ = s.overlay_pick.seq;
        relay_input_ = s.overlay_pick.dir == "input";
        relay_uncertain_ = relay_error_ = false;
    }
    if (relay_prompt_)
    {
        if (input.is_pressed(Action::back))
        {
            relay_prompt_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        else if (input.is_pressed(Action::confirm))
        {
            discord::Request r;
            r.kind = discord::Request::Kind::relay_pick;
            r.content = relay_input_ ? "input" : "output";
            requests.push_back(r);
            relay_reply_ = s.relay_pick_reply;
            relay_seen_ = s.overlay_pick.seq;
            relay_pending_ = relay_uncertain_ = relay_error_ = false;
            relay_wait_ = true;
            relay_wait_left_ = 30.0f;
            relay_prompt_ = false;
            relay_notice_ = 0.0f;
            feedback.play(hui::audio::Cue::toggle);
        }
        return true;
    }
    if (audio_open_)
    {
        const bool input_device = audio_row_ == 0;
        const auto devices = discord::audio_devices(s, input_device);
        const int n = static_cast<int>(devices.size());
        const int focused_idx = audio_list_ ? find_audio_focus(devices) : -1;
        if (focused_idx >= 0)
            audio_at_ = focused_idx;
        if (input.is_pressed(Action::back))
        {
            if (audio_list_)
            {
                audio_list_ = false;
                audio_focus_ = {};
            }
            else
                audio_open_ = false;
            feedback.play(hui::audio::Cue::back);
        }
        else if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int move = input.nav == Direction::down ? 1 : -1;
            if (audio_list_)
            {
                if (n > 0)
                {
                    if (focused_idx >= 0)
                        audio_at_ = (focused_idx + move + n) % n;
                    else if (move > 0)
                        audio_at_ = audio_at_ >= 0 && audio_at_ < n ? audio_at_ : 0;
                    else
                        audio_at_ = audio_at_ > 0 ? std::min(audio_at_ - 1, n - 1) : n - 1;
                    set_audio_focus(devices[audio_at_]);
                }
            }
            else
                audio_row_ ^= 1;
            feedback.play(hui::audio::Cue::focus);
        }
        else if (input.is_pressed(Action::confirm))
        {
            if (!audio_list_)
            {
                audio_list_ = true;
                audio_at_ = discord::audio_device_selected(s, input_device, devices);
                if (audio_at_ >= 0 && audio_at_ < n)
                    set_audio_focus(devices[audio_at_]);
                else
                    audio_focus_ = {};
            }
            else if (focused_idx >= 0)
            {
                const auto &d = devices[focused_idx];
                if (relay_wait_ || relay_pending_ || s.overlay_pick.result == "pending") return true;
                if (d.choice == 1 && !s.prefs.overlay)
                {
                    relay_prompt_ = true;
                    relay_input_ = input_device;
                    audio_list_ = false;
                    audio_focus_ = {};
                    audio_at_ = discord::audio_device_selected(s, input_device, devices);
                    feedback.play(hui::audio::Cue::focus);
                    return true;
                }
                auto pref = [&](const char *key, int value) {
                    discord::Request r;
                    r.kind = discord::Request::Kind::set_pref;
                    r.content = key;
                    r.value = value;
                    requests.push_back(r);
                };
                if (d.choice == 4)
                {
                    pref(input_device ? "usb_in_vid" : "usb_out_vid", d.vid);
                    pref(input_device ? "usb_in_pid" : "usb_out_pid", d.pid);
                }
                pref(input_device ? "microphone" : "speaker", d.choice);
                audio_list_ = false;
                audio_focus_ = {};
                feedback.play(hui::audio::Cue::toggle);
            }
        }
        return true;
    }
    if (v.backend != "remote_play") need_replug_ = false;
    auto go_live = [&](bool on) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_broadcast;
        r.on = on;
        requests.push_back(r);
    };
    if (need_pair_)
    {
        if (input.is_pressed(Action::confirm))
        {
            need_pair_ = false;
            open_setup_ = true;
        }
        else if (input.is_pressed(Action::north))
        {
            need_pair_ = false;
            go_live(true);
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (input.is_pressed(Action::back))
        {
            need_pair_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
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
    if (update_faces(s, input, feedback, requests))
        return true;
    auto set = [&](const char *which, bool on) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_set;
        r.content = which;
        r.mute = r.deaf = on;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    };
    if (input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        return false; // the call goes on, on the screen behind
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
        set("mute", !(v.muted || v.system_mute));
    if (input.is_pressed(Action::north) && live)
        set("deaf", !v.deafened);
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
            set("mute", !(v.muted || v.system_mute));
        else if (focus_ == kDeafen && live)
            set("deaf", !v.deafened);
        else if (focus_ == kAudio)
        {
            audio_open_ = true;
            audio_list_ = false;
            audio_focus_ = {};
            audio_row_ = 0;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live && discord::golive_remote_play_wanted(s) &&
                 !discord::golive_remote_play_ready(s) &&
                 v.broadcast != "live" && v.broadcast != "starting")
        {
            need_pair_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        // The dummy's Remote Play session leaves the controller with the user (tested 2026-12-10).
        else if (focus_ == kShare && live && v.backend == "remote_play" && !v.rp_dummy.paired &&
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
    const bool muted = v.muted || v.system_mute;
    const std::string channel = v.active() ? v.channel_id : channel_;
    const bool dm = v.active() ? v.dm() : call_in(s, channel) != nullptr;
    paint_page(list);

    // Title and what the room is doing.
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room_title(s, channel), 60.0f, 1200.0f), kMargin,
             kTitleBaseline, 60.0f, kText);
    const std::string calling = calling_who(s, channel);
    const bool here = v.active() && v.channel_id == channel;
    if (!calling.empty())
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, Tf("Calling {0}…", {calling}), 28.0f, 1200.0f),
                 kMargin, 150.0f, 28.0f, kDim);
    else if (here)
    {
        list.circle(kMargin + 9.0f, 140.0f, 9.0f, kAccent);
        const std::string line = (dm ? Tn("{0} in call", "{0} in call", v.member_count)
                                     : Tn("{0} in voice", "{0} in voice", v.member_count)) +
                                 (v.state == discord::VoiceState::connected ? " · " + elapsed_text(s.now_ms - v.since_ms)
                                                                              : std::string());
        ui::text(list, ink_.fonts.regular, line, kMargin + 28.0f, 150.0f, 28.0f, kDim);
        if (v.state == discord::VoiceState::connected)
        {
            // The meter sits after the line: "Mic" then the bar.
            const float x = kMargin + 28.0f + ink_.fonts.regular.measure(line, 28.0f) + 40.0f;
            ui::text(list, ink_.fonts.regular, T("Mic"), x, 150.0f, 24.0f, kDim);
            mic_meter(list, x + std::max(66.0f, ink_.fonts.regular.measure(T("Mic"), 24.0f) + 16.0f), 143.0f, 200.0f, discord::mic_display_level(v.mic_level, s.prefs.mic_gain), muted);
            // What cleans the microphone at this moment; nothing while it is off, paused or has given up.
            const bool noise = v.noise_removal_state == "on";
            const bool echo = v.echo_removal_state == "on";
            const char *cleaned = noise && echo ? T("Noise and echo removal") : echo ? T("Echo removal") : noise ? T("Noise removal") : "";
            if (*cleaned && !muted && !v.deafened)
            {
                const float at = x + std::max(66.0f, ink_.fonts.regular.measure(T("Mic"), 24.0f) + 16.0f) + 200.0f + 36.0f;
                clean_sound(list, at + 13.0f, 142.0f, 28.0f, kOnline);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, cleaned, 24.0f, 1920.0f - kMargin - at - 43.0f), at + 43.0f, 150.0f, 24.0f, kDim);
            }
        }
    }
    else
        ui::text(list, ink_.fonts.regular, T("Not in voice"), kMargin, 150.0f, 28.0f, kDim);
    if (here && v.state == discord::VoiceState::error)
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, v.error, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 kDndInk);
    else if (here && !v.broadcast.empty() && v.broadcast != "off")
    {
        // Go Live: what it is doing, or why it stopped.
        const bool failed = v.broadcast == "error";
        const std::string line = v.broadcast == "live" && !v.broadcast_notice.empty()
                                     ? std::string(T("Live")) + " · " + T(v.broadcast_notice)
                                 : v.broadcast == "live" && v.effective_owner == "remote_play"
                                     ? T("Live · controller mic, speaker and game input")
                                 : v.broadcast == "live" && v.effective_owner == "controller"
                                     ? T("Live · call audio on the controller")
                                 : v.broadcast == "live"     ? T("Live")
                                 : v.broadcast == "starting" ? T("Going live…")
                                                             : v.broadcast_error;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 failed ? kDndInk : kDim);
    }
    else if (false && here) // parked with controller audio
    {
        // Where the call's audio is.
        const bool missing = v.controller == "missing";
        const std::string line = v.controller == "on" ? T("Audio on the controller")
                                 : missing ? T("Plug the controller in by USB to use its mic and speaker")
                                           : T("Audio on the TV · in a game it moves to a USB controller");
        const bool failed = missing;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 failed ? kDndInk : kDim);
    }

    // The connection, always in the top right.
    const std::string link = here ? connection_text(v) : std::string(T("Not connected"));
    const float right = 1920.0f - kMargin;
    const float pw = ink_.fonts.regular.measure(link, 24.0f) + 84.0f;
    const Rect pill{right - pw, 46.0f, pw, 64.0f};
    card(list, pill, 32.0f);
    list.circle(pill.x + 36.0f, pill.cy(), 9.0f, here ? connection_dot(v) : kFaint);
    ui::text(list, ink_.fonts.regular, link, pill.x + 60.0f, pill.cy() + 9.0f, 24.0f, kText);

    // Faces.
    const std::vector<Face> people = faces_in(s, channel);
    const int total = static_cast<int>(people.size());
    const int start = std::min(face_.first_row, std::max(0, (total - 1) / kCols - 1)) * kCols;
    const int end = std::min(start + kMaxCells, total);
    const auto selectable = [&](const Face &f) { return !f.ringing && eligible(s, f.user.id); };
    const Face *target = nullptr;
    for (int i = start; i < end; ++i)
    {
        const Face &f = people[i];
        const float cx = face_x(i), cy = kRowY + ((i - start) / kCols) * kRowGap;
        if (face_.active && channel == channel_ && f.user.id == face_.id && selectable(f))
        {
            target = &f;
            if (face_.panel < 0) list.ring(cx, cy, 94.0f, 4.0f, kStrong);
        }
        draw_face(list, ink_, f, cx, cy, selectable(f) ? playback(s, f.user.id) : discord::PersonAudio{});
    }
    if (total > kMaxCells)
    {
        const std::string range = Tf("{0} of {1}", {std::to_string(start + 1) + "–" + std::to_string(end), std::to_string(total)});
        ui::text(list, ink_.fonts.regular, range, right, 196.0f, 23.0f, kDim, gfx::Align::right);
    }

    // Controls. Mute and Deafen need a connection; Share is drawn faint.
    const bool usable = v.active();
    for (int c = 0; c < kControls; ++c)
    {
        const float x = kCtrlX[c];
        const bool share = false;
        const bool lit = c == kMute ? muted : c == kDeafen ? v.deafened : c == kShare ? v.broadcast == "live" : false;
        const float alpha = share || (!usable && c != kLeave) ? 0.4f : 1.0f;
        list.push_opacity(alpha);
        Color fill = kRaised;
        if (c == kLeave)
            fill = kDnd;
        else if (lit)
            fill = kRaisedHigh;
        lift(list, {x - kCtrlR, kCtrlY - kCtrlR, 2 * kCtrlR, 2 * kCtrlR}, kCtrlR);
        list.circle(x, kCtrlY, kCtrlR, fill);
        switch (c)
        {
        case kMute:
            if (muted)
                mic_off(list, x, kCtrlY, 56.0f, kDnd);
            else
                mic(list, x, kCtrlY, 56.0f, kOnline);
            break;
        case kDeafen:
            headphones(list, x, kCtrlY, 56.0f, kText, v.deafened);
            break;
        case kAudio:
            // Three mixer sliders: device and level choices, unlike Deafen's headphones.
            for (int i = 0; i < 3; ++i)
            {
                const float sx = x + (i - 1) * 16.0f, knob = kCtrlY + (i == 1 ? 10.0f : -10.0f);
                list.line(sx, kCtrlY - 24.0f, sx, kCtrlY + 24.0f, 4.0f, kText);
                list.circle(sx, knob, 7.0f, kText);
            }
            break;
        case kShare:
            monitor(list, x, kCtrlY, 52.0f, kText);
            break;
        case kLeave:
            hang_up(list, x, kCtrlY, 52.0f, kOnDanger);
            break;
        }
        const char *label = c == kMute ? (muted ? T("Unmute") : T("Mute"))
                            : c == kDeafen ? (v.deafened ? T("Undeafen") : T("Deafen"))
                            : c == kAudio ? T("Audio")
                            : c == kShare ? (v.broadcast == "live" || v.broadcast == "starting" ? T("Stop live") : T("Go Live"))
                                          : T("Leave");
        ui::text(list, ink_.fonts.semibold, label, x, kCtrlY + kCtrlR + 50.0f,
                 fit_size(ink_.fonts.semibold, label, 26.0f, kCtrlX[1] - kCtrlX[0] - 20.0f), kText, gfx::Align::center);
        list.pop_opacity();
        if (!target && focus_ == c)
            focus_outline(list, {x - kCtrlR - 6.0f, kCtrlY - kCtrlR - 6.0f, 2 * kCtrlR + 12.0f, 2 * kCtrlR + 12.0f},
                          kCtrlR + 6.0f, 1.0f);
    }

    const bool person = target && face_.panel >= 0;
    ui::Hint hints[5];
    int hint_count = 0;
    if (person)
    {
        hints[hint_count++] = face_.panel == 0 ? ui::Hint{ui::Button::dpad, T("Adjust")}
                                                : ui::Hint{ui::Button::cross, T("Toggle")};
        hints[hint_count++] = {ui::Button::circle, T("Back")};
    }
    else
    {
        if (target || (!audio_open_ && std::any_of(people.begin(), people.end(), selectable)))
            hints[hint_count++] = {ui::Button::dpad, target ? T("Move") : T("People")};
        hints[hint_count++] = {ui::Button::cross, target ? T("Volume") : T("Select")};
        hints[hint_count++] = {ui::Button::circle, target ? T("Controls") : T("Back")};
        hints[hint_count++] = {ui::Button::square, muted ? T("Unmute") : T("Mute")};
        hints[hint_count++] = {ui::Button::triangle, v.deafened ? T("Undeafen") : T("Deafen")};
    }
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, hint_count, right, true, layout);

    if (audio_open_ || person)
    {
        const bool input_device = audio_row_ == 0;
        const auto devices = audio_list_ ? discord::audio_devices(s, input_device)
                                         : std::vector<discord::AudioDeviceChoice>{};
        const int n = static_cast<int>(devices.size());
        const int selected = discord::audio_device_selected(s, input_device, devices);
        const int focused_idx = audio_list_ ? find_audio_focus(devices) : -1;
        const int anchor = focused_idx >= 0 ? focused_idx : (n > 0 ? std::clamp(audio_at_, 0, n - 1) : 0);
        const int first = anchor / 6 * 6;
        const int count = audio_list_ ? std::min(6, std::max(0, n - first)) : 2;
        const Rect panel{650.0f, kCtrlY - 136.0f - count * 68.0f, 620.0f, 76.0f + count * 68.0f};
        list.shadow(panel, 20.0f, 40.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(panel, 20.0f, kRaised);
        const std::string title = person ? fit(ink_.fonts.semibold, target->user.name, 30.0f, 564.0f)
                                  : audio_list_ ? (input_device ? T("Input device") : T("Output device")) : T("Audio");
        ui::text(list, ink_.fonts.semibold, title, panel.x + 28.0f, panel.y + 48.0f, 30.0f, kText);
        for (int i = 0; i < count; ++i)
        {
            const Rect r{panel.x + 16.0f, panel.y + 68.0f + i * 68.0f, panel.w - 32.0f, 60.0f};
            const bool focused = person ? i == face_.panel
                                 : audio_list_ ? (focused_idx >= 0 && first + i == focused_idx) : i == audio_row_;
            if (focused && !person) list.rounded_rect(r, 12.0f, kRaisedHigh);
            if (person)
            {
                const auto audio = playback(s, face_.id);
                const char *label = i == 0 ? T("Volume") : T("Mute for me");
                ui::text(list, ink_.fonts.regular, label, r.x + 16.0f, r.cy() + 9.0f,
                         i == 0 ? fit_size(ink_.fonts.regular, label, 25.0f, r.w - 480.0f) : 25.0f, kText);
                if (i == 0)
                    slider(list, ink_, r.x + r.w - 16.0f, r.cy(), audio.volume / 10.0f, 10, 20);
                else
                    toggle(list, r.x + r.w - 16.0f, r.cy(), audio.muted);
            }
            else if (audio_list_)
            {
                list.circle(r.x + 26.0f, r.cy(), 10.0f, kDim);
                list.circle(r.x + 26.0f, r.cy(), 7.0f, kRaised);
                if (first + i == selected) list.circle(r.x + 26.0f, r.cy(), 5.0f, kAccent);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, devices[first + i].name, 26.0f, r.w - 80.0f),
                         r.x + 52.0f, r.cy() + 9.0f, 26.0f, kText);
            }
            else
            {
                const float label_w = ui::text(list, ink_.fonts.regular, i == 0 ? T("Input device") : T("Output device"),
                                               r.x + 16.0f, r.cy() + 9.0f, 26.0f, kText);
                ui::text(list, ink_.fonts.regular,
                         fit(ink_.fonts.regular, discord::audio_device_shown(s, i == 0), 24.0f,
                             r.w - 16.0f - label_w - 24.0f - 38.0f),
                         r.x + r.w - 38.0f, r.cy() + 9.0f, 24.0f, kDim, gfx::Align::right);
                chevron(list, r.x + r.w - 22.0f, r.cy(), kDim);
            }
            if (focused) focus_outline(list, r, 12.0f, 1.0f);
        }
    }

    if (relay_wait_ || relay_pending_ || (relay_notice_ <= 0.0f && s.overlay_pick.result == "pending"))
        ui::text(list, ink_.fonts.regular, T("Loading the overlay…"), right, 150.0f, 24.0f, kDim, gfx::Align::right);
    else if (relay_notice_ > 0.0f)
        ui::text(list, ink_.fonts.regular,
                 relay_uncertain_ ? T("Couldn’t confirm the request. Check the selected source.")
                 : relay_error_ && !s.relay_pick_error.empty() ? s.relay_pick_error
                                                                : T("The overlay didn’t load. Check the selected source."),
                 right, 150.0f, 24.0f, kDndInk, gfx::Align::right);
    if (relay_prompt_)
        confirm_card(list, ink_, T("Overlay needs to be loaded"),
                     T("To capture your mic and send call audio to the TV or controller while the app is paused or a game is running, "
                       "the app loads the in-game overlay. The home screen restarts."), T("Load overlay"), T("Dismiss"));

    if (need_pair_ && v.active() && discord::golive_remote_play_wanted(s) &&
        !discord::golive_remote_play_ready(s))
    {
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.78f));
        const Rect card{510.0f, 300.0f, 900.0f, 440.0f};
        list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(card, 28.0f, kRaised);
        ui::text(list, ink_.fonts.display, T("Set up Remote Play"), card.x + 56.0f, card.y + 92.0f, 48.0f, kText);
        ui::paragraph(list, ink_.fonts.regular,
                      v.encoder_failed ? T("Go Live can’t use this PS5’s encoder.") : T("Leave the call to finish setup."),
                      card.x + 58.0f, card.y + 150.0f, 26.0f, card.w - 116.0f, 38.0f, kDim, 6, gfx::Align::left);
        const ui::Hint pair_hints[] = {{ui::Button::cross, T("Open guide")},
                                      {ui::Button::triangle, v.encoder_failed ? T("Try anyway") : T("Use the encoder")},
                                      {ui::Button::circle, T("Close")}};
        ui::HintLayout l = layout;
        l.cy = card.y + card.h - 44.0f;
        ui::draw_hints(list, ink_.fonts, hint_glyphs(), pair_hints, 3, card.x + card.w - 48.0f, true, l);
    }
    if (need_replug_ && v.backend == "remote_play") // Includes the controller-audio worker's handback.
        confirm_card(list, ink_, T("Replug your controller"),
                     v.replug == "unknown"
                         ? T("The console can't tell how your controller is connected. If USB call audio used it since it "
                           "was plugged in, unplug and replug it first, or the PS button may end the stream.")
                         : T("USB call audio has used your controller since it was last plugged in. Unplug its USB cable "
                           "and plug it back in first, or the PS button may ask who is using it and end the "
                           "stream."),
                     T("Go Live"));
    ui::Canvas canvas{list, ink_.fonts};
    toasts_.draw(canvas);
}

void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Call &call)
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.72f));
    const Rect card{560.0f, 268.0f, 800.0f, 520.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const auto *group = discord::find_group(s, call.channel_id);
    const float cx = card.cx(), cy = card.y + 136.0f;
    list.ring(cx, cy, 104.0f, 5.0f, kAccent);
    std::string title;
    if (group)
    {
        title = group->title;
        group_avatar(list, ink, s, *group, cx, cy, 94.0f);
    }
    else
    {
        discord::User face = person_for(s, call.peer_id);
        title = face.name;
        face.voice_room.clear();
        avatar(list, ink, face, cx, cy, 94.0f, false);
    }
    ui::text(list, ink.fonts.semibold, T("Incoming call"), cx, card.y + 292.0f, 26.0f, kAccentInk, gfx::Align::center);
    ui::text(list, ink.fonts.display, fit(ink.fonts.display, title, 52.0f, card.w - 80.0f), cx, card.y + 364.0f,
             52.0f, kText, gfx::Align::center);
    ui::text(list, ink.fonts.regular, group ? T("Group voice call") : T("Direct voice call"), cx, card.y + 410.0f,
             25.0f, kDim, gfx::Align::center);
    const ui::Hint hints[] = {{ui::Button::cross, T("Answer")}, {ui::Button::circle, T("Decline")}};
    ui::HintLayout layout;
    layout.size = 32.0f;
    layout.text_size = 22.0f;
    layout.cy = card.y + card.h - 50.0f;
    layout.item_gap = 34.0f;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 2, card.x + card.w - 40.0f, true, layout);
}

} // namespace screens
