// SPDX-License-Identifier: AGPL-3.0-or-later
// The quick settings: one list for the in-game overlay and the Control Center menu.
//
// To add a setting, add one line where it should appear, its help text in settings_help.h, and
// the code that reads it (prefs_get). Saving, checking, sending and a row in both menus come
// from here; each menu draws a row in its own style, by its type.
//
//   SETTING(group, key, title, type, min, max, default, names, scale, unit, slot, where)
//     type   TOGGLE   off or on
//            CHOICE   one of names, from min on
//            SLIDER   value * scale, then unit
//            STEPPER  0.3 s + tenths
//     slot   its place in the settings the core sends the overlay (overlay.c). Never reuse or
//            change one: a new setting takes the next free number.
//     where  OVERLAY, PANEL (the Control Center) or BOTH. 0: sent, but with no row.
//            | KEEP: the overlay may show it but not change it
//   SPECIAL(group, help id, title, id, where)
//     A row whose choices are not fixed (devices, recorded buttons): each menu has code for it.
//     The Control Center knows "input" and "output".
#pragma once
#include <stdio.h>
#include <string.h>

#include "themes.h"

#ifdef __cplusplus
#define SETTINGS_CONST inline constexpr const
#else
#define SETTINGS_CONST __attribute__((unused)) static const
#endif

enum setting_type { SETTING_TOGGLE, SETTING_CHOICE, SETTING_SLIDER, SETTING_STEPPER, SETTING_SPECIAL };
enum { SETTING_OVERLAY = 1, SETTING_PANEL = 2, SETTING_BOTH = 3, SETTING_KEEP = 4 };
enum setting_group { GROUP_VOICE, GROUP_GO_LIVE, GROUP_OVERLAY, GROUP_ALERTS, GROUP_HEADSET, SETTING_GROUPS };
SETTINGS_CONST char *const kSettingGroups[] = {"Voice", "Go Live", "Overlay", "Alerts", "Headset"};

SETTINGS_CONST char *const kOnOff[] = {"Off", "On"};
SETTINGS_CONST char *const kQualities[] = {"720p \xc2\xb7 30 fps", "720p \xc2\xb7 60 fps", "1080p \xc2\xb7 30 fps",
                                           "1080p \xc2\xb7 60 fps"};
SETTINGS_CONST char *const kBitrates[] = {"Auto",      "2 Mbit/s",  "3 Mbit/s",  "4 Mbit/s",  "5 Mbit/s",  "6 Mbit/s",  "7 Mbit/s",
                                          "8 Mbit/s",  "9 Mbit/s",  "10 Mbit/s", "11 Mbit/s", "12 Mbit/s", "13 Mbit/s", "14 Mbit/s",
                                          "15 Mbit/s", "16 Mbit/s", "17 Mbit/s", "18 Mbit/s", "19 Mbit/s", "20 Mbit/s"};
SETTINGS_CONST char *const kCardModes[] = {"Off", "When talking", "Always"};
SETTINGS_CONST char *const kBadgePlaces[] = {"Top middle", "Bottom middle"};
// The corners first, as above: an overlay from before the others takes them for Bottom right.
SETTINGS_CONST char *const kCardPlaces[] = {"Top left", "Top right", "Bottom left", "Bottom right",
                                            "Middle left", "Middle right", "Top middle", "Bottom middle"};
SETTINGS_CONST char *const kCardStyles[] = {"Full", "Compact", "Avatar only"};
SETTINGS_CONST char *const kCardOpacities[] = {"100%", "75%", "50%", "25%", "None"};
SETTINGS_CONST char *const kPlaces[] = {"Top right", "Top left", "Bottom right", "Bottom left", "Middle right", "Middle left"};
SETTINGS_CONST char *const kOpenModes[] = {"Hold Options", "Custom buttons"};
SETTINGS_CONST char *const kServer[] = {"Off", "Follow server", "All messages"};
SETTINGS_CONST char *const kQuiet[] = {"Off", "22:00 \xe2\x80\x93 07:00", "23:00 \xe2\x80\x93 08:00",
                                       "00:00 \xe2\x80\x93 08:00", "21:00 \xe2\x80\x93 06:00"};
// Low latency: hands-free in calls (less delay, phone-quality sound).
SETTINGS_CONST char *const kCallModes[] = {"High quality", "Low latency"};

// The ids of the special rows, below zero: never a slot.
enum { SETTING_BLUETOOTH = -2, SETTING_INPUT = -3, SETTING_OUTPUT = -4, SETTING_COMBO = -5 };

