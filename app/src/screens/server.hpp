// ps5-discord - A server's own page: its banner, voice rooms and text channels, and beside them the latest messages.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/tween.hpp"
#include "screens/draw.hpp"

namespace screens
{

class Server
{
  public:
    explicit Server(const Ink &ink) : ink_(ink) {}

    void open(const std::string &guild_id);
    // Another screen is up. The rows change meanwhile: the next update brings what has the focus
    // into view at once, and Cross waits for that.
    void away()
    {
        fresh_ = true;
    }
    const std::string &guild() const
    {
        return guild_id_;
    }
    // Returns false when the screen asks to be left (Circle).
    bool update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;
    // The channel Cross picked during the last update, once.
    std::optional<std::string> take_open()
    {
        std::optional<std::string> out = std::move(open_);
        open_.reset();
        return out;
    }
    // The message that channel was picked by, empty when it was the channel itself.
    const std::string &message() const
    {
        return message_;
    }
    // The voice room Cross picked during the last update, once (the app joins it).
    std::optional<std::string> take_room()
    {
        std::optional<std::string> out = std::move(room_);
        room_.reset();
        return out;
    }

  private:
    enum Zone : int
    {
        kNow, // the card on the banner: friends in a voice room
        kRooms,
        kChannels,
        kPin,  // beside those: the newest unread mention
        kLive, // and the latest messages under it
        kZones,
    };
    struct Line // of the latest messages
    {
        const discord::Message *message = nullptr;
        const discord::Channel *channel = nullptr; // Cross opens it at the message
        bool mention = false;
    };
    // The page's rows, sorted, once a frame.
    struct View
    {
        const discord::Guild *guild = nullptr; // null: we are no longer on it
        const discord::Room *with = nullptr;   // the room with the most friends in it, not our own; Cross joins it
        std::vector<const discord::User *> people;      // those friends
        std::vector<const discord::Room *> rooms;       // with people in them first
        std::vector<const discord::Channel *> channels; // by latest activity: where people are talking comes first
        Line pin;           // no message: nothing unread names us
        int pins = 0;       // unread mentions, the pinned one included
        std::vector<Line> live; // the newest messages of all channels but the pinned one, newest first
        std::vector<float> tops; // where each of live starts, and where the last ends: one or two lines of text
        float pin_h = 0.0f;
        float live_y = 0.0f; // where the list starts, under the pinned mention

        int count(int zone) const;
        std::string id(int zone, int index) const;
    };
    View view(const discord::Snapshot &snapshot) const;
    int text_lines(const discord::Message &m) const; // in the column at the side: 1 or 2
    Rect item_rect(const View &v, int zone, int index) const; // on screen: its zone's scroll applied
    void draw_friends(DrawList &list, const View &v) const;
    void draw_line(const discord::Snapshot &snapshot, DrawList &list, const Line &line, const Rect &r, bool focused) const;
    void draw_side(const discord::Snapshot &snapshot, DrawList &list, const View &v) const;

    const Ink &ink_;
    std::string guild_id_;
    int zone_ = kChannels;
    std::array<int, kZones> index_{};
    std::array<std::string, kZones> focus_{}; // what index_ stands on: the rows change order under it
    std::array<hui::tween::Spring, kZones> scroll_{};
    int left_ = kChannels;  // where Left goes from the messages, and Right from the rooms and channels
    int side_ = kPin;
    float live_y_ = 0.0f;   // View::live_y last frame
    float place_ = 0.0f;    // where the focused message was, unscrolled: what comes in above moves nothing
    float hold_ = 0.0f;     // seconds Cross waits: a message just took the focus by itself
    bool fresh_ = true;     // just opened, or back: nothing glides yet
    std::optional<std::string> open_;
    std::string message_;
    std::optional<std::string> room_;
};

} // namespace screens
