// ps5-discord - Which stock picture a server or room gets when Discord has none for it.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "discord/model.hpp"

namespace discord
{

inline constexpr int kAvatarArt = 12; // the default theme's pictures for people: assets/art/avatar-00.jpg ...
// The default theme has this many paintings. Any other theme has one large canvas that is cut into
// as many pieces: four rows of four, numbered like text is read.
inline constexpr int kSceneArt = 16;
inline constexpr int kCanvasSide = 4;

// Part of a canvas, 0..1.
struct Piece
{
    float x, y, w, h;
};
inline Piece piece_of(ArtIndex art)
{
    constexpr float side = 1.0f / kCanvasSide;
    const auto i = static_cast<unsigned>(art) % kSceneArt;
    return {static_cast<float>(i % kCanvasSide) * side, static_cast<float>(i / kCanvasSide) * side, side, side};
}
// A server's banner is two whole rows of the canvas, with the server's own piece in them.
inline int band_row(ArtIndex art) { return std::min(art / kCanvasSide, kCanvasSide - 2); }
inline Piece band_of(ArtIndex art) { return {0.0f, static_cast<float>(band_row(art)) / kCanvasSide, 1.0f, 2.0f / kCanvasSide}; }
inline bool in_band(ArtIndex art, ArtIndex server)
{
    const int row = art / kCanvasSide - band_row(server);
    return row == 0 || row == 1;
}

// A stable placeholder picture per id.
inline int art_for(const std::string &id, int count)
{
    std::uint32_t h = 2166136261u;
    for (char c : id)
        h = (h ^ static_cast<std::uint8_t>(c)) * 16777619u;
    return static_cast<int>(h % static_cast<std::uint32_t>(count));
}

// The picture for the next in a list: want, or the first after it that none of the last `apart` has.
// server: on that server's page, where its banner is already on the screen.
inline ArtIndex next_picture(ArtIndex want, const std::vector<ArtIndex> &before, int apart, ArtIndex server = -1)
{
    const auto n = std::min<std::ptrdiff_t>(apart, static_cast<std::ptrdiff_t>(before.size()));
    // Ends: the last `apart` never have all the pictures there are to choose from.
    while ((server >= 0 && in_band(want, server)) || std::find(before.end() - n, before.end(), want) != before.end())
        want = (want + 1) % kSceneArt;
    return want;
}

// Gives every server and room its picture. It follows from the id and the account, so it stays the
// same after a restart, differs from person to person, and moves on only where the same picture
// would be on the screen twice.
inline void share_pictures(Snapshot &s)
{
    // Cards of the server list on the screen: three a row, and parts of four rows while it scrolls.
    constexpr std::size_t kInSight = 12;
    const auto want = [&](const std::string &id) { return art_for(s.me.id + id, kSceneArt); };
    for (std::size_t i = 0; i < s.guilds.size(); ++i)
    {
        Guild &guild = s.guilds[i];
        std::vector<ArtIndex> near;
        for (std::size_t k = i - std::min(i, kInSight - 1); k < i; ++k)
        {
            near.push_back(s.guilds[k].art);
            // Without an icon both show one of the default theme's kAvatarArt small pictures, where 12
            // is 0 again. At most 11 + 4 of the 16 are taken this way, so one is always free.
            if (guild.icon_url.empty() && s.guilds[k].icon_url.empty())
                for (int same = near.back() % kAvatarArt; same < kSceneArt; same += kAvatarArt)
                    near.push_back(same);
        }
        guild.art = next_picture(want(guild.id), near, static_cast<int>(near.size()));
        std::vector<ArtIndex> page;
        for (Room &room : guild.rooms)
            page.push_back(room.art = next_picture(want(room.id), page, kSceneArt / 2 - 1, guild.art));
    }
    // Home's row is sorted by how many are talking; by id, nobody coming or going changes a picture.
    std::vector<Room *> live;
    for (Room &room : s.live_rooms)
        live.push_back(&room);
    std::sort(live.begin(), live.end(), [](const Room *a, const Room *b) { return a->id < b->id; });
    std::vector<ArtIndex> row;
    for (Room *room : live)
        row.push_back(room->art = next_picture(want(room->id), row, kSceneArt - 1));
}

} // namespace discord