// clang-format off
// parked: no Go Live method row; restore only with core backend/prefs gates.
#define SETTINGS_MODEL(SETTING, SPECIAL) \
    SETTING(VOICE,   mic_gain,             "Mic volume",         SLIDER,  0, 10, 5,  NULL,       20, "%", 1,  BOTH) \
    SETTING(VOICE,   call_volume,          "Call volume",        SLIDER,  0, 10, 5,  NULL,       20, "%", 2,  BOTH) \
    SETTING(VOICE,   headset_volume,       "Headset volume",     SLIDER,  0, 10, 10, NULL,       10, "%", 13, BOTH) \
    SETTING(VOICE,   voice_chat_audio,     "Chat audio to headphones", TOGGLE, 0, 1, 0, kOnOff, 0,  "",  19, BOTH) \
    SPECIAL(VOICE,   "input",              "Input",              SETTING_INPUT,  BOTH) \
    SPECIAL(VOICE,   "output",             "Output",             SETTING_OUTPUT, BOTH) \
    SETTING(GO_LIVE, golive_quality,       "Stream quality",     CHOICE,  0, 3,  0,  kQualities, 0,  "",  0,  BOTH) \
    SETTING(GO_LIVE, golive_bitrate,       "Bitrate",            CHOICE,  0, 19, 0,  kBitrates,  0,  "",  18, PANEL) \
    SETTING(OVERLAY, overlay_menu,         "Overlay menu",       TOGGLE,  0, 1,  1,  kOnOff,     0,  "",  21, PANEL) \
    SETTING(OVERLAY, overlay_open,         "Overlay button",     CHOICE,  0, 1,  0,  kOpenModes, 0,  "",  14, BOTH) \
    SPECIAL(OVERLAY, "record_combo",       "Record combo",       SETTING_COMBO,  OVERLAY) \
    SETTING(OVERLAY, overlay_hold,         "Button hold time",   STEPPER, 0, 12, 3,  NULL,       0,  "s", 5,  BOTH) \
    SETTING(OVERLAY, overlay_glance,       "Speaker card",       CHOICE,  0, 2,  1,  kCardModes, 0,  "",  3,  BOTH) \
    SETTING(OVERLAY, overlay_card_style,   "Card style",         CHOICE,  0, 2,  0,  kCardStyles, 0, "",  16, PANEL_KEEP) \
    SETTING(OVERLAY, overlay_card_opacity, "Background opacity", CHOICE,  0, 4,  0,  kCardOpacities, 0, "", 17, PANEL_KEEP) \
    SETTING(OVERLAY, overlay_card_corner,  "Card position",      CHOICE,  0, 7,  1,  kCardPlaces, 0, "",  12, BOTH) \
    SETTING(OVERLAY, overlay_pill_corner,  "Badge position",     CHOICE,  0, 1,  1,  kBadgePlaces, 0, "", 11, BOTH) \
    SETTING(ALERTS,  notify_dm,            "DMs and mentions",   TOGGLE,  0, 1,  1,  kOnOff,     0,  "",  6,  BOTH) \
    SETTING(ALERTS,  notify_server,        "Server messages",    CHOICE,  0, 2,  1,  kServer,    0,  "",  7,  BOTH) \
    SETTING(ALERTS,  notify_system,        "Alerts while gaming", TOGGLE, 0, 1,  1,  kOnOff,     0,  "",  8,  BOTH) \
    SETTING(ALERTS,  quiet_hours,          "Quiet hours",        CHOICE,  0, 4,  0,  kQuiet,     0,  "",  9,  BOTH) \
    SETTING(HEADSET, bt_handsfree,         "Call quality",       CHOICE,  0, 1,  0,  kCallModes, 0,  "",  10, BOTH) \
    /* No row: an old position, the recorded buttons, and what only the app changes. */ \
    SETTING(OVERLAY, overlay_pos,          "Position",           CHOICE,  0, 5,  0,  kPlaces,    0,  "",  4,  NONE) \
    SETTING(OVERLAY, overlay_combo,        "Custom buttons",     SLIDER,  0, 1048575, 0, NULL,   0,  "",  15, NONE) \
    SETTING(OVERLAY, theme,                "Theme",              SLIDER,  0, THEME_COUNT - 1, 0, NULL, 0, "", 20, NONE_KEEP)
// clang-format on
enum { SETTING_NONE = 0, SETTING_NONE_KEEP = SETTING_KEEP, SETTING_PANEL_KEEP = SETTING_PANEL | SETTING_KEEP };

struct setting_def {
    enum setting_group group;
    const char *key, *title; // key: the pref; a special row's help id
    enum setting_type type;
    int min, max, def;
    const char *const *names;
    int scale;
    const char *unit;
    int slot, where;
};

#define SETTINGS_ROW(group, key, title, type, min, max, def, names, scale, unit, slot, where) \
    {GROUP_##group, #key, title, SETTING_##type, min, max, def, names, scale, unit, slot, SETTING_##where},
#define SETTINGS_SPECIAL(group, id, title, slot, where) \
    {GROUP_##group, id, title, SETTING_SPECIAL, 0, 0, 0, NULL, 0, "", slot, SETTING_##where},
SETTINGS_CONST struct setting_def kSettingDefs[] = {SETTINGS_MODEL(SETTINGS_ROW, SETTINGS_SPECIAL)};
#define SETTINGS_COUNT ((int)(sizeof kSettingDefs / sizeof *kSettingDefs))

#define SETTINGS_ONE(...) +1
#define SETTINGS_ZERO(...)
enum { SETTINGS_SLOTS = 0 SETTINGS_MODEL(SETTINGS_ONE, SETTINGS_ZERO) };

// A value as both menus show it.
static inline void setting_text(const struct setting_def *s, int v, char *out, size_t cap)
{
    v = v < s->min ? s->min : v > s->max ? s->max : v;
    if (s->names)
        snprintf(out, cap, "%s", s->names[v - s->min]);
    else if (s->type == SETTING_STEPPER)
        snprintf(out, cap, "%d.%d s", (v + 3) / 10, (v + 3) % 10);
    else
        snprintf(out, cap, "%d%s", v * s->scale, s->unit);
}
