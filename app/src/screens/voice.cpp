// ps5-discord - The voice room and the incoming call (framework frames 10a, 10).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - the title (room or friend), who is in it and for how long, and the
//     connection pill (state, then the ping);
//   - everybody in the call as a tile, with or without a picture (watch_stage.hpp);
//   - Mute, Deafen, Audio, Go Live (the game, through Remote Play) and Leave.
// Square mutes, Triangle deafens, Circle on the controls goes back and leaves the call running.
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

constexpr float kCtrlY = 950.0f;
constexpr float kCtrlR = 46.0f;
constexpr float kCtrlX[] = {720.0f, 840.0f, 960.0f, 1080.0f, 1200.0f};
constexpr float kPanelBottom = 724.0f; // the audio and person panels

enum Control : int
{
    kMute,
    kDeafen,
    kAudio,
    kShare, // Go Live
    kLeave,
    kControls,
};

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

bool seated(const discord::Snapshot &s, const std::string &channel, const std::string &id)
{
    const auto seats = s.seats.find(channel);
    return seats != s.seats.end() &&
           std::any_of(seats->second.begin(), seats->second.end(), [&](const discord::VoiceSeat &seat) { return seat.user_id == id; });
}

// A monitor with its stand: the screen share the milestone does not have yet.
void monitor(DrawList &list, float cx, float cy, float s, Color c)
{
    list.bordered_rect({cx - s * 0.5f, cy - s * 0.4f, s, s * 0.66f}, s * 0.08f, Color::rgb(0, 0.0f), s * 0.07f, c);
    list.line(cx, cy + s * 0.26f, cx, cy + s * 0.44f, s * 0.07f, c);
    list.line(cx - s * 0.25f, cy + s * 0.44f, cx + s * 0.25f, cy + s * 0.44f, s * 0.07f, c);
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
    stage_.reset(!channel_id.empty() && channel_ == channel_id, channel_id);
    channel_ = channel_id;
    focus_ = kMute;
    person_ = {};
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

std::vector<VoiceRoom::PersonRow> VoiceRoom::person_rows(const discord::Snapshot &s, const std::string &id) const
{
    std::vector<PersonRow> out;
    if (const auto seats = s.seats.find(s.voice.channel_id); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
            if (seat.user_id == id)
            {
                if (seat.streaming && s.watch_limit > 0) out.push_back(PersonRow::watch);
                if (seat.camera && s.voice.cameras) out.push_back(PersonRow::camera);
            }
    out.push_back(PersonRow::volume);
    out.push_back(PersonRow::mute);
    return out;
}

// Everything pressed while a person's panel is open is for it.
void VoiceRoom::update_panel(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                             std::vector<discord::Request> &requests)
{
    using hui::audio::Cue;
    if (!eligible(s, channel_, person_.id) || !seated(s, channel_, person_.id))
    {
        person_ = {}; // discard input meant for the departed person
        return;
    }
    // The rows change when somebody starts or stops: the chosen one stays the chosen one, or it is the volume.
    const std::vector<PersonRow> rows = person_rows(s, person_.id);
    auto found = std::find(rows.begin(), rows.end(), person_.row);
    const bool lost = found == rows.end();
    if (lost) found = std::find(rows.begin(), rows.end(), PersonRow::volume);
    person_.at = static_cast<int>(found - rows.begin());
    person_.row = *found;
    if (lost) return; // the press was meant for the row that is gone
    if (input.is_pressed(Action::back))
    {
        person_.at = -1;
        feedback.play(Cue::back);
        return;
    }
    const int dx = input.nav == Direction::left ? -1 : input.nav == Direction::right ? 1 : 0;
    const int dy = input.nav == Direction::up ? -1 : input.nav == Direction::down ? 1 : 0;
    if (dy)
    {
        const int row = std::clamp(person_.at + dy, 0, static_cast<int>(rows.size()) - 1);
        if (row != person_.at) feedback.play(Cue::focus);
        person_.at = row;
        person_.row = rows[static_cast<std::size_t>(row)];
        return;
    }
    auto audio = playback(s, person_.id);
    const PersonRow row = person_.row;
    if (row == PersonRow::watch || row == PersonRow::camera)
    {
        if (!input.is_pressed(Action::confirm)) return;
        stage_.watch(s, person_.id, row == PersonRow::camera, requests);
        feedback.play(Cue::toggle);
        person_ = {};
        return;
    }
    if (row == PersonRow::volume && dx)
    {
        const int volume = std::clamp(audio.volume + 10 * dx, 0, 200);
        if (volume == audio.volume) return;
        audio.volume = volume;
        feedback.play(Cue::slider);
    }
    else if (row == PersonRow::mute && input.is_pressed(Action::confirm))
    {
        audio.muted = !audio.muted;
        feedback.play(Cue::toggle);
    }
    else
        return;

    discord::Request r;
    r.kind = discord::Request::Kind::voice_person;
    r.user_id = person_.id;
    r.value = audio.volume;
    r.mute = audio.muted;
    r.person_seq = ++person_seq_;
    edits_[r.user_id] = {audio, r.person_seq};
    requests.push_back(r);
}

bool VoiceRoom::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                       std::vector<discord::Request> &requests)
{
    const discord::Voice &v = s.voice;
    const bool live = v.active();
    if (account_ != s.account)
    {
        account_ = s.account;
        stage_.reset();
        person_ = {};
        edits_.clear();
        toasts_.clear(true);
    }
    bool moved = false; // to another call, under an open panel
    if (live && channel_ != v.channel_id)
    {
        moved = person_.at >= 0;
        person_ = {};
        channel_ = v.channel_id;
    }
    // GET replaces saved values but only a POST reply retires a local edit.
    std::erase_if(edits_, [&](const auto &item) {
        if (item.second.seq == s.person_failed && item.first == s.person_failed_id &&
            eligible(s, channel_, item.first) && seated(s, channel_, item.first))
            toasts_.push(ui::StatusKind::danger, T("Couldn't save audio settings"));
        return item.second.seq <= s.person_reply;
    });
    person_seq_ = std::max(person_seq_, s.person_reply);
    toasts_.style.theme = widget_theme();
    toasts_.update(dt, feedback);
    if (watch_refusals_ != s.watch_refusals)
    {
        if (watch_refusals_ < s.watch_refusals && !s.watch_refused.empty())
            toasts_.push(ui::StatusKind::danger, s.watch_refused);
        watch_refusals_ = s.watch_refusals;
    }
    stage_.tick(s, channel_, input, relay_prompt_ || audio_open_ || need_pair_ || need_replug_ || person_.at >= 0, dt);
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
    auto set = [&](const char *which, bool on) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_set;
        r.content = which;
        r.mute = r.deaf = on;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    };
    if (moved)
        return true;
    if (person_.at >= 0)
    {
        update_panel(s, input, feedback, requests);
        return true;
    }
    // Own mute and deafen work everywhere but under a panel.
    if (input.is_pressed(Action::west) && live)
        set("mute", !(v.muted || v.system_mute));
    if (input.is_pressed(Action::north) && live)
        set("deaf", !v.deafened);
    if (stage_.slipped())
        return true;
    switch (stage_.update(s, input, feedback, requests))
    {
    case WatchStage::Result::used:
        return true;
    case WatchStage::Result::person:
        person_.id = stage_.person();
        person_.at = 0;
        person_.row = person_rows(s, person_.id).front();
        feedback.play(hui::audio::Cue::modal_open);
        return true;
    case WatchStage::Result::idle:
        break;
    }
    if (input.nav == Direction::up)
    {
        if (stage_.enter(s, kCtrlX[focus_]))
            feedback.play(hui::audio::Cue::focus);
        return true;
    }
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
    const float right = 1920.0f - kMargin;
    const bool here = v.active() && v.channel_id == channel;
    // A note about the relay stands at the same place as the one about Go Live, and goes first.
    const bool relay_line = relay_wait_ || relay_pending_ || relay_notice_ > 0.0f || s.overlay_pick.result == "pending";
    // Why the call failed, or Go Live: what it is doing, or why it stopped.
    std::string note;
    bool failed = false;
    if (here && v.state == discord::VoiceState::error)
        note = v.error, failed = true;
    else if (here && !v.broadcast.empty() && v.broadcast != "off")
    {
        failed = v.broadcast == "error";
        note = v.broadcast == "live" && !v.broadcast_notice.empty() ? std::string(T("Live")) + " · " + T(v.broadcast_notice)
               : v.broadcast == "live" && v.effective_owner == "remote_play" ? T("Live · controller mic, speaker and game input")
               : v.broadcast == "live" && v.effective_owner == "controller"  ? T("Live · call audio on the controller")
               : v.broadcast == "live"                                       ? T("Live")
               : v.broadcast == "starting"                                   ? T("Going live…")
                                                                             : v.broadcast_error;
    }

    // Title and what the room is doing.
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room_title(s, channel), 60.0f, 1200.0f), kMargin,
             kTitleBaseline, 60.0f, kText);
    const std::string calling = calling_who(s, channel);
    if (!calling.empty())
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, Tf("Calling {0}…", {calling}), 28.0f, 1000.0f),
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
            if (*cleaned && !muted && !v.deafened && note.empty() && !relay_line)
            {
                const float at = x + std::max(66.0f, ink_.fonts.regular.measure(T("Mic"), 24.0f) + 16.0f) + 200.0f + 36.0f;
                clean_sound(list, at + 13.0f, 142.0f, 28.0f, kOnline);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, cleaned, 24.0f, 1920.0f - kMargin - at - 43.0f), at + 43.0f, 150.0f, 24.0f, kDim);
            }
        }
    }
    else
        ui::text(list, ink_.fonts.regular, T("Not in voice"), kMargin, 150.0f, 28.0f, kDim);
    if (!note.empty() && !relay_line)
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, note, 26.0f, 700.0f), right, 150.0f, 26.0f, failed ? kDndInk : kDim,
                 gfx::Align::right);
    if (false && here) // parked with controller audio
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
    const float pw = ink_.fonts.regular.measure(link, 24.0f) + 84.0f;
    const Rect pill{right - pw, 46.0f, pw, 64.0f};
    card(list, pill, 32.0f);
    list.circle(pill.x + 36.0f, pill.cy(), 9.0f, here ? connection_dot(v) : kFaint);
    ui::text(list, ink_.fonts.regular, link, pill.x + 60.0f, pill.cy() + 9.0f, 24.0f, kText);

    const bool person = person_.at >= 0 && eligible(s, channel, person_.id);
    stage_.draw(s, list, [&](const std::string &id) { return playback(s, id); }, !person);

    // Controls. Mute and Deafen need a connection; Share is drawn faint.
    const bool usable = v.active();
    for (int c = 0; c < kControls; ++c)
    {
        const float x = kCtrlX[c];
        const bool lit = c == kMute ? muted : c == kDeafen ? v.deafened : c == kShare ? v.broadcast == "live" : false;
        const float alpha = !usable && c != kLeave ? 0.4f : 1.0f;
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
                mic_off(list, x, kCtrlY, 44.0f, kDnd);
            else
                mic(list, x, kCtrlY, 44.0f, kOnline);
            break;
        case kDeafen:
            headphones(list, x, kCtrlY, 44.0f, kText, v.deafened);
            break;
        case kAudio:
            // Three mixer sliders: device and level choices, unlike Deafen's headphones.
            for (int i = 0; i < 3; ++i)
            {
                const float sx = x + (i - 1) * 13.0f, knob = kCtrlY + (i == 1 ? 8.0f : -8.0f);
                list.line(sx, kCtrlY - 18.0f, sx, kCtrlY + 18.0f, 3.0f, kText);
                list.circle(sx, knob, 6.0f, kText);
            }
            break;
        case kShare:
            monitor(list, x, kCtrlY, 40.0f, kText);
            break;
        case kLeave:
            hang_up(list, x, kCtrlY, 40.0f, kOnDanger);
            break;
        }
        list.pop_opacity();
        if (!person && !stage_.active() && focus_ == c)
            focus_outline(list, {x - kCtrlR - 6.0f, kCtrlY - kCtrlR - 6.0f, 2 * kCtrlR + 12.0f, 2 * kCtrlR + 12.0f},
                          kCtrlR + 6.0f, 1.0f);
    }

    ui::Hint hints[8];
    int count = 0;
    if (person)
    {
        const std::vector<PersonRow> rows = person_rows(s, person_.id);
        const PersonRow row = rows[std::min(static_cast<std::size_t>(person_.at), rows.size() - 1)];
        hints[count++] = row == PersonRow::volume ? ui::Hint{ui::Button::dpad, T("Adjust")}
                         : row == PersonRow::mute ? ui::Hint{ui::Button::cross, T("Toggle")}
                                                  : ui::Hint{ui::Button::cross, T("Watch")};
        hints[count++] = {ui::Button::circle, T("Back")};
    }
    else
    {
        if (stage_.active())
            count = stage_.hints(s, hints);
        else
        {
            // The round buttons carry no words: the hint names the chosen one.
            const char *label = focus_ == kMute     ? (muted ? T("Unmute") : T("Mute"))
                                : focus_ == kDeafen ? (v.deafened ? T("Undeafen") : T("Deafen"))
                                : focus_ == kAudio  ? T("Audio")
                                : focus_ == kShare  ? (v.broadcast == "live" || v.broadcast == "starting" ? T("Stop live") : T("Go Live"))
                                                    : T("Leave");
            hints[count++] = {ui::Button::dpad, T("Move")};
            hints[count++] = {ui::Button::cross, label};
            hints[count++] = {ui::Button::circle, T("Back")};
        }
        hints[count++] = {ui::Button::square, muted ? T("Unmute") : T("Mute")};
        hints[count++] = {ui::Button::triangle, v.deafened ? T("Undeafen") : T("Deafen")};
    }
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    stage_.draw_over(s, list);
    if (!stage_.covers() && !stage_.asks()) ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, count, right, true, layout);

    const discord::User who = person ? person_for(s, person_.id) : discord::User{};
    draw_panels(s, list, person ? &who : nullptr, layout);
}

