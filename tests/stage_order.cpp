// SPDX-License-Identifier: AGPL-3.0-or-later
// Who gets the big place in a call: played through second by second.
#include "../app/src/screens/stage_order.hpp"

#include <cassert>
#include <cstdio>
#include <random>
#include <set>

using screens::BigPicture;
using screens::StageOrder;

namespace
{
struct Call
{
    StageOrder order;
    std::vector<StageOrder::Picture> all;
    BigPicture rule = BigPicture::streams;
    bool hold = false;
    int changes = 0; // of the big place
    void open(const char *user, bool camera) { all.push_back({std::string(user) + (camera ? "/c" : "/s"), user, camera}); }
    void close(const std::string &key) { std::erase_if(all, [&](const auto &p) { return p.key == key; }); }
    // These people talk (one letter each), the others are silent.
    void run(float seconds, const std::string &talk = "")
    {
        for (auto &p : all) p.speaking = talk.find(p.user) != std::string::npos;
        for (int i = 0, n = static_cast<int>(seconds * 60.0f + 0.5f); i < n; ++i)
        {
            const std::string before = order.big();
            order.step(all, rule, hold, 1.0f / 60.0f);
            changes += !before.empty() && before != order.big();
        }
    }
    std::string list() const
    {
        std::vector<std::string> keys;
        for (const auto &p : all) keys.push_back(p.key);
        std::stable_sort(keys.begin(), keys.end(), [&](const auto &a, const auto &b) { return order.place(a) < order.place(b); });
        std::string out;
        for (const auto &k : keys) out += (out.empty() ? "" : " ") + k;
        return out;
    }
};
Call cameras()
{
    Call c;
    for (const char *who : {"a", "b", "c", "d"}) c.open(who, true);
    c.run(5.0f);
    assert(c.list() == "a/c b/c c/c d/c");
    return c;
}
} // namespace

