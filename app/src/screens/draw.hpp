// ps5-discord - Drawing pieces every screen shares: avatars, scenes, chips,
// badges, the focus outline and relative times.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "app/concept.hpp"
#include "discord/model.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;

// What the drawing pieces need from the app.
struct Ink
{
    const hui::ui::Fonts &fonts;
    const hui::app::ArtSet &art;
};

// What the redesign's shared pieces read each frame, set by the app before the screens
// draw (screens/ambient.hpp picks the colours from the room on screen).
struct Look
{
    // The focus ring: three pastels going round the outline, colors[0] at ring_angle
    // (radians, clockwise from 12 o'clock); the angle turns slowly.
    Color ring[3] = {Color::rgb(0xb49cff), Color::rgb(0xff8fcf), Color::rgb(0x7d9bff)};
    float ring_angle = 0.0f;
    std::uint32_t glass = 0; // the frame's glass texture: the world behind, blurred
    float time = 0.0f;       // seconds, for small loops (talking bars, pulses)
    bool motion = true;      // false with reduced motion: loops hold still
};
void set_look(const Look &look);
const Look &look();

// The focus ring: an iridescent outline in the look's colours inside r (4 px), with a
// faint band of the first colour just outside it; strength 0..1 fades it. Home and the
// call pass the element grown by 9 px; older screens pass the element itself.
void focus_outline(DrawList &list, const Rect &r, float radius, float strength);
// The ring's soft coloured light, drawn before the focused element so it only shows
// around it. Same r and radius as focus_outline.
void focus_glow(DrawList &list, const Rect &r, float radius, float strength);

// Strokes the inside edge of a rounded rectangle, thickness wide, in short pieces whose
// colour color_at(x, y) gives (the ring's turning gradient, glass rims lit from one side).
void stroke_rounded(DrawList &list, const Rect &r, float radius, float thickness,
                    const std::function<Color(float x, float y)> &color_at);

// A frosted panel: the blurred world behind it, a tint over that, and a hairline rim
// that is brightest at the top (cards, chips, the call dock).
void glass_panel(DrawList &list, const Rect &r, float radius, Color tint);

// The blurred world under a dark veil (alpha), opaque over whatever was drawn before: the
// ground of screens that are not redesigned yet, and their headers over scrolled lists.
void world_veil(DrawList &list, const Rect &r, float alpha);

// The VOICE tag of a room (cards, the call's header): bars and the word on pale green,
// h tall at (x, y). Returns its width.
float voice_tag(DrawList &list, const Ink &ink, float x, float y, float h, float size, float pad);

// Three bars bouncing out of step (someone talking, a voice room): x is the left edge,
// h the tallest bar.
void talk_bars(DrawList &list, float x, float bottom, float h, float bar_w, float gap, Color color, int bars = 3);

// A round avatar: the user's art (placeholder scene) with their initial, a
// green ring while they are in voice, and a status badge at the lower right
// (speaking bars, playing, idle, online dot).
void avatar(DrawList &list, const Ink &ink, const discord::User &user, float cx, float cy, float radius,
            bool show_status = true);

// The same circle for something that is not a user (a server icon).
// url: the real picture (avatar, server icon) when it has loaded; art and letter until then.
void art_circle(DrawList &list, const Ink &ink, discord::ArtIndex art, const std::string &letter, float cx,
                float cy, float radius, const std::string &url = {});

// A wide placeholder scene filling r (rooms, server banners).
// url: a real picture (server banner, attached image) shown once loaded, cropped to fill.
void scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius,
           const std::string &url = {});

// Three or more rounded bars: someone is talking.
void speaking_bars(DrawList &list, float cx, float cy, float height, Color color);

// A coral count pill ("7", "99+") whose right edge is at right; returns its width.
float count_badge(DrawList &list, const Ink &ink, int count, float right, float cy, float height = 34.0f);
// The width count_badge will take, for laying out around it.
float count_badge_width(const Ink &ink, int count, float height = 34.0f);
// A raised card saying why a row or page is empty.
void empty_note(DrawList &list, const Ink &ink, const Rect &r, const std::string &title, const std::string &body);

