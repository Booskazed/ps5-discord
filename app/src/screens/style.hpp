// ps5-discord - The design framework's tokens (design/framework, "TV Media Rows").
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// One quiet world: a calm ground, raised cards, large round avatars, and a single
// accent that only ever means focus, live or unread. Sizes are in the kit's
// 1920x1080 virtual canvas, measured from the approved comps.
//
// Colours are roles, never values: each name below reads the active theme
// (themes/, generated into src/themes.h). To draw something new, pick a role;
// ink on an accent or a picture has its own (kOnAccent, kOnImage).

#pragma once

#include "../../../src/themes.h"
#include "gfx/draw_list.hpp"
#include "ui/theme.hpp"

#include <array>
#include <string>

namespace screens::style
{

using hui::gfx::Color;

using Roles = std::array<Color, THEME_ROLES>;

inline Roles roles_of(const theme_data &t)
{
    Roles out;
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = Color::rgb(t.role[i]);
    return out;
}

inline const theme_data *active_theme = theme_by_id(0);
inline Roles active_roles = roles_of(*theme_by_id(0)); // set_theme() replaces them; UI thread only

inline const Color &kGround = active_roles[THEME_GROUND]; // the page: draw it with paint_page()
inline const Color &kRaised = active_roles[THEME_SURFACE];
inline const Color &kRaisedHigh = active_roles[THEME_SURFACE_HIGH]; // selected chip, hover plate
inline const Color &kSurfaceOff = active_roles[THEME_SURFACE_OFF];
inline const Color &kPanelGround = active_roles[THEME_PANEL];
inline const Color &kLine = active_roles[THEME_LINE];
inline const Color &kTrack = active_roles[THEME_TRACK];
inline const Color &kStrong = active_roles[THEME_STRONG];
inline const Color &kText = active_roles[THEME_TEXT];
inline const Color &kTextBody = active_roles[THEME_TEXT_BODY];
inline const Color &kTextTitle = active_roles[THEME_TEXT_TITLE];
inline const Color &kTextSoft = active_roles[THEME_TEXT_SOFT];
inline const Color &kDim = active_roles[THEME_DIM];
inline const Color &kFaint = active_roles[THEME_FAINT];
inline const Color &kAccent = active_roles[THEME_ACCENT]; // focus, live, unread: nothing else
inline const Color &kOnAccent = active_roles[THEME_ON_ACCENT];
inline const Color &kKnobOn = active_roles[THEME_OV_ON_ACCENT]; // the knob of a switch that is on, as in the overlay
inline const Color &kOnBadge = active_roles[THEME_ON_BADGE];
inline const Color &kAccentInk = active_roles[THEME_ACCENT_INK]; // accent as text or icon
inline const Color &kMentionTint = active_roles[THEME_TINT];     // a mention card's ground
inline const Color &kMentionDisc = active_roles[THEME_TINT_HIGH];
inline const Color &kOwn = active_roles[THEME_OWN];
inline const Color &kScrim = active_roles[THEME_SCRIM];
inline const Color &kVeiled = active_roles[THEME_VEILED];
inline const Color &kGlyph = active_roles[THEME_GLYPH];
inline const Color &kOnline = active_roles[THEME_ONLINE];
inline const Color &kIdle = active_roles[THEME_IDLE];
inline const Color &kDnd = active_roles[THEME_DANGER];
inline const Color &kDndInk = active_roles[THEME_DANGER_INK]; // written out
inline const Color &kOnDanger = active_roles[THEME_ON_DANGER];

inline const Color &kShadow = active_roles[THEME_SHADOW];
// On a card's picture: a veil under the text, light with dark ink in a light theme.
inline const Color &kImageScrim = active_roles[THEME_IMAGE_SCRIM];
inline const Color &kImageDisc = active_roles[THEME_IMAGE_DISC];
inline const Color &kOnImage = active_roles[THEME_ON_IMAGE];
inline const Color &kOnImageDim = active_roles[THEME_ON_IMAGE_DIM];
inline const Color &kOnImageFaint = active_roles[THEME_ON_IMAGE_FAINT];
inline const Color &kOnImageLive = active_roles[THEME_ON_IMAGE_LIVE];
inline const Color &kOnImageAccent = active_roles[THEME_ON_IMAGE_ACCENT];
// The same in every theme: the letter on a stock avatar (it has a shadow), and the picture viewer's text.
inline const Color kLetter = Color::rgb(0xf2f3f5);
inline const Color kViewerText = Color::rgb(0xa3a9b6);

// Switches every role above at once; an unknown id is the default. True if it changed.
bool set_theme(int id);
int theme_id();
// The stock pictures to show: the theme's own, once it has been on for a moment (the picker
// passes many by).
const theme_data &stock_art(float dt);
bool light();
// The last saved theme, kept beside the app's settings so the first frame already wears it:
// the core, which owns the setting, answers later.
void open_theme_store(std::string path);
void remember_theme(int id);

// The page itself, flat or gradient. A part of the screen gets its own slice of the one
// gradient; top and bottom are the opacity at that part's edges.
void paint_page(hui::gfx::DrawList &list, const hui::gfx::Rect &r = {0, 0, 1920, 1080}, float top = 1.0f,
                float bottom = 1.0f);
// A flat page of any theme, for a swatch: the gradient fitted to r.
void paint_swatch(hui::gfx::DrawList &list, const theme_data &t, const hui::gfx::Rect &r, float radius);
// The same colours for the shared widgets (toasts, status icons).
hui::ui::Theme widget_theme();
// The page's colour at a point, for a ring that cuts a badge out of an avatar.
Color page_at(float x, float y);

// Layout.
inline constexpr float kMargin = 72.0f;      // left and right screen edges
inline constexpr float kTitleBaseline = 84.0f;
inline constexpr float kTitleSize = 64.0f;   // Nunito Sans ExtraBold
inline constexpr float kLabelSize = 30.0f;   // row headings, Nunito Sans Bold
inline constexpr float kNameSize = 26.0f;
inline constexpr float kBodySize = 25.0f;
inline constexpr float kMetaSize = 21.0f;
inline constexpr float kCardRadius = 18.0f;
inline constexpr float kFocusWidth = 4.0f;   // the focus outline
inline constexpr float kHintsBaseline = 1040.0f;

} // namespace screens::style
