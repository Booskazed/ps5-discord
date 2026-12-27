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

inline constexpr const char *kReleaseNotesVersion = "0.9.1";

inline constexpr ReleaseNote kReleaseNotes[] = {
    {TN("Calls"), true},
    {TN("Voices break up less: late pieces of a voice are put back in order and short gaps are filled.")},
    {TN("Noise removal (experimental) cuts fan noise, room noise and button clicks from your microphone. It's on, and you can turn it off in Settings, under Voice.")},
    {TN("Echo removal (experimental) takes your call's voices coming from the TV out of your microphone. It's on, and you can turn it off in Settings, under Voice.")},
    {TN("If a call server accepts the connection but never replies, Dcord closes it after 15 seconds instead of staying on Connecting.")},
    {TN("Leaving a call closes the microphone at once.")},
    {TN("You can select a Bluetooth headset's microphone as often as you need in the same call.")},
    {TN("A game with no sound no longer interrupts the call or mutes the TV.")},
    {TN("Go Live"), true},
    {TN("Auto is the new default bitrate: about 4 Mbit/s without Nitro, 6 to 9 Mbit/s with it.")},
    {TN("The live badge says you are live, then shrinks to a small red light for the whole stream.")},
    {TN("Streams no longer get stuck on Starting after a call has ended.")},
    {TN("Chats"), true},
    {TN("Open chats refresh after Discord reconnects.")},
    {TN("Opening a channel marks it as read even if its newest message was deleted.")},
    {TN("The PS5 keyboard opens with your draft.")},
    {TN("Editing a message keeps its links, mentions and formatting.")},
    {TN("Messages deleted together now disappear together in the app and the overlay.")},
    {TN("Controller and menus"), true},
    {TN("Pressing a button twice quickly while reopening Dcord no longer confirms Quit, which ended your call.")},
    {TN("Re-adding the Dcord home screen icon keeps navigation and notification sounds, Reduce motion, Swap Cross and Circle and chat text size.")},
    {TN("In the overlay's settings, pressing Down and Cross together no longer opens the wrong choice or crashes the PS5's interface.")},
    {TN("Overlays"), true},
    {TN("Dcord's overlay and Control Center menu work with nexHEN 1.10, loaded before or after Dcord.")},
    {TN("Dcord's overlay and Control Center menu come back by themselves after a home screen restart.")},
    {TN("Profile"), true},
    {TN("Your Discord profile now says you are playing on PlayStation, above the name of your PS5 or PS4 game.")},
    {TN("Updates"), true},
    {TN("If GitHub cuts off the list of releases, Dcord checks again by itself.")},
};

inline constexpr const char *kReleaseNotesMore = TN("The full notes are on the release page at github.com/abhi245y/dcord");

} // namespace screens