void VoiceRoom::draw_panels(const discord::Snapshot &s, DrawList &list, const discord::User *person, const ui::HintLayout &layout) const
{
    const discord::Voice &v = s.voice;
    const float right = 1920.0f - kMargin;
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
        const std::vector<PersonRow> rows = person ? person_rows(s, person->id) : std::vector<PersonRow>{};
        const int count = person ? static_cast<int>(rows.size()) : audio_list_ ? std::min(6, std::max(0, n - first)) : 2;
        const Rect panel{650.0f, kPanelBottom - count * 68.0f, 620.0f, 76.0f + count * 68.0f};
        list.shadow(panel, 20.0f, 40.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(panel, 20.0f, kRaised);
        const std::string title = person ? fit(ink_.fonts.semibold, person->name, 30.0f, 564.0f)
                                  : audio_list_ ? (input_device ? T("Input device") : T("Output device")) : T("Audio");
        ui::text(list, ink_.fonts.semibold, title, panel.x + 28.0f, panel.y + 48.0f, 30.0f, kText);
        for (int i = 0; i < count; ++i)
        {
            const Rect r{panel.x + 16.0f, panel.y + 68.0f + i * 68.0f, panel.w - 32.0f, 60.0f};
            const bool focused = person ? i == person_.at
                                 : audio_list_ ? (focused_idx >= 0 && first + i == focused_idx) : i == audio_row_;
            if (focused && !person) list.rounded_rect(r, 12.0f, kRaisedHigh);
            if (person)
            {
                const auto audio = playback(s, person->id);
                const PersonRow row = rows[static_cast<std::size_t>(i)];
                const char *label = row == PersonRow::watch    ? T("Watch stream")
                                    : row == PersonRow::camera ? T("Watch camera")
                                    : row == PersonRow::volume ? T("Volume")
                                                               : T("Mute for me");
                ui::text(list, ink_.fonts.regular, label, r.x + 16.0f, r.cy() + 9.0f,
                         row == PersonRow::volume ? fit_size(ink_.fonts.regular, label, 25.0f, r.w - 480.0f) : 25.0f, kText);
                if (row == PersonRow::volume)
                    slider(list, ink_, r.x + r.w - 16.0f, r.cy(), audio.volume / 10.0f, 10, 20);
                else if (row == PersonRow::mute)
                    toggle(list, r.x + r.w - 16.0f, r.cy(), audio.muted);
                else
                    chevron(list, r.x + r.w - 22.0f, r.cy(), kDim);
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
