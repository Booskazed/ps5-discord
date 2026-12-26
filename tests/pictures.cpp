// SPDX-License-Identifier: AGPL-3.0-or-later
// Stock pictures: never the same twice in one view, and the same again after a restart.
#include "discord/pictures.hpp"

#include <cstdio>
#include <set>

int main()
{
    int bad = 0;
    const auto check = [&](bool ok, const char *what) { ok ? 0 : (std::printf("%s\n", what), ++bad); };
    // The pieces of a canvas: none leaves it, no two overlap, and a banner covers exactly those in_band says.
    using discord::kSceneArt;
    const auto overlap = [](const discord::Piece &a, const discord::Piece &b) {
        return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
    };
    for (int a = 0; a < kSceneArt; ++a)
    {
        for (const discord::Piece &p : {discord::piece_of(a), discord::band_of(a)})
            check(p.x >= 0.0f && p.y >= 0.0f && p.x + p.w <= 1.0f && p.y + p.h <= 1.0f, "a piece outside the canvas");
        check(discord::in_band(a, a), "a banner without the server's own piece");
        for (int b = 0; b < kSceneArt; ++b)
        {
            check(a == b || !overlap(discord::piece_of(a), discord::piece_of(b)), "two pieces overlap");
            check(discord::in_band(b, a) == overlap(discord::piece_of(b), discord::band_of(a)), "in_band is wrong");
        }
    }
    // Servers with ids as Discord makes them, some with many rooms.
    constexpr int kRooms = kSceneArt / 2; // beside the banner
    // icons: every so many servers have an icon of their own, 0: none has.
    const auto account = [](int servers, int rooms, const char *me = "1", int icons = 0) {
        discord::Snapshot s;
        s.me.id = me;
        for (int i = 0; i < servers; ++i)
        {
            discord::Guild g;
            g.id = std::to_string(100000000000000000ull + 7919ull * 4194304ull * static_cast<unsigned>(i * i + 1));
            g.icon_url = icons && i % icons == 0 ? "icon" : "";
            for (int k = 0; k < rooms; ++k)
            {
                discord::Room r;
                r.id = g.id + std::to_string(k), r.guild_id = g.id;
                r.member_count = (i + k) % 5;
                g.rooms.push_back(r);
                if (k == 0 && i < kSceneArt)
                    s.live_rooms.push_back(r);
            }
            s.guilds.push_back(g);
        }
        discord::share_pictures(s);
        return s;
    };
    for (const auto &[servers, icons] : {std::pair{0, 0}, {1, 0}, {7, 0}, {100, 0}, {200, 0}, {200, 1}, {200, 2}, {200, 5}})
    {
        discord::Snapshot s = account(servers, kRooms, "1", icons);
        for (std::size_t i = 0; i < s.guilds.size(); ++i)
        {
            const int art = s.guilds[i].art;
            check(art >= 0 && art < kSceneArt, "no such picture");
            // Twelve cards: while the list scrolls, parts of four rows of three are on the screen.
            for (std::size_t k = i + 1; k < s.guilds.size() && k < i + 12; ++k)
            {
                check(s.guilds[k].art != art, "a server's picture twice on the screen");
                check(!s.guilds[k].icon_url.empty() || !s.guilds[i].icon_url.empty() ||
                          s.guilds[k].art % discord::kAvatarArt != art % discord::kAvatarArt,
                      "a server's small picture twice on the screen");
            }
            std::set<int> page;
            for (const discord::Room &r : s.guilds[i].rooms)
            {
                check(page.insert(r.art).second, "a room's picture twice on a server's page");
                check(!discord::in_band(r.art, art), "a room with a part of the banner");
            }
        }
        std::set<int> row;
        for (const discord::Room &r : s.live_rooms)
            check(row.insert(r.art).second, "a room's picture twice on Home");

        // Again, with the live rooms in another order: nothing changes.
        discord::Snapshot again = account(servers, kRooms, "1", icons);
        std::reverse(again.live_rooms.begin(), again.live_rooms.end());
        discord::share_pictures(again);
        std::reverse(again.live_rooms.begin(), again.live_rooms.end());
        for (std::size_t i = 0; i < s.guilds.size(); ++i)
            check(again.guilds[i].art == s.guilds[i].art, "a server's picture changed");
        for (std::size_t i = 0; i < s.live_rooms.size(); ++i)
            check(again.live_rooms[i].art == s.live_rooms[i].art, "a live room's picture changed");
    }
    // More rooms than pictures: repeats, but never side by side.
    const discord::Snapshot crowded = account(1, 60);
    for (std::size_t i = 1; i < crowded.guilds[0].rooms.size(); ++i)
        check(crowded.guilds[0].rooms[i].art != crowded.guilds[0].rooms[i - 1].art, "rooms side by side with one picture");
    // Someone else's servers wear other pictures.
    const discord::Snapshot one = account(100, 0), two = account(100, 0, "2");
    int same = 0;
    for (std::size_t i = 0; i < one.guilds.size(); ++i)
        same += one.guilds[i].art == two.guilds[i].art;
    check(same < 30, "two people have the same pictures");
    std::printf("pictures: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
