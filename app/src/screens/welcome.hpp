// ps5-discord - The first pages of a new install, and "What's new" after an update.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "discord/request.hpp"
#include "screens/draw.hpp"
#include "screens/theme_picker.hpp"
#include "ui/components/scroll_area.hpp"

#include <optional>
#include <vector>

namespace screens
{

// New: hello, (the system check and the sign-in, both the app's), theme, menus, start.
// After an update: news, from where the other pages open and return. notes: the smaller changes
// (release_notes.hpp), also from About.
// The caller decides when a page is in front; this only runs the one it was given.
class Welcome
{
  public:
    enum class Page : std::uint8_t { none, hello, theme, menus, news, notes, start };
    enum class Event : std::uint8_t { none, started, quit, setting, mentions };

    Welcome(const Ink &ink, ThemePicker &themes) : ink_(ink), themes_(themes) {}

    Page page() const { return page_; }
    // Event::setting: which one to open.
    struct Setting
    {
        int section;
        const char *id;
    };
    Setting setting() const { return setting_; }
    void open(Page page);
    void close()
    {
        page_ = Page::none;
        news_ = false;
    }
    // The pages were finished: not again before the core's answer says so too.
    bool seen() const { return seen_; }
    void reset()
    {
        page_ = Page::none;
        focus_ = 0;
        news_ = seen_ = false;
    }

    // started: the button of the hello page; quit: Circle on it; setting: open setting();
    // mentions: the page is closed, show Home's Mentions tab.
    Event update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, bool reduced_motion,
                 hui::ui::Feedback &feedback, std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &s, DrawList &list) const;
    std::optional<PreviewView> preview() const;

  private:
    const Ink &ink_;
    ThemePicker &themes_;
    Page page_ = Page::none;
    int focus_ = 0;     // menus and start: the cards, then the button; news: the rows, then three buttons
    bool news_ = false; // the other pages were opened from the news
    bool seen_ = false;
    hui::ui::ScrollArea scroll_; // notes
    Setting setting_{};

    void finish(const discord::Snapshot &s, std::vector<discord::Request> &requests);
    void draw_hello(DrawList &list) const;
    void draw_menus(const discord::Snapshot &s, DrawList &list) const;
    void draw_news(DrawList &list) const;
    void draw_notes(DrawList &list) const;
    void draw_start(const discord::Snapshot &s, DrawList &list) const;
};

} // namespace screens
