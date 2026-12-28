// ps5-discord - Which pictures of others are on the call screen: the core says what it opened, the players what they show.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "core/i18n.hpp"
#include "discord/model.hpp"
#include "discord/request.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace discord
{

// What one player has: main fills it, [0] the stream's, then the cameras' in the core's order (Voice::watch_cameras).
struct WatchFeed
{
    std::uint32_t texture = 0; // 0: no picture now
    float aspect = 16.0f / 9.0f;
    const char *problem = nullptr; // an English sentence for T(): the console cannot show this one
};

class Watching
{
  public:
    static constexpr float kStays = 3.0f, kAsksAgain = 3.0f, kReasonStays = 10.0f; // seconds a picture that is over keeps its place

    static constexpr int kPlayers = 3; // the stream's and two cameras'

    // Player `at` is to run.
    bool wanted(int at) const
    {
        return slots_[at].on && slots_[at].picture.state != WatchPicture::State::ended;
    }
    // The user closed it: gone at once, without a word. No person: whoever it is.
    void closed(bool camera, const std::string &user)
    {
        for (int i = camera ? 1 : 0; i < (camera ? kPlayers : 1); ++i)
        {
            Slot &slot = slots_[i];
            if (!slot.on || (!user.empty() && slot.picture.user_id != user))
                continue;
            gone_[i] = {slot.picture.user_id, kAsksAgain};
            slot.on = false;
        }
    }
    // The user asked for this person again: they may come back at once. Another one's old picture still may not.
    void opened(bool camera, const std::string &user)
    {
        for (int i = camera ? 1 : 0; i < (camera ? kPlayers : 1); ++i)
        {
            if (gone_[i].user == user)
                gone_[i] = {};
            Slot &slot = slots_[i];
            // The reason why it ended has been read. A camera's stays beside another person's.
            if (slot.on && slot.picture.state == WatchPicture::State::ended && (!camera || slot.picture.user_id == user))
                slot = {};
        }
    }
    // Once a frame, after the snapshot was taken over: fills Snapshot::watching. A picture that cannot be shown is closed
    // in the core too.
    void step(Snapshot &s, const WatchFeed (&feeds)[kPlayers], float dt, std::vector<Request> &requests)
    {
        using State = WatchPicture::State;
        s.watch_limit = s.voice.cameras ? kPlayers : 1;
        s.watch_each[0] = 1;
        s.watch_each[1] = kPlayers - 1;
        for (int i = 0; i < kPlayers; ++i)
        {
            const bool camera = i > 0;
            Slot &slot = slots_[i];
            const Voice::Watch &core = camera ? s.voice.watch_cameras[i - 1] : s.voice.watch;
            const WatchFeed &feed = feeds[i];
            const auto close = [&] {
                Request r;
                r.kind = Request::Kind::watch_close;
                r.content = camera ? "camera" : "stream";
                r.user_id = core.user;
                r.account = s.account;
                requests.push_back(r);
            };
            // Until the core has heard of a close it still says "live": that must not bring the picture back. If the
            // close got lost, it is asked again.
            Gone &gone = gone_[i];
            const bool runs = core.state == "starting" || core.state == "live";
            if (!runs || core.user != gone.user)
                gone = {};
            else if ((gone.left -= dt) <= 0.0f)
            {
                gone.left = kAsksAgain;
                close();
            }
            if (s.voice.state != VoiceState::connected) // also while the call reconnects: nothing comes back by itself
            {
                if (runs && gone.user.empty()) // also one that was opened and never seen here
                {
                    gone = {core.user, kAsksAgain};
                    close();
                }
                slot = {};
            }
            else if (runs && gone.user.empty())
            {
                // After a problem the core still says "live" until it has heard the close: the reason stays.
                if (!slot.on || slot.picture.user_id != core.user || (slot.picture.state == State::ended && !slot.failed))
                {
                    slot = {};
                    slot.on = true;
                    slot.order = ++order_;
                    slot.picture.user_id = core.user;
                    slot.picture.camera = camera;
                }
                if (feed.problem && !slot.failed)
                {
                    slot.failed = true;
                    over(slot, hui::i18n::tr(feed.problem));
                    gone = {core.user, kAsksAgain};
                    close();
                }
                slot.own = slot.own || !feed.texture; // what the player still holds may be another person's
                if (!slot.failed)
                    slot.picture.state = slot.own && feed.texture ? State::playing : State::opening;
            }
            else if (slot.on && slot.picture.state != State::ended)
                over(slot, core.state == "error" ? core.error : std::string());
            if (slot.picture.state == State::ended && (slot.left -= dt) <= 0.0f)
                slot.on = false;
            slot.picture.texture = slot.picture.state == State::playing ? feed.texture : 0;
            slot.picture.aspect = feed.aspect;
            slot.picture.heard = !camera; // the core plays the one stream there is
            slot.picture.volume = s.prefs.stream_volume;
        }
        std::array<const Slot *, kPlayers> first{&slots_[0], &slots_[1], &slots_[2]};
        std::sort(first.begin(), first.end(), [](const Slot *a, const Slot *b) { return a->order < b->order; });
        s.watching.clear();
        for (const Slot *slot : first)
            if (slot->on)
                s.watching.push_back(slot->picture);
    }

  private:
    struct Slot
    {
        bool on = false, own = false, failed = false; // failed: this console cannot show it
        unsigned order = 0;              // the one opened first comes first
        float left = 0.0f;
        WatchPicture picture;
    } slots_[kPlayers];
    struct Gone
    {
        std::string user;
        float left = 0.0f;
    } gone_[kPlayers];
    unsigned order_ = 0;

    static void over(Slot &slot, const std::string &why)
    {
        slot.picture.state = WatchPicture::State::ended;
        slot.picture.error = why;
        slot.left = why.empty() ? kStays : kReasonStays;
    }
};

} // namespace discord
