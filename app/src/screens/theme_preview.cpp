// ps5-discord - The app's own screens in small, on a sample account.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/theme_preview.hpp"

#include "discord/sample.hpp"
#include "screens/chat.hpp"
#include "screens/home.hpp"
#include "screens/server.hpp"
#include "screens/style.hpp"
#include "screens/voice.hpp"

#include <algorithm>
#include <cmath>

namespace screens
{

// Nothing here reaches the core or Discord: requests are dropped, and the art has no way to
// download a picture or open the keyboard.
struct ThemePreview::Stage
{
    hui::app::ArtSet art;
    Ink ink;
    discord::Snapshot sample = discord::sample_snapshot();
    Home home{ink}, servers{ink};
    Server server{ink};
    Chat channel{ink}, dm{ink};
    VoiceRoom voice{ink};

    explicit Stage(const Ink &real) : ink{real.fonts, art}
    {
        // The later messages are there for the layout tests, not for looks.
        auto messages = std::make_shared<std::vector<discord::Message>>(*sample.messages["dm-theo"]);
        messages->resize(std::min<std::size_t>(messages->size(), 5));
        sample.messages["dm-theo"] = messages;
        sample.history_start = {"general", "dm-theo"}; // nothing older to load
        std::vector<discord::Request> dropped;
        home.enter();
        servers.enter();
        hui::InputFrame next; // R1 twice: Friends, then Servers
        next.connected = true;
        next.pressed = hui::action_bit(hui::Action::page_next);
        hui::ui::Feedback silent;
        for (int i = 0; i < 2; ++i)
            servers.update(sample, next, 1.0f, silent);
        server.open("nightshift");
        channel.open(sample, "nightshift", "general", dropped);
        dm.open(sample, "", "dm-theo", dropped);
        voice.open("raid");
    }

    void update(int page, float dt)
    {
        hui::InputFrame idle;
        idle.connected = true;
        hui::ui::Feedback silent;
        std::vector<discord::Request> dropped;
        switch (page)
        {
        case 0: home.update(sample, idle, dt, silent); break;
        case 1: servers.update(sample, idle, dt, silent); break;
        case 2: server.update(sample, idle, dt, silent); break;
        case 3: channel.update(sample, idle, dt, silent, dropped); break;
        case 4: dm.update(sample, idle, dt, silent, dropped); break;
        default: voice.update(sample, idle, dt, silent, dropped); break;
        }
    }

    void draw(int page, DrawList &list) const
    {
        switch (page)
        {
        case 0: home.draw(sample, list); break;
        case 1: servers.draw(sample, list); break;
        case 2: server.draw(sample, list); break;
        case 3: channel.draw(sample, list); break;
        case 4: dm.draw(sample, list); break;
        default: voice.draw(sample, list); break;
        }
    }
};

namespace
{
constexpr int kPages = static_cast<int>(kPreviewPages.size());

Rect page_rect(const PreviewView &view, int page)
{
    return {view.frame.x + (static_cast<float>(page) - view.page) * (view.frame.w + 48.0f), view.frame.y, view.frame.w,
            view.frame.h};
}

bool in_sight(const PreviewView &view, int page)
{
    const Rect r = page_rect(view, page);
    return r.x < view.clip.x + view.clip.w && r.x + r.w > view.clip.x;
}
} // namespace

ThemePreview::ThemePreview(const Ink &ink) : ink_(ink) {}
ThemePreview::~ThemePreview() = default;

void ThemePreview::update(const std::optional<PreviewView> &view, float dt)
{
    if (!view)
    {
        stage_.reset();
        return;
    }
    const bool fresh = !stage_;
    if (fresh)
        stage_ = std::make_unique<Stage>(ink_);
    // The stock pictures change with the theme.
    stage_->art.avatars = ink_.art.avatars;
    stage_->art.scenes = ink_.art.scenes;
    stage_->art.canvas = ink_.art.canvas, stage_->art.canvas_small = ink_.art.canvas_small;
    stage_->art.emoji = ink_.art.emoji;
    stage_->art.emoji_w = ink_.art.emoji_w, stage_->art.emoji_h = ink_.art.emoji_h;
    for (int page = 0; page < kPages; ++page)
        if (fresh)
            for (int i = 0; i < 3; ++i) // everything glides into its place before it is first seen
                stage_->update(page, 1.0f);
        else if (in_sight(*view, page))
            stage_->update(page, dt);
}

void ThemePreview::draw(const PreviewView &view, DrawList &list) const
{
    if (!stage_)
        return;
    list.push_clip(view.clip);
    for (int page = 0; page < kPages; ++page)
    {
        if (!in_sight(view, page))
            continue;
        const Rect r = page_rect(view, page);
        const float away = std::min(1.0f, std::fabs(static_cast<float>(page) - view.page));
        // A television: the border hides the picture's square corners.
        lift(list, r.inset(-9.0f), 14.0f);
        list.push_clip(r);
        list.push_transform(r.w / 1920.0f, 0.0f, 0.0f, r.x, r.y);
        style::paint_page(list); // some screens count on the app for it
        stage_->draw(page, list);
        list.pop_transform();
        list.pop_clip();
        list.bordered_rect(r.inset(-9.0f), 14.0f, Color::rgb(0, 0.0f), 10.0f, Color::rgb(0x0b0c10));
        list.bordered_rect(r.inset(-9.0f), 14.0f, Color::rgb(0, 0.0f), 1.5f, style::kTrack);
        // The ones beside it recede into the page: a veil, for see-through screens would show their own shadow.
        if (away > 0.0f)
            style::paint_page(list, r.inset(-9.0f), 0.6f * away, 0.6f * away);
        if (view.focused)
            focus_outline(list, r.inset(-15.0f), 20.0f, 1.0f - away);
    }
    list.pop_clip();
}

} // namespace screens
