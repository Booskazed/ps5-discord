// ps5-discord - The people of a call, each a tile: their stream or camera when watched, else their picture.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - all as equals in a grid (L1/R1 turn pages), or one large picture with the others beside it;
//   - who is in voice stands in seat order, then who still rings; both pictures of one person: two tiles;
//   - Cross: make a picture large, full screen, watch, or else the person's panel; Options: sound, volume, stop;
//   - L2 held: a look at the chosen picture;
//   - who talks gets a ring; which picture is the large one, and stays it, is in stage_order.hpp.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/input.hpp"
#include "discord/model.hpp"
#include "discord/request.hpp"
#include "screens/call_tiles.hpp"
#include "screens/draw.hpp"
#include "screens/stage_order.hpp"
#include "ui/feedback.hpp"
#include "ui/glyphs.hpp"
#include "ui/motion.hpp"

namespace screens
{

// A person in the room; a stranger shows as "Someone" until their name is known.
discord::User person_for(const discord::Snapshot &s, const std::string &id);

// Whose panel can be opened: somebody else, while we are connected to that call.
inline bool eligible(const discord::Snapshot &s, const std::string &channel, const std::string &id)
{
    return s.voice.state == discord::VoiceState::connected && !channel.empty() && s.voice.channel_id == channel &&
           !s.me.id.empty() && !id.empty() && id != s.me.id;
}

class WatchStage
{
  public:
    explicit WatchStage(const Ink &ink) : ink_(ink) {}

    enum class Result
    {
        idle,   // not ours: the call screen goes on
        used,
        person, // open the panel of person()
    };
    // What the user has set for a person's voice.
    using Playback = std::function<discord::PersonAudio(const std::string &)>;
    // Asks for a picture; with all places taken, first asks which one makes room.
    void watch(const discord::Snapshot &s, const std::string &user, bool camera, std::vector<discord::Request> &requests);
    Result update(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                  std::vector<discord::Request> &requests);
    const std::string &person() const { return person_; }
    bool enter(const discord::Snapshot &s, float x); // the focus comes up from below, at x; false: nobody to stop at
    // Every frame, whoever has the focus: takes in what came and went, and glides everything to its place.
    // The look with L2 lasts exactly as long as it is held. covered: a panel of the call screen lies over the tiles.
    void tick(const discord::Snapshot &s, const std::string &channel, const hui::InputFrame &input, bool covered, float dt);
    bool slipped() const { return slipped_; } // the press of this frame has lost what it was for
    // channel: the room on the screen from now on. The same call opened again: what was picked stays, and large.
    void reset(bool same_call = false, const std::string &channel = {});
    bool active() const { return active_ || !ask_at_.empty(); } // has the focus
    bool covers() const { return !full_.empty() || peek_; } // one picture fills the screen
    bool asks() const { return !menu_.empty() || !ask_at_.empty(); } // a panel with its own hints is open

    void draw(const discord::Snapshot &s, DrawList &list, const Playback &mine, bool focus) const;
    // What lies over everything: the full picture, the menu, the question.
    void draw_over(const discord::Snapshot &s, DrawList &list) const;
    // Our own viewers see this screen: from the first step of going live to its last a friend's camera is not on it.
    // ponytail: the last lock only; the core has to stop the picture itself, and wait for a frame without it.
    static bool hidden(const discord::Snapshot &s, const discord::WatchPicture &p)
    {
        return p.camera && !(s.voice.broadcast.empty() || s.voice.broadcast == "off" || s.voice.broadcast == "error");
    }
    // The only way to a picture for everything that draws one; 0: a text stands there instead.
    static std::uint32_t drawable(const discord::Snapshot &s, const discord::WatchPicture &p)
    {
        return p.state == discord::WatchPicture::State::playing && !hidden(s, p) ? p.texture : 0;
    }
    int hints(const discord::Snapshot &s, hui::ui::Hint *out) const; // up to 4

  private:
    friend struct WatchStageTestAccess;
    struct Item // a tile
    {
        std::string key, user; // key: the person, or user + "/camera" for their second picture
        const discord::VoiceSeat *seat = nullptr; // none: still ringing
        const discord::WatchPicture *picture = nullptr; // none: not watched
    };
    enum class Row
    {
        listen,
        volume,
        bigger,
        keep, // the big one stays, whoever talks
        rule, // which one is big by itself: for all of them
        stop,
        person, // their voice: volume and mute
    };
    std::vector<Item> items(const discord::Snapshot &s) const;
    int find(const std::vector<Item> &all, const std::string &key) const;
    int showing(const std::vector<Item> &all, const std::string &picture) const;
    std::vector<Row> rows(const discord::Snapshot &s, const Item &item) const;
    std::vector<int> sides(const std::vector<Item> &all) const;
    std::vector<hui::gfx::Rect> arranged(const std::vector<Item> &all) const; // w 0: not on the screen
    bool person_ok(const discord::Snapshot &s, const Item &item) const;
    bool choosable(const discord::Snapshot &s, const Item &item) const;
    int offered(const discord::Snapshot &s, const Item &item) const;
    int nearest(const discord::Snapshot &s, const std::vector<Item> &all, const std::vector<hui::gfx::Rect> &places, float x, float y) const;
    int turn(const discord::Snapshot &s, const std::vector<Item> &all, int at, int dx);
    void reveal(const discord::Snapshot &s, const std::vector<Item> &all);
    const discord::VoiceSeat *seat_of(const discord::Snapshot &s, const std::string &user) const;
    void panel_hints(DrawList &list, const hui::gfx::Rect &panel, const char *cross, const char *circle) const;
    void follow(const discord::Snapshot &s, bool hold, float dt);
    void settle(const discord::Snapshot &s, bool covered, float l2, float dt);
    std::string aim() const;
    void bigger(const Item &item, bool keeps, std::vector<discord::Request> &requests);
    void picture(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r, float radius, bool whole) const;
    void chip(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r) const;
    void tile(DrawList &list, const discord::Snapshot &s, const Item &item, const Rect &r, bool large, const Playback &mine) const;

    const Ink &ink_;
    // at_: the tile with the focus. big_, full_, menu_, want_, ask_at_ name a picture; want_ was asked for and takes the
    // focus when it comes; ask_at_: the question is open, and this one makes room. shows_, large_, over_: what the tile
    // at_ offered when last seen, whether it was the large one, and whether its picture had ended.
    std::string channel_, at_, shows_, big_, full_, menu_, ask_user_, ask_at_, want_, person_;
    bool active_ = false, one_ = false, peek_ = false, live_ = false, ask_camera_ = false, slipped_ = false;
    bool large_ = false, over_ = false;
    std::size_t page_ = 0, side_first_ = 0;
    Row menu_action_ = Row::listen; // what menu_row_ stands on
    int menu_row_ = 0;
    StageOrder order_;
    std::map<std::string, hui::ui::SpringRect> places_;
    std::map<std::string, float> glow_; // the ring of who talks, 0..1, by person
};

} // namespace screens
