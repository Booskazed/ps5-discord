// ps5-discord - The voice room (a server room or a DM call) and the incoming call.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <map>
#include <string>
#include <vector>

#include "discord/request.hpp"
#include "screens/draw.hpp"
#include "screens/watch_stage.hpp"
#include "ui/components/toast.hpp"

namespace discord
{
struct AudioDeviceChoice;
}

namespace screens
{

// A Live rooms join, or an answer, whose call ended before the core took it up. One under way settles by itself.
inline bool live_join_ended(const discord::Snapshot &s, const std::string &channel)
{
    const bool taken = s.voice.active() && s.voice.state != discord::VoiceState::error && s.voice.channel_id == channel;
    return !taken && !discord::call_in(s, channel);
}

// Only chat can start a call. A stale Live rooms press has nothing to await.
inline bool request_voice(const discord::Snapshot &s, const std::string &guild, const std::string &channel,
                          std::vector<discord::Request> &requests, bool allow_start = false)
{
    const bool join_only = guild.empty() && !allow_start;
    if (join_only && (!discord::find_group(s, channel) || !discord::call_in(s, channel)))
        return false;
    if (!(s.voice.active() && s.voice.channel_id == channel))
    {
        discord::Request r;
        r.kind = guild.empty() ? discord::Request::Kind::voice_call : discord::Request::Kind::voice_join;
        r.guild_id = guild;
        r.channel_id = channel;
        r.join_only = join_only;
        requests.push_back(r);
    }
    return true;
}

// A voice room: who is in it, how the connection is, and the controls: Mute, Deafen,
// Audio, Go Live and Leave.
class VoiceRoom
{
  public:
    explicit VoiceRoom(const Ink &ink) : ink_(ink), stage_(ink) {}

    // The room to show: a server room or DM call, joined or being joined.
    void open(const std::string &channel_id);
    const std::string &channel() const
    {
        return channel_;
    }
    // Returns false when the screen is left (Circle, or Leave).
    bool update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                hui::ui::Feedback &feedback, std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;
    // The user asked to open the Remote Play guide; reading clears it.
    bool take_setup()
    {
        const bool v = open_setup_;
        open_setup_ = false;
        return v;
    }

  private:
    friend struct VoiceRoomTestAccess;
    const Ink &ink_;
    std::string channel_;
    int focus_ = 0; // index into the controls: Mute, Deafen, Audio, Go Live, Leave
    enum class PersonRow
    {
        watch,
        camera,
        volume,
        mute,
    };
    struct PersonPanel
    {
        std::string id;
        int at = -1; // -1 closed, else the row in person_rows()
        PersonRow row = PersonRow::volume; // and what it is: the rows may change under it
    } person_;
    std::uint64_t watch_refusals_ = 0;
    struct Edit
    {
        discord::PersonAudio audio;
        std::uint64_t seq;
    };
    std::map<std::string, Edit> edits_;
    std::uint64_t person_seq_ = 0;
    unsigned account_ = 0;
    hui::ui::ToastStack toasts_;
    discord::PersonAudio playback(const discord::Snapshot &s, const std::string &id) const;
    void update_panel(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                      std::vector<discord::Request> &requests); // the open panel takes every press
    std::vector<PersonRow> person_rows(const discord::Snapshot &s, const std::string &id) const;
    // The open panel (audio, or a person), questions and notes: over the call screen.
    void draw_panels(const discord::Snapshot &s, DrawList &list, const discord::User *person, const hui::ui::HintLayout &layout) const;
    WatchStage stage_;
    bool need_pair_ = false;     // the note: Go Live is not paired yet
    bool need_replug_ = false;   // the question: the controller should be replugged first
    bool open_setup_ = false;
    bool audio_open_ = false, audio_list_ = false;
    bool relay_prompt_ = false, relay_input_ = false, relay_wait_ = false, relay_pending_ = false;
    bool relay_uncertain_ = false, relay_error_ = false;
    std::uint64_t relay_seen_ = 0, relay_reply_ = 0;
    float relay_notice_ = 0.0f, relay_wait_left_ = 0.0f;
    struct AudioFocus
    {
        int choice = -1;
        int vid = 0;
        int pid = 0;
        std::string bt_name;
    };
    int find_audio_focus(const std::vector<discord::AudioDeviceChoice> &devices) const;
    void set_audio_focus(const discord::AudioDeviceChoice &device);
    int audio_row_ = 0, audio_at_ = 0;
    AudioFocus audio_focus_;
};

// The incoming call over whatever is on screen: the caller, Cross to answer, Circle to decline.
void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, const discord::Call &call);

// The name of a room or DM call, for titles.
std::string room_title(const discord::Snapshot &snapshot, const std::string &channel_id);

} // namespace screens
