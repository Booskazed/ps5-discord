// ps5-discord - Drawing pieces every screen shares: avatars, scenes, chips,
// badges, the focus outline and relative times.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/concept.hpp"
#include "core/i18n.hpp"
#include "screens/style.hpp"
#include "discord/model.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;

void chevron(DrawList &list, float x, float cy, Color c);

// What the drawing pieces need from the app.
struct Ink
{
    const hui::ui::Fonts &fonts;
    const hui::app::ArtSet &art;
};

// The outline around the focused element; strength 0..1 fades it.
void focus_outline(DrawList &list, const Rect &r, float radius, float strength);
// The soft shadow of something that lies on the page: draw it first.
void lift(DrawList &list, const Rect &r, float radius);
// A card or pill on the page, with its shadow.
void card(DrawList &list, const Rect &r, float radius, hui::gfx::Color fill = screens::style::kRaised);

// The first letter of a name, for where there is no picture.
std::string initial(const std::string &name);

// A round avatar: the user's art (placeholder scene) with their initial, a
// green ring while they are in voice, and a status badge at the lower right
// (speaking bars, playing, idle, online dot).
void avatar(DrawList &list, const Ink &ink, const discord::User &user, float cx, float cy, float radius,
            bool show_status = true);
void group_avatar(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Conversation &group,
                  float cx, float cy, float radius);

// The same circle for something that is not a user (a server icon).
// url: the real picture (avatar, server icon) when it has loaded; art and letter until then.
void art_circle(DrawList &list, const Ink &ink, discord::ArtIndex art, const std::string &letter, float cx,
                float cy, float radius, const std::string &url = {});

// A wide placeholder scene filling r (rooms, server banners).
// url: a real picture (server banner, attached image) shown once loaded, cropped to fill.
void scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius,
           const std::string &url = {});

// The veil under text on a picture. text_end: where the longest line stops, from r.x; readable up to there on any picture.
void text_veil(DrawList &list, const Rect &r, float radius, float text_end);

// Three or more rounded bars: someone is talking.
void speaking_bars(DrawList &list, float cx, float cy, float height, Color color);

// Prefs::call_big_picture, in the call and in the settings.
inline constexpr const char *kBigPictures[] = {TN("Streams first"), TN("Who is talking"), TN("I choose")};

// A count pill ("7", "99+") whose right edge is at right; returns its width.
float count_badge(DrawList &list, const Ink &ink, int count, float right, float cy, float height = 34.0f);
// The width count_badge will take, for laying out around it.
float count_badge_width(const Ink &ink, int count, float height = 34.0f);
// A raised card saying why a row or page is empty.
void empty_note(DrawList &list, const Ink &ink, const Rect &r, const std::string &title, const std::string &body);

// "now", "4m ago", "2h ago", "3d ago".
std::string ago(std::int64_t now_ms, std::int64_t then_ms);

// Cuts text to max_width with an ellipsis, on whole UTF-8 letters.
std::string fit(const hui::ui::FontRef &font, const std::string &text, float size, float max_width);
// The size at which text fits max_width, down to 70% of size: translations run longer than English.
float fit_size(const hui::ui::FontRef &font, const std::string &text, float size, float max_width);

// "In voice", the activity, "Away", "Do not disturb" or "Online".
std::string status_line(const discord::User &user);

// A row heading at x: "Friends online · 48"; count_hot paints the count in the accent.
void row_label(DrawList &list, const Ink &ink, float baseline, const std::string &text, const std::string &count,
               bool count_hot = false, float x = style::kMargin);

// Our own mic as a bar: the level of the last grain (square root, so quiet speech shows).
// Empty while muted.
void mic_meter(DrawList &list, float x, float cy, float w, float level, bool muted);