// "now", "4m ago", "2h ago", "3d ago".
std::string ago(std::int64_t now_ms, std::int64_t then_ms);

// Cuts text to max_width with an ellipsis, on whole UTF-8 letters.
std::string fit(const hui::ui::FontRef &font, const std::string &text, float size, float max_width);

// "In voice", the activity, "Away", "Do not disturb" or "Online".
std::string status_line(const discord::User &user);

// A row heading at the left margin: "Friends online · 48"; count_hot paints the count coral.
void row_label(DrawList &list, const Ink &ink, float baseline, const std::string &text, const std::string &count,
               bool count_hot = false);

// Our own mic as a bar: the level of the last grain (square root, so quiet speech shows).
// Empty while muted.
void mic_meter(DrawList &list, float x, float cy, float w, float level, bool muted);

// A crossed-out microphone centred on (cx, cy), s across.
void mic_off(DrawList &list, float cx, float cy, float s, Color c);
// The call's controls in line: a microphone (mic_off slashes the same shape), headphones
// (slashed when deafened) and the hang-up handset; s is the icon's size, centred on (cx, cy).
void mic(DrawList &list, float cx, float cy, float s, Color c);
void headphones(DrawList &list, float cx, float cy, float s, Color c, bool slash);
void hang_up(DrawList &list, float cx, float cy, float s, Color c);

// "In Raid Night · 12", "Call with Theo", "Connecting…": the call in a few words.
std::string voice_status(const discord::Voice &voice);
// The pill at the top right of every screen while in voice: room, count, muted.
// Returns its width, 0 when not in voice.
float voice_pill(DrawList &list, const Ink &ink, const discord::Voice &voice, float y, float h);
// The paired Bluetooth headset, its right edge at right: a round badge (lit with a green dot
// when connected, grey when not) that widens into "Connecting headset…" (open 0..1).
void headset_badge(DrawList &list, const Ink &ink, const discord::Bluetooth &bt, float right, float y, float h,
                   float open, float t);
// Headphones, about 40 px across.
void headphones(DrawList &list, float cx, float cy, Color c);
// The same on a chat or server page: the room's faces too. Nothing while idle.
void voice_dock(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float y, float h, float right);

// 213515 -> "213.5K": member counts of big servers.
std::string compact(int n);

// Controller glyphs for hint rows: each face button ringed in its own colour.
hui::ui::GlyphStyle hint_glyphs();

// An emoji in r: a server's (id) from Discord, a Unicode one (text) from the baked
// atlas or else Twemoji over the network; a quiet square while it loads.
void emoji_picture(DrawList &list, const Ink &ink, const std::string &text, const std::string &id, const Rect &r);

// A line holding kEmojiMark slots, each drawn as the next of emojis (from next on);
// returns the width.
float draw_marked(DrawList &list, const Ink &ink, const hui::ui::FontRef &font, const std::string &line, float x,
                  float baseline, float size, Color color, const std::vector<discord::Emoji> &emojis,
                  std::size_t &next);

// A sticker in r, playing when it is animated; its name on a quiet card while it loads
// (or where it cannot be shown).
void sticker_picture(DrawList &list, const Ink &ink, const discord::Sticker &sticker, const Rect &r);

// A yes-or-no question over a dimmed screen: Cross does it (yes is its label), Circle cancels.
void confirm_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &text,
                  const char *yes, const char *no = "Cancel");
// Home's top right, left of the headset badge: the in-game overlay is on in Settings but
// not loaded (it loads once per home screen start). Returns its width, 0 when not shown.
float overlay_pill(DrawList &list, const Ink &ink, const discord::Snapshot &s, float right, float y, float h);

// A coral arc going round a quiet ring: something is under way (t: seconds, for the turn).
void spinner(DrawList &list, float cx, float cy, float r, float t);
// A card over a dimmed screen while something finishes: a spinner and title ("Joining Raid
// Night"); with a note instead, it failed and says why. back labels Circle (null: no hint).
void busy_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &note, const char *back,
               float t);

// Up to 99, then "99+".
std::string count_text(int count);

} // namespace screens
