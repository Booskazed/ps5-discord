// ps5-discord - Home: who is around, what is live, what was said.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "app/concept.hpp"
#include "core/tween.hpp"
#include "screens/draw.hpp"

namespace screens
{

enum class HomeTab : int
{
    all,
    friends,
    servers,
    mentions,
    count,
};

// Where Home asks the app to go after Cross.
struct HomeOpen
{
    std::string guild_id; // empty for a DM
    std::string channel_id; // empty: the server's page, or the DM with user_id once it exists
    std::string user_id;
    bool join = false; // a live room: join its voice (channel_id, guild_id)
    Rect from{};       // a room: its card on screen, where the join's zoom starts
    discord::ArtIndex art = -1;
};

class Home
{
  public:
    explicit Home(const Ink &ink) : ink_(ink) {}

    void enter();
    void update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                hui::ui::Feedback &feedback);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;

    HomeTab tab() const
    {
        return tab_;
    }
    // The channel Cross picked during the last update, once.
    std::optional<HomeOpen> take_open()
    {
        std::optional<HomeOpen> out = std::move(open_);
        open_.reset();
        return out;
    }
    // The scene the world behind should show: the focused room's, or the room the
    // focused friend is in; -1 when the focus says nothing about a room.
    discord::ArtIndex ambient_art(const discord::Snapshot &snapshot) const;

  private:
    enum Zone : int
    {
        kChips,
        kRooms,
        kFriends,
        kRecent,
        kZones,
    };

    // The focus ring: a rectangle on springs that overshoot a little.
    struct Glide
    {
        hui::tween::Bounce x, y, w, h;
        float radius = 0.0f, radius_to = 0.0f;
        void to(const Rect &r, float radius, bool snap);
        void update(float dt);
        Rect rect() const
        {
            return {x.value, y.value, w.value, h.value};
        }
    };

    // The tab bar's glass lens. Its two edges are separate springs (the leading one
    // stiffer), so it stretches while it travels; `up` lifts it from a quiet pill into a
    // clear bubble while it points at a tab that is not selected or travels, and it lands
    // with a squish.
    struct Lens
    {
        hui::tween::Bounce left, right, squash, up;
        float omega_left = 18.0f, omega_right = 18.0f;
        bool landing = false;
        bool placed = false;
        void snap(float l, float r);
        void aim(float l, float r, bool lifted);
        void update(float dt);
    };

    int row_count(const discord::Snapshot &snapshot, int zone) const;
    // Where an item sits: chips on the screen, the rest in page coordinates (x on the
    // screen with the row's scroll target, y from the top of the page before it scrolls).
    Rect item_rect(const discord::Snapshot &snapshot, int zone, int index) const;
    // A section's heading top, its row's top and its bottom, in page coordinates.
    struct Band
    {
        float top, row, bottom;
    };
    Band band(const discord::Snapshot &snapshot, int zone) const;
    // Page y to screen y: the page scroll and the section's entrance applied.
    float screen_y(int zone, float page_y) const;
    void move(const discord::Snapshot &snapshot, hui::Direction dir, hui::ui::Feedback &feedback);
    Rect chip_rect(const discord::Snapshot &snapshot, int index) const;
    // The focus ring's target for the focused item, as drawn this frame.
    Rect ring_target(const discord::Snapshot &snapshot, float &radius) const;

    void draw_header(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_tabs(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_headings(const discord::Snapshot &snapshot, DrawList &list) const;
    // pass 0 draws every item but the focused one, pass 1 only the focused one (it goes
    // over the ring's light so the light only shows around it).
    void draw_rooms(const discord::Snapshot &snapshot, DrawList &list, int pass) const;
    void draw_friends(const discord::Snapshot &snapshot, DrawList &list, int pass) const;
    void draw_recent(const discord::Snapshot &snapshot, DrawList &list, int pass) const;
    void draw_scrims(DrawList &list) const;

    float time_ = 0.0f;       // the headset badge's spinner
    float badge_open_ = 0.0f; // the headset badge: 0 round, 1 "Connecting headset…"

    // Friends, Servers and Mentions tabs (home_tabs.cpp): a page of items in
    // page coordinates, focus moving to the nearest item in the pressed direction.
    struct TabItem
    {
        Rect rect; // before vertical scroll
        int ref;   // index into the snapshot's friends, guilds or mentions
    };
    std::vector<TabItem> layout_tab(const discord::Snapshot &snapshot) const;
    void update_tab(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                    hui::ui::Feedback &feedback);
    void draw_tab(const discord::Snapshot &snapshot, DrawList &list) const;
    Rect tab_focus_rect(const discord::Snapshot &snapshot) const;

    const Ink &ink_;
    HomeTab tab_ = HomeTab::all;
    HomeTab shown_ = HomeTab::all; // the page on screen: follows tab_ after a short fade
    float body_alpha_ = 1.0f;
    float rise_ = 10.0f; // seconds since the sections started rising in
    int zone_ = kRooms;  // the live rooms row is the screen's dominant element
    std::array<int, kZones> index_{};
    std::array<hui::tween::Spring, kZones> scroll_{}; // horizontal offset per row
    hui::tween::Spring page_;                         // vertical offset of the All page
    std::array<std::vector<hui::tween::Bounce>, kZones> lift_; // 0..1 per item: focused
    std::vector<hui::tween::Spring> zoom_;                     // the rooms' slow picture zoom
    std::array<hui::tween::Bounce, static_cast<int>(HomeTab::count)> tab_zoom_{};
    std::array<hui::tween::Spring, static_cast<int>(HomeTab::count)> tab_lit_{};
    Lens lens_;
    int lens_tab_ = -1;        // what the lens was last aimed at
    bool lens_lifted_ = false;
    Glide focus_;
    hui::tween::Spring ring_alpha_;
    bool ring_jump_ = false; // the ring left the tab bar: it appears at its target
    bool seen_ = false;      // Home has been shown once (the first entrance rises)
    bool placed_ = false;
    std::array<int, static_cast<int>(HomeTab::count)> tab_focus_{};
    std::array<hui::tween::Spring, static_cast<int>(HomeTab::count)> tab_scroll_{};
    std::optional<HomeOpen> open_;
};

} // namespace screens
