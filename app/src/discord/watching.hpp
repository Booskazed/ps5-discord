// ps5-discord - Which pictures of others are on the call screen: the core says what it opened, the players what they show.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "core/i18n.hpp"
#include "discord/model.hpp"
#include "discord/request.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace discord
{

// What one player has: main fills it, [0] the stream's, [1] the camera's.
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

    // Its player is to run.
    bool wanted(bool camera) const
    {
        return slots_[camera].on && slots_[camera].picture.state != WatchPicture::State::ended;
    }
    // The user closed it: gone at once, without a word.
    void closed(bool camera)
    {
        Slot &slot = slots_[camera];
        if (slot.on)
            gone_[camera] = {slot.picture.user_id, kAsksAgain};
        slot.on = false;
    }
    // The user asked for this person again: they may come back at once. Another one's old picture still may not.
    void opened(bool camera, const std::string &user)
    {
        if (gone_[camera].user == user)
            gone_[camera] = {};
        if (slots_[camera].on && slots_[camera].picture.state == WatchPicture::State::ended)
            slots_[camera] = {}; // the reason why it ended has been read
    }
    // Once a frame, after the snapshot was taken over: fills Snapshot::watching. A picture that cannot be shown is closed
    // in the core too.
    void step(Snapshot &s, const WatchFeed (&feeds)[2], float dt, std::vector<Request> &requests)
    {
        using State = WatchPicture::State;
        s.watch_limit = s.voice.cameras ? 2 : 1;
        s.watch_each = 1;
        for (const bool camera : {false, true})
        {
            Slot &slot = slots_[camera];
            const Voice::Watch &core = camera ? s.voice.watch_camera : s.voice.watch;
            const WatchFeed &feed = feeds[camera];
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
            Gone &gone = gone_[camera];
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
        s.watching.clear();
        for (const Slot &slot : slots_)
            if (slot.on)
                s.watching.push_back(slot.picture);
        if (s.watching.size() == 2 && slots_[1].order < slots_[0].order)
            std::swap(s.watching[0], s.watching[1]);
    }

  private:
    struct Slot
    {
        bool on = false, own = false, failed = false; // failed: this console cannot show it
        unsigned order = 0;              // the one opened first comes first
        float left = 0.0f;
        WatchPicture picture;
    } slots_[2];
    struct Gone
    {
        std::string user;
        float left = 0.0f;
    } gone_[2];
    unsigned order_ = 0;

    static void over(Slot &slot, const std::string &why)
    {
        slot.picture.state = WatchPicture::State::ended;
        slot.picture.error = why;
        slot.left = why.empty() ? kStays : kReasonStays;
    }
};

} // namespace discord
