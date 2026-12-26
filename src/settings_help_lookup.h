// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <string.h>
#include "settings_help.h"

static inline const struct SettingHelp *setting_help_entry(const char *id)
{
    if (id)
        for (unsigned i = 0; i < kSettingHelpCount; ++i)
            if (!strcmp(id, kSettingHelp[i].id)) return &kSettingHelp[i];
    return NULL;
}

static inline const char *setting_help_text(const char *id)
{
    const struct SettingHelp *help = setting_help_entry(id);
    return help ? help->text : NULL;
}
