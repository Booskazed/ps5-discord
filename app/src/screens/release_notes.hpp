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
    {TN("Sign-in"), true},
    {TN("Browser login now gets Dcord its own sign-in from Discord, instead of using the sign-in of the PS5's web browser.")},
    {TN("If you signed in with the browser before and Dcord keeps signing you out, sign out once in Dcord and sign in again.")},
    {TN("If Discord asks for a captcha after you approve a QR sign-in, Dcord now shows it for you to complete.")},
    {TN("Profile"), true},
    {TN("Games that Discord lists without an icon, such as GTA VI, show their icon again in your Discord status.")},
    {TN("If the search for a game's icon fails because of the connection, Dcord tries again a few times during the next half hour.")},
    {TN("Your Discord status can now show covers for homebrew apps, and the name and cover of PS2 games in PS5SX2.")},
    {TN("In Settings, under Privacy, you can choose where Dcord looks for your game's cover first.")},
    {TN("Chats"), true},
    {TN("Messages that arrive while their chat is open are now marked as read.")},
    {TN("If you switch Discord accounts just as you send, edit, delete or react, it no longer happens from the other account.")},
    {TN("Muted direct chats no longer count in the red number in the Control Center menu.")},
    {TN("Calls"), true},
    {TN("The \"Voice lost\" message now goes away when you close the card about a failed join.")},
    {TN("Updated Discord's encryption library to 1.2.2.")},
    {TN("Go Live"), true},
    {TN("The first person who starts watching your Go Live no longer waits about 3 seconds for the picture, as could happen before.")},
    {TN("Someone who joins a Go Live that others already watch now gets the picture sooner.")},
    {TN("Overlay"), true},
    {TN("Fixed a rare home screen freeze after Dcord starts: if it could still be stuck, the PS5 now reopens it by itself.")},
    {TN("Updates"), true},
    {TN("The USB installer now sorts out an unfinished earlier install by itself.")},
};

inline constexpr const char *kReleaseNotesMore = TN("The full notes are on the release page at github.com/abhi245y/dcord");

} // namespace screens
