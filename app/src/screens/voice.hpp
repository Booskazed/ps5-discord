// ps5-discord - The voice room (a server room or a DM call) and the incoming call.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

#include "core/tween.hpp"
#include "discord/request.hpp"
#include "screens/draw.hpp"

namespace screens
{

// A voice room: who is in it, how the connection is, and the controls: Mute, Deafen,
// Go Live and Leave.
class VoiceRoom
{
  public:
    explicit VoiceRoom(const Ink &ink) : ink_(ink) {}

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
    // The user asked to open Settings (to pair Go Live); reading clears it.
    bool take_settings()
    {
        const bool v = open_settings_;
        open_settings_ = false;
        return v;
    }

  private:
    // A face's tile: it slides to its place when someone joins or leaves, and pops in
    // when it is new.
    struct Tile
    {
        hui::tween::Bounce x, y, pop;
    };

    // Advances the tiles, the dock's springs and the label (every update, dialogs too).
    void animate(const discord::Snapshot &snapshot, float dt);

    const Ink &ink_;
    std::string channel_;
    int focus_ = 0; // index into the controls: Mute, Deafen, Go Live, Leave
    bool need_pair_ = false;     // the note: Go Live is not paired yet
    bool need_replug_ = false;   // the question: the controller should be replugged first
    bool open_settings_ = false;
    float time_ = 0.0f;  // talking ripples and the mic bars
    float enter_ = 1.0f; // seconds since the screen opened (it settles from a little larger)
    std::array<hui::tween::Bounce, 4> zoom_{}; // the controls grow when focused
    hui::tween::Bounce ring_x_, ring_y_, ring_w_, ring_h_; // the ring glides between controls and faces
    float ring_r_ = 0.0f;
    // The people: Up from the dock moves onto the faces; Cross on someone opens their menu (mute
    // for me, volume), drawn over the room.
    bool stage_ = false;
    int person_ = 0;           // the focused face, in the stage's order
    std::string sheet_;        // whose menu is open, "" when none
    std::string sheet_name_;
    int sheet_row_ = 0;        // 0 Mute for me, 1 Volume
    int sheet_volume_ = 100;   // what the menu shows and sends (the core's answer comes later)
    bool sheet_muted_ = false;
    float sheet_t_ = 1.0f;     // since it opened: it pops in
    std::string label_;                        // the focused control's name under the dock
    float label_t_ = 1.0f;                     // since it changed: it pops up
    std::map<std::string, Tile> tiles_;
    bool placed_ = false;
};

// The incoming call over whatever is on screen: the caller, Cross to answer, Circle to decline.
void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, const discord::Call &call);

// The name of a room or DM call, for titles.
std::string room_title(const discord::Snapshot &snapshot, const std::string &channel_id);

} // namespace screens
