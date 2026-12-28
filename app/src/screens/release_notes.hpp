// ps5-discord - The smaller changes and fixes of this version, for the "Release notes" page.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Replaced as a whole at every version, together with CHANGELOG.md: the two must agree.
// Short, one sentence each; what is big enough for a row of "What's new" is not here.

#pragma once

#include "core/i18n.hpp"

namespace screens
{

struct ReleaseNote
{
    const char *text;
    bool heading = false;
};

inline constexpr const char *kReleaseNotesVersion = "0.9.2";

inline constexpr ReleaseNote kReleaseNotes[] = {
    {TN("Profile"), true},
    {TN("Games that Discord lists without an icon, such as GTA VI, show their icon again in your Discord status.")},
    {TN("If the search for a game's icon fails because of the connection, Dcord tries again a few times during the next half hour.")},
    {TN("In Settings, under Privacy, you can choose where Dcord looks for your game's cover first.")},
    {TN("Calls"), true},
    {TN("Updated Discord's encryption library to 1.2.2.")},
    {TN("Go Live"), true},
    {TN("The first person who starts watching your Go Live no longer waits about 3 seconds for the picture, as could happen before.")},
    {TN("Updates"), true},
    {TN("The USB installer now sorts out an unfinished earlier install by itself.")},
};

inline constexpr const char *kReleaseNotesMore = TN("The full notes are on the release page at github.com/abhi245y/dcord");

} // namespace screens
