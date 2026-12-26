// SPDX-License-Identifier: AGPL-3.0-or-later
// The settings the app keeps in its own storage, as one number in the core's settings
// ("app_settings"): deleting the app's icon wipes that storage, and the update card asks for it.
#pragma once

#include "core/settings.hpp"

namespace screens
{

constexpr int kTextLevels = 3, kTextLevelDefault = 1;

// 1 uu ss m c t: navigation sounds, notification sounds, reduce motion, swap Cross and Circle, chat text size.
inline int pack_app_settings(const hui::Settings &s, int text_level)
{
    return 10000000 + s.ui_volume * 100000 + s.sfx_volume * 1000 + s.reduced_motion * 100 + s.swap_confirm * 10 + text_level;
}

// A field out of its range keeps what is there (the default); so does all of a number of another shape.
inline void unpack_app_settings(int number, hui::Settings *s, int *text_level)
{
    if (number / 10000000 != 1)
        return;
    const int ui = number / 100000 % 100, sfx = number / 1000 % 100;
    const int motion = number / 100 % 10, swap = number / 10 % 10, text = number % 10;
    if (ui <= 10)
        s->ui_volume = ui;
    if (sfx <= 10)
        s->sfx_volume = sfx;
    if (motion <= 1)
        s->reduced_motion = motion;
    if (swap <= 1)
        s->swap_confirm = swap;
    if (text < kTextLevels)
        *text_level = text;
}

} // namespace screens