// A crossed-out microphone centred on (cx, cy), s across.
void mic_off(DrawList &list, float cx, float cy, float s, Color c);
// The call's controls in line: a microphone (mic_off slashes the same shape), headphones
// (slashed when deafened) and the hang-up handset; s is the icon's size, centred on (cx, cy).
void mic(DrawList &list, float cx, float cy, float s, Color c);
void speaker(DrawList &list, float cx, float cy, float s, Color c);
void broadcast(DrawList &list, float cx, float cy, float s, Color c);
void camera(DrawList &list, float cx, float cy, float s, Color c);
void shield(DrawList &list, float cx, float cy, float s, Color c);
// Sound that has been cleaned: a waveform with a sparkle.
void clean_sound(DrawList &list, float cx, float cy, float s, Color c);
void headphones(DrawList &list, float cx, float cy, float s, Color c, bool slash);
void hang_up(DrawList &list, float cx, float cy, float s, Color c);

// "In Raid Night · 12", "Call with Theo", "Connecting…": the call in a few words.
std::string voice_status(const discord::Voice &voice);
// The pill at the top right of every screen while in voice: room, count, muted.
// Returns its width, at most room; 0 when not in voice.
float voice_pill(DrawList &list, const Ink &ink, const discord::Voice &voice, float y, float h, float room);
// The paired Bluetooth headset, its right edge at right: a round badge (lit with a green dot
// when connected, grey when not) that widens into "Connecting headset…" (open 0..1) if room allows.
void headset_badge(DrawList &list, const Ink &ink, const discord::Bluetooth &bt, float right, float y, float h,
                   float open, float t, float room);
// Headphones, about 40 px across.
void headphones(DrawList &list, float cx, float cy, Color c);
// The same on a chat or server page: the room's faces too. Returns its width, 0 while idle.
float voice_dock(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float y, float h, float right);

// 213515 -> "213.5K": member counts of big servers.
std::string compact(int n);

// Controller glyphs for hint rows: each face button ringed in its own colour.
extern bool swapped_hints; // the "Swap Cross and Circle" setting, for the hints
hui::ui::GlyphStyle hint_glyphs(bool on_dark = false); // on_dark: over a veil that is dark in every theme

// An emoji in r: a server's (id) from Discord, a Unicode one (text) from the baked
// atlas or else Twemoji over the network; a quiet square while it loads.
void emoji_picture(DrawList &list, const Ink &ink, const std::string &text, const std::string &id, const Rect &r);

// A line holding kEmojiMark slots, each drawn as the next of emojis (from next on);
// returns the width.
float draw_marked(DrawList &list, const Ink &ink, const hui::ui::FontRef &font, const std::string &line, float x,
                  float baseline, float size, Color color, const std::vector<discord::Emoji> &emojis,
                  std::size_t &next);

// Who wrote a message, for their face and name: as we know them, else as the message carried it.
discord::User face_of(const discord::Snapshot &s, const discord::Message &m);
// A message in one line; attachments and stickers by name. With emojis they are marks in it, listed there.
std::string message_line(const discord::Message &m, std::vector<discord::Emoji> *emojis = nullptr);
// Wrapped text with its emoji, at most max_lines (then an ellipsis). Returns the baseline after the last line.
float marked_paragraph(DrawList &list, const Ink &ink, const std::string &text, const std::vector<discord::Emoji> &emojis,
                       float x, float baseline, float size, float width, float line_h, Color color, int max_lines);

// A sticker in r, playing when it is animated; its name on a quiet card while it loads
// (or where it cannot be shown).
void sticker_picture(DrawList &list, const Ink &ink, const discord::Sticker &sticker, const Rect &r);

// A yes-or-no question over a dimmed screen: Cross does it (yes is its label), Circle cancels.
// NULL no makes a taller notice with one Cross action; the caller blocks Back input.
void confirm_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &text,
                  const char *yes, const char *no = T("Cancel"));
// Home's top right, left of the headset badge: the in-game overlay is on in Settings but
// not loaded (it loads once per home screen start). Without room for the words, the icon alone.
// Returns its width, 0 when not shown.
float overlay_pill(DrawList &list, const Ink &ink, const discord::Snapshot &s, float right, float y, float h, float room);

// An accent arc going round a quiet ring: something is under way (t: seconds, for the turn).
void spinner(DrawList &list, float cx, float cy, float r, float t);
// A card over a dimmed screen while something finishes: a spinner and title ("Joining Raid
// Night"); with a note instead, it failed and says why. back labels Circle (null: no hint).
void busy_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &note, const char *back,
               float t);

// Up to 99, then "99+".
std::string count_text(int count);

} // namespace screens