int main()
{
    { // Cameras only: who talks, then who talked last, then the one before.
        Call c = cameras();
        c.run(3.0f, "c"), c.run(5.0f);
        assert(c.list() == "c/c a/c b/c d/c");
        c.run(3.0f, "b"), c.run(5.0f), c.run(3.0f, "d");
        assert(c.list() == "d/c b/c c/c a/c" && c.changes == 3);
    }
    { // A "yes" and a laugh of everybody change nothing; words with short pauses are one turn.
        Call c = cameras();
        c.run(3.0f, "a");
        for (int i = 0; i < 20; ++i) c.run(0.8f, "b"), c.run(1.0f);
        c.run(1.4f, "abcd"), c.run(3.0f);
        assert(c.changes == 0 && c.order.big() == "a/c");
        c.run(0.6f, "b"), c.run(0.4f), c.run(0.6f, "b"), c.run(0.4f), c.run(0.6f, "b");
        assert(c.order.big() == "b/c");
    }
    { // Two at once: the big one stays as long as it talks. Then the other.
        Call c = cameras();
        c.run(3.0f, "b");
        assert(c.order.big() == "b/c");
        c.run(20.0f, "bc");
        assert(c.order.big() == "b/c" && c.changes == 1);
        c.run(1.0f, "c");
        assert(c.order.big() == "b/c"); // only a breath
        c.run(0.5f, "c");
        assert(c.order.big() == "c/c");
        // Nobody big talks, two begin: the one who began first.
        c.run(6.0f), c.run(0.3f, "d"), c.run(2.0f, "ad");
        assert(c.order.big() == "d/c");
    }
    { // Quick talk to and fro: never more often than the stay allows.
        Call c = cameras();
        for (int i = 0; i < 15; ++i) c.run(2.0f, "a"), c.run(2.0f, "b");
        assert(c.changes <= 60 / 4 + 1 && c.changes >= 5);
    }
    { // A press keeps everything where it is for a while.
        Call c = cameras();
        c.order.touched(), c.run(3.5f, "b");
        assert(c.changes == 0);
        c.run(1.0f, "b");
        assert(c.order.big() == "b/c");
        // Under a menu or a full picture too; after it, on.
        c.run(5.0f), c.hold = true, c.run(20.0f, "c");
        assert(c.order.big() == "b/c");
        c.hold = false, c.run(0.1f, "c");
        assert(c.order.big() == "c/c");
    }
    { // Picked by hand: stays, whoever talks; let go of: the rule again. It ends: who talked last.
        Call c = cameras();
        c.order.pick("d/c"), c.run(30.0f, "a");
        assert(c.order.big() == "d/c" && c.order.picked() == "d/c");
        c.order.let_go(), c.run(5.0f, "a");
        assert(c.order.big() == "a/c" && c.order.picked().empty());
        c.order.pick("b/c"), c.run(1.0f), c.close("b/c"), c.run(0.1f);
        assert(c.list() == "a/c d/c c/c" && c.order.picked().empty());
    }
    { // Streams first: a stream comes to the big place at once and stays, whoever talks.
        Call c = cameras();
        c.close("d/c"), c.open("s", false), c.run(0.1f);
        assert(c.order.big() == "s/s");
        c.close("c/c"), c.open("t", false), c.run(30.0f, "t"), c.run(30.0f, "b");
        assert(c.order.big() == "s/s" && c.changes == 1);
        // It ends: it says so, then the other stream; without one, who is talking.
        for (auto &p : c.all) p.ended = p.key == "s/s";
        c.run(3.0f, "b");
        assert(c.order.big() == "s/s");
        c.close("s/s"), c.run(0.1f, "b");
        assert(c.order.big() == "t/s");
        c.close("t/s"), c.run(0.1f, "b");
        assert(c.order.big() == "b/c");
    }
    { // The small ones beside a stream: up past those long silent; two who talk with each other never swap.
        Call c;
        c.open("s", false), c.open("a", true), c.open("b", true), c.open("c", true);
        c.run(15.0f, "a"), c.run(3.0f, "c");
        assert(c.list() == "s/s a/c c/c b/c");
        c.run(12.0f), c.run(3.0f, "b");
        assert(c.list() == "s/s b/c a/c c/c");
        const std::string is = c.list();
        for (int i = 0; i < 20; ++i) c.run(3.0f, "a"), c.run(3.0f, "b");
        assert(c.list() == is);
    }
    { // The heard stream first. A person with both: the camera for "Who is talking", and it does not swap with their stream.
        Call c;
        c.open("a", true), c.open("s", false), c.open("t", false), c.all[2].heard = true, c.run(0.1f);
        assert(c.order.big() == "t/s");
        c.open("s", true), c.rule = BigPicture::talking, c.run(5.0f, "s");
        assert(c.order.big() == "s/c");
        c.order.pick("s/s"), c.order.let_go(), c.run(10.0f, "s");
        assert(c.order.big() == "s/s");
        // By hand: nothing by itself, until it ends.
        c.rule = BigPicture::by_hand, c.run(30.0f, "a");
        assert(c.order.big() == "s/s");
        c.close("s/s"), c.run(0.1f, "a");
        assert(c.order.big() == "s/c");
        // Another rule: at once. What was picked stays, whatever the rule.
        c.rule = BigPicture::talking, c.run(0.1f, "a");
        assert(c.order.big() == "a/c");
        c.order.pick("t/s"), c.rule = BigPicture::by_hand, c.run(1.0f, "a"), c.rule = BigPicture::talking, c.run(9.0f, "a");
        assert(c.order.big() == "t/s" && c.order.picked() == "t/s");
    }
    { // The big place seen again: right without a wait.
        Call c = cameras();
        c.hold = true, c.run(10.0f, "b"), c.order.touched(), c.order.at_once(), c.hold = false, c.run(0.1f, "b");
        assert(c.order.big() == "b/c");
    }
    { // Somebody had a turn while nothing could move: seen afterwards. But never over somebody who talks.
        Call c = cameras();
        c.order.touched(), c.run(2.0f, "b"), c.run(1.5f);
        assert(c.order.big() == "a/c");
        c.run(1.0f);
        assert(c.order.big() == "b/c");
        c.run(6.0f), c.hold = true, c.run(9.0f, "cb"), c.run(2.0f, "b"), c.order.at_once(), c.hold = false, c.run(0.5f, "b");
        assert(c.order.big() == "b/c");
        // A small one who talked last stands first among them after the next change.
        c.run(6.0f, "bd"), c.run(6.0f, "b"), c.run(8.0f, "a");
        assert(c.list() == "a/c b/c d/c c/c");
    }
    { // Let go of beside a stream: not in the same moment.
        Call c;
        c.open("a", true), c.open("s", false), c.run(5.0f), c.order.pick("a/c"), c.run(9.0f), c.order.let_go(), c.run(3.0f);
        assert(c.order.big() == "a/c");
        c.run(1.5f);
        assert(c.order.big() == "s/s");
    }
    { // A stream came while a camera was picked: letting go waits all the same.
        Call c;
        c.open("a", true), c.run(5.0f), c.order.pick("a/c"), c.open("s", false), c.run(9.0f), c.order.let_go(), c.run(3.0f);
        assert(c.order.big() == "a/c");
        c.run(1.5f);
        assert(c.order.big() == "s/s");
    }
    // A long walk: every picture stands exactly once, nothing changes under a hold or beside what was picked.
    std::mt19937 dice(7);
    Call c;
    std::string talk;
    int moved = 0;
    for (int i = 0; i < 200000; ++i)
    {
        const char *who[] = {"a", "b", "c", "d", "e"};
        switch (dice() % 60)
        {
        case 0:
            if (const char *u = who[dice() % 5]; c.all.size() < 4)
                if (const bool cam = dice() % 2; std::none_of(c.all.begin(), c.all.end(), [&](const auto &p) { return p.user == u && p.camera == cam; }))
                    c.open(u, cam);
            break;
        case 1: if (!c.all.empty()) c.close(std::string(c.all[dice() % c.all.size()].key)); break;
        case 2: c.hold = !c.hold; break;
        case 3: if (!c.all.empty() && dice() % 8 == 0) c.order.pick(c.all[dice() % c.all.size()].key); break;
        case 4: c.order.let_go(); break;
        case 5: if (dice() % 10 == 0) c.rule = static_cast<BigPicture>(dice() % 3); break;
        case 6: if (!c.all.empty()) c.all[dice() % c.all.size()].ended = dice() % 5 == 0; break;
        case 7: c.order.touched(); break;
        case 8: case 9: case 10: talk = dice() % 3 ? std::string(who[dice() % 5]) : ""; break;
        default: break;
        }
        const std::string big = c.order.big(), picked = c.order.picked();
        const auto here = [&](const std::string &key) { return std::any_of(c.all.begin(), c.all.end(), [&](const auto &p) { return p.key == key; }); };
        const bool stays = here(big);
        c.run(0.1f + static_cast<float>(dice() % 10) * 0.1f, talk);
        std::set<std::size_t> places;
        for (const auto &p : c.all) places.insert(c.order.place(p.key)), assert(c.order.place(p.key) < c.all.size());
        assert(places.size() == c.all.size() && (c.all.empty() == c.order.big().empty()));
        assert(!stays || c.order.big() == big || !c.hold);
        assert(picked.empty() || !here(picked) || c.order.picked().empty() || c.order.big() == picked);
        moved += stays && c.order.big() != big;
    }
    assert(moved > 150);
    std::printf("stage order: ok (%d changes in the walk)\n", moved);
}
