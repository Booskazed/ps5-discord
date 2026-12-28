// ps5-discord - Which picture of a call is the big one, and in which order the small ones stand.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// One list; its first is the big one. Who takes the big place goes to the front, and the one before stands
// first among the small ones: so the list is also "who talked last". The rules, strongest first:
//   - picked by hand: stays until it ends or the user lets go of it;
//   - streams first (as set): the stream that is big stays; talk never swaps one stream for another;
//   - who talks: a real turn, not a "yes" or a laugh, and only when the one who is big has gone quiet.
//     Two at once: the one who is big stays; else the one who began first. Nobody: who talked last;
//   - calm: nothing moves right after a change or a press, nor under a menu or a full picture.
#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace screens
{

enum class BigPicture // Prefs::call_big_picture
{
    streams,
    talking,
    by_hand,
};

// All the numbers, in seconds.
struct StagePace
{
    float turn = 1.5f;        // talked this long in all: it is a turn
    float breath = 0.7f;      // a pause this short still belongs to it
    float quiet = 1.2f;       // the big one has been silent this long: the place is free
    float stay = 4.0f;        // so long nobody new comes after a change
    float hands = 4.0f;       // ... and after a press
    float small_quiet = 10.0f; // beside a stream: a small one goes up past those silent this long
};

class StageOrder
{
  public:
    struct Picture
    {
        std::string key, user;
        bool camera = false, heard = false, speaking = false, ended = false;
    };

    // Every frame. hold: only what ended goes, nothing else moves.
    void step(const std::vector<Picture> &all, BigPicture rule, bool hold, float dt)
    {
        const auto shown = [&](const std::string &key) { return std::any_of(all.begin(), all.end(), [&](const Picture &p) { return p.key == key; }); };
        const std::string before = big();
        clock_ += dt;
        std::erase_if(order_, [&](const std::string &key) { return !shown(key); });
        for (const Picture &p : all)
            if (std::find(order_.begin(), order_.end(), p.key) == order_.end())
            {
                order_.push_back(p.key);
                at_once_ = at_once_ || (!p.camera && rule == BigPicture::streams); // the user has just asked for it
            }
        if (!shown(picked_))
            picked_.clear();
        listen(all, dt);
        changed_ += dt;
        touched_ += dt;
        if (rule != rule_)
        {
            rule_ = rule; // what was picked stays picked
            at_once_ = true;
        }
        if (order_.empty() || !picked_.empty())
            return;
        const auto of = [&](const std::string &key) -> const Picture & {
            return *std::find_if(all.begin(), all.end(), [&](const Picture &p) { return p.key == key; });
        };
        const bool lost = big() != before; // it ended: somebody has to stand there now
        if (hold && !lost)
            return;
        const bool now = lost || at_once_, calm = changed_ < pace.stay || touched_ < pace.hands;
        at_once_ = false;
        if (rule == BigPicture::by_hand)
            return;
        const Picture &front = of(big());
        if (front.ended) // says so for a moment, then goes
            return;
        const auto live_stream = [&](const Picture &p) { return !p.camera && !p.ended; };
        if (rule == BigPicture::streams && std::any_of(all.begin(), all.end(), live_stream))
        {
            if (!live_stream(front))
            {
                if (!now && calm)
                    return;
                const Picture *best = nullptr;
                for (const std::string &key : order_)
                    if (const Picture &p = of(key); live_stream(p) && (!best || (p.heard && !best->heard)))
                        best = &p;
                to_front(best->key);
            }
            else if (!calm)
                climb(all, front);
            return;
        }
        if (!lost && (talk_[front.user].silent < pace.quiet || (calm && !now)))
            return;
        // Who talks now and began first; else who talked last. Of one person the camera.
        const Picture *best = nullptr;
        const auto before_it = [&](const Picture &a, const Picture &b) {
            if (a.user == b.user)
                return a.camera && !b.camera;
            const float x = in_turn(a.user) ? talk_[a.user].spoken : 0.0f, y = in_turn(b.user) ? talk_[b.user].spoken : 0.0f;
            return x != y ? x > y : talk_[a.user].last > talk_[b.user].last;
        };
        for (const std::string &key : order_)
            if (const Picture &p = of(key); !p.ended && talk_[p.user].last > 0.0 && (!best || before_it(p, *best)))
                best = &p;
        if (!best || best->user == front.user)
            return;
        to_front(best->key);
        std::stable_sort(order_.begin() + 1, order_.end(), [&](const std::string &a, const std::string &b) { return talk_[of(a).user].last > talk_[of(b).user].last; });
    }

    void touched() { touched_ = 0.0f; }
    void at_once() { at_once_ = true; } // the big place is seen again: right from the first moment
    // stays: until it ends or let_go(). Without it only "now this one", where nothing changes by itself.
    void pick(const std::string &key, bool stays = true)
    {
        picked_ = stays ? key : std::string();
        at_once_ = false;
        to_front(key);
    }
    void let_go()
    {
        picked_.clear();
        at_once_ = false;
        touched();
    }
    const std::string &picked() const { return picked_; }
    // Its place; new ones, not taken in yet, come last.
    std::size_t place(const std::string &key) const { return static_cast<std::size_t>(std::find(order_.begin(), order_.end(), key) - order_.begin()); }
    std::string big() const { return order_.empty() ? std::string() : order_.front(); }
    void reset() { *this = {}; }

    StagePace pace;

  private:
    struct Talk
    {
        float spoken = 0.0f, silent = 1e6f; // in this turn; since the last sound
        double last = 0.0;                  // when the last real turn was; 0: never
    };

    void listen(const std::vector<Picture> &all, float dt)
    {
        std::erase_if(talk_, [&](const auto &t) { return std::none_of(all.begin(), all.end(), [&](const Picture &p) { return p.user == t.first; }); });
        std::map<std::string, bool> speaks; // a person may have two pictures
        for (const Picture &p : all)
            speaks[p.user] = p.speaking;
        for (const auto &[user, on] : speaks)
        {
            Talk &t = talk_[user];
            t.silent = on ? 0.0f : t.silent + dt;
            if (on)
                t.spoken += dt;
            else if (t.silent > pace.breath)
                t.spoken = 0.0f;
            if (on && t.spoken >= pace.turn)
                t.last = clock_;
        }
    }
    bool in_turn(const std::string &user) { return talk_[user].spoken >= pace.turn; }
    void to_front(const std::string &key)
    {
        const auto at = std::find(order_.begin(), order_.end(), key);
        if (at == order_.end())
            order_.insert(order_.begin(), key);
        else
            std::rotate(order_.begin(), at, at + 1);
        changed_ = 0.0f;
    }
    // The small ones beside a stream: a turn goes up past those who have long been silent. Two who talk with each other never swap.
    void climb(const std::vector<Picture> &all, const Picture &front)
    {
        for (std::size_t i = 2; i < order_.size(); ++i)
        {
            const Picture &p = *std::find_if(all.begin(), all.end(), [&](const Picture &q) { return q.key == order_[i]; });
            if (p.ended || p.user == front.user || !in_turn(p.user))
                continue;
            std::size_t to = i;
            while (to > 1)
            {
                const Picture &above = *std::find_if(all.begin(), all.end(), [&](const Picture &q) { return q.key == order_[to - 1]; });
                if (above.user == p.user || talk_[above.user].silent < pace.small_quiet)
                    break;
                --to;
            }
            if (to == i)
                continue;
            std::rotate(order_.begin() + static_cast<std::ptrdiff_t>(to), order_.begin() + static_cast<std::ptrdiff_t>(i),
                        order_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            changed_ = 0.0f;
            return; // one at a time
        }
    }

    std::vector<std::string> order_;
    std::map<std::string, Talk> talk_;
    std::string picked_;
    BigPicture rule_ = BigPicture::streams;
    double clock_ = 0.0;
    float changed_ = 1e6f, touched_ = 1e6f;
    bool at_once_ = false;
};

} // namespace screens
