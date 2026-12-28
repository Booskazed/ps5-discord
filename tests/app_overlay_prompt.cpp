// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise DiscordApp overlay prompt draw/input ownership (R10-12), background
// voice join progress/timeout (R10-13), quit toasts, and real system-check routing.
#include "../app/src/core/input.cpp"
#include "../app/src/screens/app.cpp"
#include "../app/src/screens/update.cpp"
#include "../app/src/screens/welcome.cpp"
#include "ui/components/overlay.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> g_confirm_titles;
std::vector<std::string> g_busy_titles;
std::vector<std::string> g_busy_notes;
std::vector<std::string> g_drawn_texts;
std::string g_voice_opened;
int g_voice_drawn = 0;
int g_choice_drawn = 0;
int g_sign_in_drawn = 0;
int g_waiting_drawn = 0;
int g_home_drawn = 0;
int g_server_drawn = 0, g_chat_drawn = 0, g_settings_drawn = 0;
std::optional<screens::HomeOpen> g_home_next_open;
int g_home_tab = -1; // the tab Home was told to show
std::string g_newest; // the open chat's newest message, on screen
float g_transform_y = 0.0f; // the last one drawn: where a scrolled page starts
float g_notes_end = 0.0f;   // where the last line of the Release notes was drawn, on their page
std::optional<discord::Request::Kind> g_settings_request;
bool g_settings_system_check = false, g_settings_setup = false;
std::uint32_t g_home_held = 0; // buttons down as Home last saw them
bool g_settings_ask = false, g_settings_asking = false; // a question in Settings
int g_settings_opens = 0, g_incoming_drawn = 0;
std::vector<std::string> g_hints;
int g_toast_pushes = 0;
std::string g_setting; // the one a page opened
bool g_settings_back = false; // the next update leaves Settings
bool g_settings_update = false; // the next update opens the update card
int g_settings_pages = 0;    // SettingsScreen::Pages the next update asks for
struct ToastRecord
{
    hui::ui::StatusKind kind;
    std::string title, body;
    float seconds;
};
std::vector<ToastRecord> g_toasts;
int g_toast_dismissals = 0;
bool g_toast_waits = false; // others are shown before the newest one
float g_toast_left = 1.0f;  // of the newest one
} // namespace

namespace hui::sys
{
void log(const char *, ...) {}
}

namespace hui::gfx
{
void DrawList::clear() {}
void DrawList::line(float, float, float, float, float, Color) {}
void DrawList::circle(float, float, float, Color) {}
void DrawList::arc(float, float, float, float, float, float, Color, bool) {}
void DrawList::polygon(const float *, int, Color) {}
void DrawList::rounded_rect(const Rect &, float, Color) {}
void DrawList::gradient_rect(const Rect &, float, Color, Color) {}
void DrawList::convex(const MeshVertex *, int) {}
void DrawList::shadow(const Rect &, float, float, Color) {}
void DrawList::push_opacity(float) {}
void DrawList::pop_opacity() {}
void DrawList::push_clip(const Rect &) {}
void DrawList::pop_clip() {}
void DrawList::bordered_rect(const Rect &, float, Color, float, Color) {}
void DrawList::ring(float, float, float, float, Color) {}
void DrawList::push_transform(float, float, float, float, float y) { g_transform_y = y; }
void DrawList::pop_transform() {}
float DrawList::text(const Font &, std::uint32_t, std::string_view text, float, float y, float, Color, Align, float)
{
    if (text == screens::kReleaseNotesMore)
        g_notes_end = y;
    g_drawn_texts.emplace_back(text);
    return 0.0f;
}
float Font::measure(std::string_view text, float size, float) const
{
    return static_cast<float>(text.size()) * size * 0.5f;
}
std::string Font::fit(std::string_view text, float, float, float) const
{
    return std::string(text);
}
std::vector<std::string> Font::wrap(std::string_view text, float, float) const
{
    return {std::string(text)};
}
} // namespace hui::gfx

namespace hui::ui
{
// Keep the real screen flow, replacing the toast renderer like the other UI below.
int ToastStack::push(StatusKind kind, std::string title, std::string body, float seconds)
{
    g_toasts.push_back({kind, title, body, seconds});
    ++g_toast_pushes;
    Toast toast;
    toast.title = std::move(title);
    toast.body = std::move(body);
    queue_.push_back(std::move(toast));
    g_toast_left = 1.0f;
    return g_toast_pushes;
}
void ToastStack::dismiss(int id)
{
    assert(id == g_toast_pushes); // the newest one
    ++g_toast_dismissals;
}
float ToastStack::remaining(int id) const { return id == g_toast_pushes && !g_toast_waits && g_toast_left > 0.0f ? g_toast_left : -1.0f; }
void ToastStack::update(float dt, Feedback &)
{
    if (!g_toast_waits) g_toast_left -= dt / 10.0f;
}
void ToastStack::draw(Canvas &) const
{
    for (const Toast &toast : queue_)
    {
        g_drawn_texts.push_back(toast.title);
        g_drawn_texts.push_back(toast.body);
    }
}
const Theme &default_theme()
{
    static const Theme t{};
    return t;
}
void play_cue(Feedback &, const ComponentStyle &, audio::Cue, float, float, float) {}
Painter::Painter(gfx::DrawList &list, const Fonts &fonts, const Theme &theme, std::uint32_t glass)
    : list_(list), fonts_(fonts), theme_(theme), glass_(glass)
{
}
void draw_status_icon(Canvas &, const Theme &, StatusKind, float, float, float) {}
float draw_hints(gfx::DrawList &, const Fonts &, const GlyphStyle &, const Hint *hints, int count, float, bool,
                 const HintLayout &)
{
    g_hints.clear();
    for (int i = 0; i < count; ++i) g_hints.emplace_back(hints[i].label);
    return 0.0f;
}
} // namespace hui::ui

namespace discord
{
const Call *ringing_call(const Snapshot &s)
{
    for (const Call &c : s.calls)
        for (const std::string &id : c.ringing)
            if (id == s.me.id)
                return &c;
    return nullptr;
}
} // namespace discord

namespace screens
{
void focus_outline(DrawList &, const Rect &, float, float) {}
void card(DrawList &, const Rect &, float, Color) {}
void spinner(DrawList &, float, float, float, float) {}
void avatar(DrawList &, const Ink &, const discord::User &, float, float, float, bool) {}
float count_badge(DrawList &, const Ink &, int, float, float, float) { return 0.0f; }
std::string fit(const hui::ui::FontRef &, const std::string &text, float, float) { return text; }
float fit_size(const hui::ui::FontRef &, const std::string &, float size, float) { return size; }
hui::ui::GlyphStyle hint_glyphs(bool) { return {}; }
void confirm_card(DrawList &, const Ink &, const std::string &title, const std::string &, const char *, const char *)
{
    g_confirm_titles.push_back(title);
}
void busy_card(DrawList &, const Ink &, const std::string &title, const std::string &note, const char *, float)
{
    g_busy_titles.push_back(title);
    g_busy_notes.push_back(note);
}
void draw_sign_in(DrawList &, const Ink &, const discord::Snapshot &, float) { ++g_sign_in_drawn; }
void draw_sign_in_choice(DrawList &, const Ink &, const discord::Snapshot &, int) { ++g_choice_drawn; }
void draw_waiting(DrawList &, const Ink &, const discord::Snapshot &, float) { ++g_waiting_drawn; }
void draw_reconnecting(DrawList &, const Ink &, const discord::Snapshot &, float, int, bool) {}
void draw_incoming(DrawList &, const Ink &, const discord::Snapshot &, const discord::Call &) { ++g_incoming_drawn; }
std::string room_title(const discord::Snapshot &, const std::string &channel) { return channel; }

void Home::enter() {}
void Home::show(HomeTab tab) { tab_ = tab; g_home_tab = static_cast<int>(tab); }
void Home::update(const discord::Snapshot &, const hui::InputFrame &input, float, hui::ui::Feedback &)
{
    g_home_held = input.held;
    if (g_home_next_open)
    {
        open_ = std::move(g_home_next_open);
        g_home_next_open.reset();
    }
}
void Home::draw(const discord::Snapshot &, DrawList &) const { ++g_home_drawn; }

void Server::open(const std::string &guild_id) { guild_id_ = guild_id; }
bool Server::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &) { return true; }
void Server::draw(const discord::Snapshot &, DrawList &) const { ++g_server_drawn; }

EmojiPicker::EmojiPicker(const Ink &ink) : ink_(ink) {}

Chat::Chat(const Ink &ink) : ink_(ink), keys_(ink), picker_(ink) {}
bool Chat::reset_account() { return true; }
static int g_text_level = kTextLevelDefault;
static bool g_text_stored = false;
int Chat::text_level() { return g_text_level; }
bool Chat::text_level_stored() { return g_text_stored; }
void Chat::set_text_level(int level) { g_text_level = level; }
void Chat::open(const discord::Snapshot &, const std::string &g, const std::string &c, std::vector<discord::Request> &, const std::string &)
{
    guild_id_ = g;
    channel_id_ = c;
}
bool Chat::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &,
                  std::vector<discord::Request> &)
{
    return true;
}
void Chat::draw(const discord::Snapshot &, DrawList &) const { ++g_chat_drawn; }
std::string Chat::newest_seen(const discord::Snapshot &) const { return g_newest; }

void VoiceRoom::open(const std::string &channel_id)
{
    channel_ = channel_id;
    g_voice_opened = channel_id;
}
bool VoiceRoom::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &,
                       std::vector<discord::Request> &)
{
    return true;
}
void VoiceRoom::draw(const discord::Snapshot &, DrawList &) const { ++g_voice_drawn; }

int g_tried = -1; // the theme being looked at, not kept
void ThemePicker::open(int) { open_ = true; }
bool ThemePicker::update(const hui::InputFrame &input, float, bool, hui::ui::Feedback &)
{
    open_ = !input.is_pressed(hui::Action::confirm) && !input.is_pressed(hui::Action::back);
    return input.is_pressed(hui::Action::confirm);
}
int ThemePicker::chosen() const { return 5; }
void ThemePicker::draw(DrawList &, const Ink &, int, const char *title, const char *) const { g_drawn_texts.emplace_back(title); }
PreviewView ThemePicker::view() const { return {}; }
void ThemePicker::draw_swatch(DrawList &, int, const Rect &) {}
void SettingsScreen::open_at(int section, const char *id, bool linked) { g_setting = std::to_string(section) + id + (linked ? "" : " own"); }
std::optional<std::string> setting_value(const discord::Snapshot &, int, const char *id)
{
    if (!std::strncmp(id, "b", 1)) // no Bluetooth here
        return std::nullopt;
    return "On";
}
void section_icon(DrawList &, int, float, float, Color) {}
void toggle(DrawList &, float, float, bool) {}
void scene(DrawList &, const Ink &, discord::ArtIndex, const Rect &, float, const std::string &) {}
void art_circle(DrawList &, const Ink &, discord::ArtIndex, const std::string &, float, float, float, const std::string &) {}
void speaking_bars(DrawList &, float, float, float, Color) {}
void mic(DrawList &, float, float, float, Color) {}
void broadcast(DrawList &, float, float, float, Color) {}
void hang_up(DrawList &, float, float, float, Color) {}
void headphones(DrawList &, float, float, float, Color, bool) {}
int ThemePicker::worn(int saved, bool, float) { return g_tried < 0 ? saved : g_tried; }
SettingsScreen::SettingsScreen(const Ink &ink) : ink_(ink) {}
void SettingsScreen::open() { ++g_settings_opens; }
std::optional<PreviewView> SettingsScreen::preview() const { return std::nullopt; }
struct ThemePreview::Stage {};
ThemePreview::ThemePreview(const Ink &ink) : ink_(ink) {}
ThemePreview::~ThemePreview() = default;
void ThemePreview::update(const std::optional<PreviewView> &, float) {}
void ThemePreview::draw(const PreviewView &, DrawList &) const { (void)ink_; } // clang: an unused private field
bool SettingsScreen::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &,
                            std::vector<discord::Request> &requests, hui::Settings &, bool &)
{
    if (std::exchange(g_settings_ask, false)) confirm_ = Confirm::quit;
    g_settings_asking = confirm_ != Confirm::none;
    setup_ = std::exchange(g_settings_setup, false);
    pages_ = static_cast<Pages>(std::exchange(g_settings_pages, 0));
    system_check_ = std::exchange(g_settings_system_check, false);
    update_dialog_ = std::exchange(g_settings_update, false);
    if (g_settings_request)
    {
        discord::Request request;
        request.kind = *g_settings_request;
        requests.push_back(request);
        g_settings_request.reset();
    }
    return !std::exchange(g_settings_back, false);
}
void SettingsScreen::draw(const discord::Snapshot &, const hui::Settings &, DrawList &) const { ++g_settings_drawn; }
} // namespace screens

int main()
{
    hui::gfx::Font dummy_font;
    {
        // The PS menu opened with the stick held to the right: nothing moves behind it.
        hui::InputTracker tracker;
        hui::PadSample stick;
        stick.connected = true;
        stick.left_x = 255;
        assert(tracker.update({&stick, 1}, 0).nav == hui::Direction::right);
        stick.buttons = hui::pad_bits::kIntercepted;
        assert(tracker.update({&stick, 1}, 1000000).nav == hui::Direction::none);
        assert(tracker.update({}, 2000000).nav == hui::Direction::none);
    }
    {
        // Triangle is Reload in the PS5's browser and Quit on the page behind it: pressed there, or still held
        // when the browser closes, it is no press here. The next one is.
        hui::InputTracker tracker;
        hui::PadSample pad;
        pad.connected = true;
        assert(!tracker.update({&pad, 1}, 0).pressed);
        for (const std::uint32_t button : {hui::pad_bits::kTriangle, hui::pad_bits::kCross, hui::pad_bits::kCircle})
        {
            pad.buttons = button | hui::pad_bits::kIntercepted;
            assert(!tracker.update({&pad, 1}, 16000).pressed);
            pad.buttons = button;
            for (int i = 0; i < 3; ++i)
            {
                const auto frame = tracker.update({&pad, 1}, 32000);
                assert(!frame.pressed && !frame.held);
            }
            pad.buttons = 0;
            assert(!tracker.update({&pad, 1}, 48000).pressed);
            pad.buttons = button;
            assert(tracker.update({&pad, 1}, 64000).pressed);
            pad.buttons = 0;
            assert(!tracker.update({&pad, 1}, 80000).pressed);
        }
    }
    hui::ui::Fonts fonts;
    fonts.regular.font = fonts.semibold.font = fonts.display.font = &dummy_font;
    hui::app::ArtSet art;
    hui::app::Telemetry telemetry;
    hui::Settings settings;
    discord::Snapshot snapshot;
    snapshot.connection = discord::Connection::ready;
    const discord::Health all_ok = discord::parse_health(R"({
        "running": false, "finished_ms": 123,
        "checks": [{"id": "network", "status": "ok", "detail": "Discord is reachable."}]
    })");
    assert(all_ok.valid && !discord::checks_running(all_ok) && !discord::blocks(all_ok) && !discord::warns(all_ok));
    snapshot.health = all_ok;
    snapshot.prefs.overlay = true;
    snapshot.overlay_state = "stopped";
    snapshot.me.id = "me";

    std::vector<discord::Request> submitted;
    std::function<void(const discord::Request &)> submit = [&](const discord::Request &r) {
        submitted.push_back(r);
        // The client marks a queued rerun running in its next snapshot; mirror that here.
        if (r.kind == discord::Request::Kind::recheck_health)
            snapshot.health.running = true;
    };
    hui::app::Context context{fonts, snapshot, art, submit, telemetry, settings};
    hui::app::Feedback feedback;
    hui::app::Frame frame;

    auto make_app = [&] {
        auto registry = hui::app::concept_registry();
        assert(!registry.empty());
        auto app = registry[0](context);
        app->enter();
        return app;
    };
    // Past the moment after Home first appeared, when confirm is ignored.
    auto settle = [&](hui::app::Concept &app) {
        app.update({}, 0.016f, feedback);
        app.update({}, 1.0f, feedback);
    };
    auto draw_app = [&](const hui::app::Concept &app) {
        g_confirm_titles.clear();
        g_busy_titles.clear();
        g_busy_notes.clear();
        g_drawn_texts.clear();
        g_voice_drawn = 0;
        g_choice_drawn = 0;
        g_sign_in_drawn = g_waiting_drawn = g_home_drawn = 0;
        g_server_drawn = g_chat_drawn = g_settings_drawn = 0;
        frame.reset();
        app.draw(frame);
    };
    auto has_text = [&](const char *needle) {
        return std::any_of(g_drawn_texts.begin(), g_drawn_texts.end(),
                           [&](const std::string &s) { return s == needle; });
    };
    hui::InputFrame confirm, right, back;
    confirm.pressed = hui::action_bit(hui::Action::confirm);
    right.nav = hui::Direction::right;
    back.pressed = hui::action_bit(hui::Action::back);
    auto acknowledge = [&](hui::app::Concept &app) {
        app.update(right, 0.016f, feedback);
        app.update(confirm, 0.016f, feedback);
    };

    {
        const auto saved = snapshot;
        snapshot.voice = {};
        auto &d = snapshot.voice.rp_dummy;
        d.loaded = d.exists = d.activated = d.in_front = true;
        d.remote_play = "on";
        d.id = "00000001";
        for (auto connection : {discord::Connection::signing_in, discord::Connection::ready})
        {
            snapshot.connection = connection;
            auto app = make_app();
            app->update(confirm, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("Pair this PS5") && !has_text("System check") && !g_home_drawn && !g_sign_in_drawn);
            app->update(back, 0.016f, feedback);
            assert(context.close_requested && submitted.empty());
            context.close_requested = false;
        }
        d.in_front = false;
        d.restart_needed = true;
        auto app = make_app();
        hui::InputFrame menu;
        menu.pressed = hui::action_bit(hui::Action::menu);
        app->update(menu, 0.016f, feedback);
        g_settings_setup = true;
        app->update(confirm, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Restart your PS5") && settings.golive_restart);
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(g_settings_drawn == 1 && submitted.empty());
        app = make_app(); // same boot
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(g_home_drawn && settings.golive_restart);
        d.restart_needed = false;
        d.remote_play.clear();
        app = make_app();
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Turn on Remote Play") && has_text("Settings > System > Remote Play") &&
               has_text("Enable Remote Play") && has_text("dcord-live-dummy"));
        assert(has_text("Setup continues automatically when Remote Play is on."));
        assert(submitted.empty());
        d.remote_play = "off";
        app->update({}, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::remoteplay_enable);
        draw_app(*app);
        assert(has_text("Turning on Remote Play…"));
        submitted.clear();
        snapshot.remoteplay_enabling = true;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Turning on Remote Play…") && !has_text("Turn on Remote Play"));
        snapshot.remoteplay_enabling = false;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Turn on Remote Play") && submitted.empty());
        d.remote_play = "on";
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Switch users") && !settings.golive_restart);
        app->update(back, 0.016f, feedback);
        app = make_app();
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(g_home_drawn && submitted.empty());
        snapshot = saved;
    }

    // Manual diagnostics uses Settings ownership, without acknowledging startup checks.
    for (int exit = 0; exit < 12; ++exit)
    {
        const auto saved = snapshot;
        snapshot.voice = {};
        snapshot.prefs.overlay = false;
        auto app = make_app();
        hui::InputFrame menu;
        menu.pressed = hui::action_bit(hui::Action::menu);
        app->update(menu, 0.016f, feedback);
        const int opens = g_settings_opens;
        submitted.clear();
        g_settings_system_check = true;
        app->update(confirm, 0.016f, feedback);
        app->update({}, 1.0f, feedback); // ready must not autoexit, even after .3 seconds
        draw_app(*app);
        assert(has_text("System check") && submitted.empty());
        assert(std::find(g_hints.begin(), g_hints.end(), "Back") != g_hints.end());
        if (exit == 0 || exit == 1)
        {
            if (exit == 1)
            {
                snapshot.health.checks[0].status = discord::HealthStatus::block;
                app->update(right, 0.016f, feedback);
                app->update(confirm, 0.016f, feedback); // blocked Continue cannot escape
                draw_app(*app);
                assert(has_text("System check") && g_settings_drawn == 0);
                assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
                submitted.clear();
            }
            app->update(exit == 0 ? confirm : back, 0.016f, feedback);
            draw_app(*app);
            assert(g_settings_drawn == 1 && g_settings_opens == opens && submitted.empty());
            snapshot.health = all_ok;
            snapshot.connection = discord::Connection::signing_in;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check")); // manual Continue never acknowledges sign-in
        }
        else if (exit == 2)
        {
            discord::Call ring;
            ring.channel_id = "incoming";
            ring.ringing = {snapshot.me.id};
            snapshot.calls = {ring};
            g_incoming_drawn = 0;
            draw_app(*app);
            assert(g_incoming_drawn == 1);
            const auto joining = [&](float dt) {
                app->update({}, dt, feedback);
                g_busy_titles.clear();
                draw_app(*app);
                return !g_busy_titles.empty();
            };
            app->update(confirm, 0.016f, feedback);
            assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_answer);
            assert(joining(2.0f)); // the call is on: wait for the core, however late it shows the join
            snapshot.calls.clear();
            assert(!joining(0.016f)); // the caller hung up first: the core refused, nothing to wait for
            submitted.clear();
            snapshot.calls = {ring}; // they call again
            app->update(confirm, 0.016f, feedback);
            assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_answer);
            snapshot.calls.clear();
            snapshot.voice.channel_id = "incoming";
            snapshot.voice.state = discord::VoiceState::connected;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(g_voice_drawn == 1);
            snapshot.voice = {};
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(g_settings_drawn == 1);
        }
        else if (exit == 3 || exit == 4 || exit == 11)
        {
            snapshot.connection = discord::Connection::reconnecting;
            if (exit == 11)
            {
                snapshot.connection = discord::Connection::starting;
                snapshot.health.checks[0].status = discord::HealthStatus::block;
            }
            else
                snapshot.core_error = "Core disappeared.";
            app->update({}, 0.016f, feedback);
            app->update(back, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check") && !g_confirm_titles.empty());
            assert(std::find(g_hints.begin(), g_hints.end(), "Quit") != g_hints.end());
            snapshot.core_error.clear();
            snapshot.health = all_ok;
            snapshot.connection = discord::Connection::ready;
            if (exit == 4) ++snapshot.account;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(!has_text("System check"));
            assert(exit == 4 ? g_home_drawn == 1 : g_settings_drawn == 1);
        }
        else if (exit == 8)
        {
            snapshot.connection = discord::Connection::reconnecting;
            app->update({}, 0.016f, feedback);
            app->update(back, 0.016f, feedback);
            draw_app(*app);
            assert(g_settings_drawn == 1 && submitted.empty());
        }
        else if (exit == 9)
        {
            discord::Notice notice;
            notice.seq = 1;
            notice.channel_id = "banner-chat";
            snapshot.notices = {notice};
            app->update({}, 0.016f, feedback);
            hui::InputFrame touch;
            touch.pressed = hui::action_bit(hui::Action::touch);
            app->update(touch, 0.016f, feedback);
            draw_app(*app);
            assert(g_chat_drawn == 1 && !has_text("System check"));
        }
        else if (exit == 10)
        {
            snapshot.update.state = "available";
            snapshot.update.version = "9.9.9";
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("A new version is available") && has_text("System check"));
            app->update(back, 0.016f, feedback); // dismiss update, not diagnostics
            draw_app(*app);
            assert(has_text("System check") && !has_text("A new version is available"));
        }
        else
        {
            if (exit == 5) ++snapshot.account;
            else snapshot.connection = exit == 6 ? discord::Connection::starting : discord::Connection::signing_in;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(exit == 7 ? has_text("System check") : !has_text("System check"));
            if (exit == 5) assert(g_home_drawn == 1);
            if (exit == 6) assert(g_waiting_drawn == 1);
        }
        snapshot = saved;
    }

    // Cold launch and normal transitions never turn missing health into a takeover.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_waiting_drawn == 1);
        for (const char *note : {"Starting the new Dcord core.", "Back to sign-in in a moment.",
                                 "Restarting the Dcord core.", ""})
        {
            snapshot.status_message = note;
            snapshot.waiting_title = note[0] == 'B' ? "Signing out…" : "Updating…";
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(!has_text("System check"));
            snapshot.connection = discord::Connection::reconnecting;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(!has_text("System check"));
            snapshot.connection = discord::Connection::starting;
        }
        snapshot = saved;
    }

    // Sign-in focuses Continue when checks pass. Recheck disables it that same frame.
    {
        snapshot.connection = discord::Connection::signing_in;
        auto app = make_app();
        submitted.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check") && has_text("Everything is ready."));
        assert(has_text("Dcord core") && has_text("Discord is reachable."));
        assert(has_text("Check again") && has_text("Continue"));
        assert(g_sign_in_drawn == 0 && g_waiting_drawn == 0 && g_home_drawn == 0);
        // Circle asks to quit, as on Home; Circle again keeps the check screen.
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "Quit Dcord?") == 1);
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(g_confirm_titles.empty() && has_text("System check") && submitted.empty());
        app->update(back, 0.016f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);
        submitted.clear();
        hui::InputFrame left;
        left.nav = hui::Direction::left;
        app->update(left, 0.016f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
        assert(snapshot.health.running);
        draw_app(*app);
        assert(has_text("System check") && has_text("Making sure everything is ready."));
        // No worker response yet: Right+Confirm must not bypass the pending rerun.
        acknowledge(*app);
        assert(submitted.size() == 2 && submitted.back().kind == discord::Request::Kind::recheck_health);
        draw_app(*app);
        assert(has_text("System check") && g_sign_in_drawn == 0);
        snapshot.health = all_ok;
        submitted.clear();
        // A press on the frame the checks pass was aimed at Check again: rerun, not Continue.
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
        submitted.clear();
        snapshot.health = all_ok;
        app->update(hui::InputFrame{}, 0.016f, feedback); // passed checks focus Continue automatically
        app->update(confirm, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1 && submitted.empty());

        // Acknowledgement survives connection and account changes within this app run.
        snapshot.connection = discord::Connection::ready;
        app->update(hui::InputFrame{}, 0.016f, feedback);
        ++snapshot.account;
        snapshot.connection = discord::Connection::signing_in;
        app->update(hui::InputFrame{}, 1.0f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1);

        // A new block must reopen even after acknowledgement, and cannot be continued past.
        snapshot.health.checks.push_back({"clock", discord::HealthStatus::block, "Set the PS5 date and time.", ""});
        app->update(hui::InputFrame{}, 0.016f, feedback);
        acknowledge(*app);
        draw_app(*app);
        assert(has_text("System check") && has_text("Fix the items below to continue."));
        assert(has_text("Set the PS5 date and time.") && g_sign_in_drawn == 0);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
        submitted.clear();
        snapshot.health = all_ok;
        app->update(hui::InputFrame{}, 0.5f, feedback); // leaves once the block stays gone
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1);

        // A fresh app run needs its own acknowledgement.
        auto fresh_app = make_app();
        fresh_app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*fresh_app);
        assert(has_text("System check") && g_sign_in_drawn == 0);
    }

    // Envelope validity, per-row progress, and blocks each prevent Continue.
    for (int pending = 0; pending < 3; ++pending)
    {
        snapshot.health = all_ok;
        if (pending == 0)
            snapshot.health.valid = false;
        else if (pending == 1)
            snapshot.health.checks[0].status = discord::HealthStatus::running;
        else
            snapshot.health.checks[0].status = discord::HealthStatus::block;
        auto app = make_app();
        submitted.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        acknowledge(*app);
        draw_app(*app);
        assert(has_text("System check") && g_sign_in_drawn == 0);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
        submitted.clear();
        snapshot.health = all_ok;
        acknowledge(*app);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1 && submitted.empty());
    }

    // A finished warning does not block sign-in, nor produce an existing-session toast here.
    {
        snapshot.health = all_ok;
        snapshot.health.checks[0] = {"storage", discord::HealthStatus::warn, "Sign-in cannot be saved.", ""};
        auto app = make_app();
        submitted.clear();
        g_toasts.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check") && has_text("Some features may not work."));
        assert(g_sign_in_drawn == 0 && g_toasts.empty());
        acknowledge(*app);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1);
        assert(submitted.empty() && g_toasts.empty());
    }

    // Existing sessions skip checks when healthy. Blocks gate every non-ready state.
    for (auto connection : {discord::Connection::connecting, discord::Connection::ready,
                            discord::Connection::reconnecting})
    {
        snapshot.connection = connection;
        snapshot.health = all_ok;
        auto app = make_app();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 0);
        assert(g_waiting_drawn == (connection == discord::Connection::connecting ? 1 : 0));
        assert(g_home_drawn == (connection == discord::Connection::connecting ? 0 : 1));
        snapshot.health.checks[0].status = discord::HealthStatus::block;
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        // This app never saw ready, so even "reconnecting" may hide a first-connect block.
        assert(has_text("System check") == (connection != discord::Connection::ready));
        if (connection != discord::Connection::ready)
            assert(g_waiting_drawn == 0 && g_home_drawn == 0);
        snapshot.health.valid = false; // invalid envelopes alone never take over, even with retained block rows
        app->update({}, 0.5f, feedback); // the screen leaves once it has had no reason to stay
        draw_app(*app);
        assert(!has_text("System check"));
    }

    // After ready, a reconnect keeps its own card over a block left from startup.
    {
        const auto saved = snapshot;
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.health.checks[0].status = discord::HealthStatus::block;
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check"));
        // A new account must reach ready itself, even if it shows up already reconnecting.
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.016f, feedback);
        ++snapshot.account;
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check"));
        snapshot.connection = discord::Connection::connecting; // a new connect counts again
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check"));

        // The Quit card closes with the screen that owns its input.
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "Quit Dcord?") == 1);
        snapshot.health = all_ok;
        app->update({}, 0.5f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_confirm_titles.empty());

        // Quit opened on Home closes when the Reconnecting card takes the input.
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.5f, feedback);
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "Quit Dcord?") == 1);
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(g_confirm_titles.empty());
        snapshot = saved;
    }

    // Startup failures retain the actual port error, even if health itself answers.
    snapshot.health = all_ok;
    snapshot.connection = discord::Connection::starting;
    snapshot.core_error = "Could not start Dcord core: port 9041 is already in use.";
    {
        auto app = make_app();
        submitted.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        acknowledge(*app);
        draw_app(*app);
        assert(has_text("System check") && has_text(snapshot.core_error.c_str()));
        assert(has_text("Dcord core") && g_waiting_drawn == 0);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::recheck_health);
        snapshot.health = all_ok;
        submitted.clear();
        snapshot.core_error.clear();
        snapshot.status_message = "Starting the Dcord core...";
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check")); // a cleared error may come back in the next publish
        app->update(hui::InputFrame{}, 0.5f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_waiting_drawn == 1 && g_sign_in_drawn == 0);
    }
    snapshot.status_message.clear();

    // Never over a signed-in session; once it drops, an error takes over and closes Quit.
    {
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        auto app = make_app();
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("Quit Dcord?") || !g_confirm_titles.empty());
        snapshot.core_error = "Core key: permission denied";
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check")); // ready: the error cannot be current
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(has_text("System check") && has_text(snapshot.core_error.c_str()));
        assert(g_confirm_titles.empty());
        snapshot.core_error.clear();
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.5f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_confirm_titles.empty());
    }

    // Leaving sign-in without Continue clears its requirement, across account changes too.
    for (bool switch_account : {false, true})
    {
        snapshot.connection = discord::Connection::signing_in;
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        if (switch_account)
            ++snapshot.account;
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check"));
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check"));
    }

    // A theme that was only being looked at does not follow to another account's sign-in.
    {
        const auto saved = snapshot;
        snapshot.connection = discord::Connection::ready;
        snapshot.prefs_loaded = true;
        snapshot.prefs.theme = 2;
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        screens::g_tried = 5;
        app->update({}, 0.016f, feedback);
        assert(screens::style::theme_id() == 5);
        screens::g_tried = -1;
        ++snapshot.account;
        snapshot.prefs_loaded = false;
        app->update({}, 0.016f, feedback);
        assert(screens::style::theme_id() == 2);
        screens::style::set_theme(0);
        const unsigned account = snapshot.account;
        snapshot = saved;
        snapshot.account = account;
    }

    // Return only to screens that still exist, including calls ended behind SystemCheck.
    for (int page = 0; page < 4; ++page)
        for (bool survives : {false, true})
        {
            const auto saved = snapshot;
            snapshot.connection = discord::Connection::ready;
            snapshot.health = all_ok;
            snapshot.guilds.clear();
            discord::Guild guild;
            guild.id = "guild1";
            snapshot.guilds.push_back(guild);
            discord::Conversation dm;
            dm.channel_id = "dm1";
            snapshot.recent = {dm};
            auto app = make_app();
            if (page == 0)
            {
                snapshot.voice.state = discord::VoiceState::connected;
                snapshot.voice.channel_id = "call1";
                hui::InputFrame west;
                west.pressed = hui::action_bit(hui::Action::west);
                app->update(west, 0.016f, feedback);
            }
            else if (page == 1)
            {
                hui::InputFrame menu;
                menu.pressed = hui::action_bit(hui::Action::menu);
                app->update(menu, 0.016f, feedback);
            }
            else
            {
                g_home_next_open = page == 2 ? screens::HomeOpen{"guild1", "", "", false}
                                            : screens::HomeOpen{"", "dm1", "", false};
                app->update({}, 0.016f, feedback);
            }
            snapshot.core_error = "Core key: permission denied";
            snapshot.connection = discord::Connection::reconnecting;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check"));
            if (!survives)
            {
                snapshot.voice = {};
                snapshot.guilds.clear();
                snapshot.recent.clear();
            }
            snapshot.core_error.clear();
            snapshot.connection = discord::Connection::ready;
            app->update({}, 0.5f, feedback);
            draw_app(*app);
            assert(!has_text("System check"));
            if (page == 1)
                assert(g_settings_drawn == 1); // settings remains a valid route
            else if (!survives)
                assert(g_home_drawn == 1 && g_voice_drawn == 0 && g_server_drawn == 0 && g_chat_drawn == 0);
            else
                assert((page == 0 ? g_voice_drawn : page == 2 ? g_server_drawn : g_chat_drawn) == 1);
            snapshot = saved;
        }

    // Prefer a later warning detail; all-empty details fall back to the screen's row title.
    for (bool later_detail : {false, true})
    {
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.health.checks.push_back({"storage", discord::HealthStatus::warn, "", ""});
        if (later_detail)
            snapshot.health.checks.push_back({"clock", discord::HealthStatus::warn, "Check the date and time.", ""});
        auto app = make_app();
        g_toasts.clear();
        app->update({}, 0.016f, feedback);
        assert(g_toasts.size() == 1);
        assert(g_toasts[0].body == (later_detail ? "Check the date and time." : "Saving sign-in"));
    }

    // Warning-only existing sessions toast the first warning once per app run.
    for (auto connection : {discord::Connection::connecting, discord::Connection::ready})
    {
        snapshot.connection = connection;
        snapshot.health = all_ok;
        snapshot.health.checks.push_back({"storage", discord::HealthStatus::warn, "Sign-in cannot be saved.", ""});
        snapshot.health.checks.push_back({"clock", discord::HealthStatus::warn, "Check the date and time.", ""});
        auto app = make_app();
        g_toasts.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check"));
        assert(g_toasts.size() == 1);
        assert(g_toasts[0].kind == hui::ui::StatusKind::warning && g_toasts[0].seconds == 7.0f);
        assert(g_toasts[0].title == "Something may not work right.");
        assert(g_toasts[0].body == "Sign-in cannot be saved.");
        assert(has_text("Something may not work right.") && has_text("Sign-in cannot be saved."));
        snapshot.connection = discord::Connection::ready;
        snapshot.update.state = "available";
        app->update(hui::InputFrame{}, 0.016f, feedback);
        app->update(back, 0.016f, feedback);
        snapshot.update = {};
        ++snapshot.account;
        snapshot.connection = discord::Connection::connecting;
        snapshot.health.checks[1].detail = "A changed warning.";
        for (int i = 0; i < 3; ++i)
            app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(g_toasts.size() == 1);
    }
    snapshot.health = all_ok;

    // Signed-in startup advances frame by frame: transient overlay/BT states stay quiet.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.prefs.speaker = snapshot.prefs.microphone = 1;
        snapshot.overlay_state = "stopped";
        auto app = make_app();
        auto check_app = make_app();
        g_toasts.clear();
        auto frames = [&](int count) {
            for (int i = 0; i < count; ++i)
            {
                app->update({}, 0.25f, feedback);
                draw_app(*app);
                assert(!has_text("System check") && g_toasts.empty());
                // Observe the same frame's rows too, without changing the signed-in app's route.
                snapshot.connection = discord::Connection::signing_in;
                check_app->update({}, 0.25f, feedback);
                draw_app(*check_app);
                assert(has_text("Everything is ready.") && g_toasts.empty());
                snapshot.connection = discord::Connection::ready;
            }
        };
        frames(48); // settings not loaded: even a long initial unknown cannot start a timer
        snapshot.prefs_loaded = true;
        frames(24); // stopped for six seconds
        snapshot.overlay_state = "starting";
        frames(8);
        snapshot.overlay_state = "running";
        snapshot.overlay_relay = true;
        frames(4);
        snapshot.prefs.speaker = snapshot.prefs.microphone = 3;
        snapshot.voice.speaker.fallback = snapshot.voice.microphone.fallback = true;
        snapshot.bt.state = "connecting";
        frames(64); // connecting for sixteen seconds never settles as a failure
        snapshot.bt.state = "connected";
        snapshot.bt.name = "Headset";
        snapshot.voice.speaker.fallback = snapshot.voice.microphone.fallback = false;
        frames(4);
        snapshot.connection = discord::Connection::signing_in;
        app->update({}, 0.0f, feedback);
        draw_app(*app);
        assert(has_text("Everything is ready.") && g_toasts.empty());
        snapshot = saved;
    }

    // Every overlay/headset problem earns ten seconds after settings finish loading.
    for (int problem = 0; problem < 3; ++problem)
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.prefs_loaded = true;
        snapshot.prefs.speaker = 1;
        snapshot.overlay_state = problem == 0 ? "stopped" : "running";
        if (problem == 2)
        {
            snapshot.overlay_relay = true;
            snapshot.prefs.microphone = 4;
            snapshot.voice.microphone.fallback = true;
        }
        const char *detail = problem == 0 ? "Call audio in games needs the overlay. Load it in Settings > Overlay and menus."
                             : problem == 1 ? "Call audio in games is unavailable. Reload the overlay in Settings."
                                            : "Your USB audio device is not connected. Reconnect it or choose another device.";
        snapshot.prefs_loaded = false; // no console user yet: the core serves default settings
        auto app = make_app();
        g_toasts.clear();
        for (int i = 0; i < 260; ++i)
        {
            app->update({}, 0.25f, feedback);
            draw_app(*app);
            assert(!has_text(detail) && g_toasts.empty());
        }
        snapshot.connection = discord::Connection::signing_in;
        snapshot.prefs_loaded = true;
        app->update({}, 0.0f, feedback);
        for (int i = 0; i < 40; ++i)
        {
            app->update({}, 0.25f, feedback);
            draw_app(*app);
            assert(has_text(detail) == (i == 39));
            assert(g_toasts.empty());
        }
        assert(has_text("Some features may not work.") && has_text("Continue"));
        acknowledge(*app);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1); // warnings never gate Continue
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty()); // overlay/headset do not consume the one-per-run toast
        snapshot.health.checks.push_back({"voice", discord::HealthStatus::warn, "Call audio could not start. Restart Dcord.", "restart"});
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1 && g_toasts[0].body == "Call audio could not start. Restart Dcord.");
        snapshot = saved;
    }

    for (int method : {0, 1})
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.prefs_loaded = true;
        snapshot.prefs.golive_method = method;
        snapshot.voice.encoder = "failed";
        snapshot.voice.encoder_present = true;
        snapshot.voice.encoder_failed = true;
        const auto detail = discord::golive_problem(snapshot);
        auto app = make_app();
        g_toasts.clear();
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty());
        snapshot.connection = discord::Connection::signing_in;
        app->update({}, 0.0f, feedback);
        draw_app(*app);
        assert(has_text("Go Live") && has_text(detail.c_str()));
        assert(has_text("Some features may not work.") && has_text("Continue"));
        {
            // The guide opens from here before sign-in, and Back returns here.
            assert(has_text("Set up Remote Play"));
            submitted.clear();
            snapshot.voice.rp_dummy.loaded = true;
            app->update({}, 1.0f, feedback); // confirm is ignored just after Home appeared
            app->update(right, 0.016f, feedback);
            app->update(confirm, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("Create a local user") && !has_text("System check"));
            assert(has_text("Go Live can't use this PS5's encoder, so it streams through Remote Play as a second local user."));
            app->update(back, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check") && submitted.empty() && !g_sign_in_drawn);
            // Set up meanwhile: the button leaves, and a press aimed at it does nothing.
            const auto unset = snapshot.voice;
            auto &d = snapshot.voice.rp_dummy;
            d.exists = d.activated = d.paired = true;
            d.remote_play = "on";
            d.id = snapshot.voice.rp_use = "00000200";
            app->update(confirm, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check") && !has_text("Set up Remote Play") && submitted.empty());
            snapshot.voice = unset;
            // One refusal offers the guide too, without waiting for a second.
            snapshot.voice.encoder = "refused";
            snapshot.voice.encoder_failed = false;
            app->update({}, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("Set up Remote Play"));
            snapshot.voice = unset;
            // The same when the checks start again under it.
            app->update(right, 0.016f, feedback);
            snapshot.health.running = true;
            snapshot.health.checks[0].status = discord::HealthStatus::running;
            app->update(confirm, 0.016f, feedback);
            assert(submitted.empty());
            // Right and Cross on the frame the checks pass open nothing.
            snapshot.health = all_ok;
            hui::InputFrame both = right;
            both.pressed = confirm.pressed;
            app->update(both, 0.016f, feedback);
            draw_app(*app);
            assert(has_text("System check") && !has_text("Create a local user"));
            submitted.clear();
            snapshot.health = all_ok; // the result of the check that press started
            app->update({}, 0.016f, feedback);
        }
        app->update(confirm, 0.016f, feedback); // Continue is focused again
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1);
        snapshot.connection = discord::Connection::ready;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty());
        snapshot.health.checks.push_back({"voice", discord::HealthStatus::warn, "Call audio could not start. Restart Dcord.", "restart"});
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1 && g_toasts[0].body == "Call audio could not start. Restart Dcord.");
        snapshot = saved;
    }

    // Missing routes need the same uninterrupted problem; unknown/account changes reset time.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::signing_in;
        snapshot.health = all_ok;
        snapshot.prefs_loaded = true;
        snapshot.prefs.microphone = 3;
        snapshot.voice.microphone.fallback = true;
        snapshot.bt.state = "off";
        auto app = make_app();
        g_toasts.clear();
        app->update({}, 0.0f, feedback);
        auto wait = [&](int seconds) {
            for (int i = 0; i < seconds * 4; ++i)
                app->update({}, 0.25f, feedback);
        };
        wait(6);
        snapshot.prefs.microphone = 4; // a different raw problem restarts the timer
        app->update({}, 0.0f, feedback);
        wait(6);
        draw_app(*app);
        assert(has_text("Everything is ready."));
        snapshot.prefs_loaded = false; // omission also breaks continuity
        app->update({}, 0.0f, feedback);
        snapshot.prefs_loaded = true;
        app->update({}, 0.0f, feedback);
        wait(6);
        ++snapshot.account;
        app->update({}, 0.0f, feedback);
        wait(6);
        draw_app(*app);
        assert(has_text("Everything is ready."));
        wait(4);
        draw_app(*app);
        assert(has_text("Your USB audio device is not connected. Reconnect it or choose another device."));
        assert(g_toasts.empty());
        snapshot = saved;
    }

    // Voice and app output failures count toward the existing one-per-run warning toast.
    for (bool sound : {false, true})
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        const char *detail = sound ? "Sound in Dcord is unavailable. Restart Dcord."
                                   : "Call audio could not start. Restart Dcord.";
        if (sound)
            snapshot.audio_output_startup = discord::AudioOutputStartup::failed;
        else
            snapshot.health.checks.push_back({"voice", discord::HealthStatus::warn, detail, "restart"});
        auto app = make_app();
        g_toasts.clear();
        for (int i = 0; i < 3; ++i)
            app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1 && g_toasts[0].body == detail);
        ++snapshot.account;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1);
        snapshot = saved;
    }

    // The microphone is cleaned: said once for each user, in the first call in which it really happens.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.prefs_loaded = true;
        snapshot.prefs.user = 7;
        snapshot.prefs.noise_removal = true;
        snapshot.prefs.echo_removal = true;
        snapshot.prefs.cleaning_notice = false;
        auto app = make_app();
        g_toasts.clear();
        app->update({}, 0.25f, feedback); // no call
        snapshot.voice.state = discord::VoiceState::connected;
        snapshot.voice.channel_id = "call";
        app->update({}, 0.25f, feedback); // not cleaned yet
        snapshot.voice.noise_removal_state = "off"; // given up
        app->update({}, 0.25f, feedback);
        const auto told = [&] {
            return std::count_if(submitted.begin(), submitted.end(), [](const discord::Request &r) {
                return r.kind == discord::Request::Kind::set_pref && r.content == "cleaning_notice" && r.value == 1;
            });
        };
        assert(g_toasts.empty() && !told());
        snapshot.voice.noise_removal_state = "on";
        snapshot.in_background = true; // behind the PS5 home screen nobody would see it
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty() && !told());
        snapshot.in_background = false;
        snapshot.voice.echo_removal_state = "on";
        app->update({}, 0.25f, feedback);
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1 && g_toasts[0].title == "Noise and echo removal are on");
        assert(g_toasts[0].body == "These are still experimental. You can turn them off in Settings, under Voice.");
        assert(!told()); // the PS5 home screen may already be in front
        const int dismissed = g_toast_dismissals;
        snapshot.in_background = true;
        app->update({}, 0.25f, feedback);
        app->update({}, 4.0f, feedback);
        assert(g_toasts.size() == 1 && !told() && g_toast_dismissals == dismissed + 1);
        snapshot.in_background = false;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 2 && !told()); // so it comes once more
        snapshot.voice.rp_dummy.in_front = true; // the Go Live setup covers it
        app->update({}, 0.25f, feedback);
        app->update({}, 12.0f, feedback);
        assert(g_toasts.size() == 2 && !told() && g_toast_dismissals == dismissed + 2);
        snapshot.voice.rp_dummy.in_front = false;
        hui::InputFrame back;
        back.pressed = hui::action_bit(hui::Action::back);
        app->update(back, 0.25f, feedback);
        g_toast_waits = true; // three others are shown first
        app->update({}, 0.25f, feedback);
        app->update({}, 7.0f, feedback);
        assert(g_toasts.size() == 3 && !told());
        g_toast_waits = false;
        app->update({}, 1.0f, feedback);
        app->update({}, 1.0f, feedback);
        assert(!told());
        app->update({}, 0.25f, feedback);
        snapshot.in_background = true;
        app->update({}, 0.25f, feedback);
        snapshot.in_background = false;
        app->update({}, 4.0f, feedback);
        assert(g_toasts.size() == 3 && told() == 1 && g_toast_dismissals == dismissed + 2);
        snapshot.prefs.user = 8; // somebody else on this PS5; only one of them works: only that one is named
        snapshot.voice.noise_removal_state.clear();
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 4 && g_toasts[3].title == "Echo removal is on");
        snapshot.prefs.user = 9; // told before
        snapshot.prefs.cleaning_notice = true;
        const auto before = g_toasts.size();
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == before);
        g_toasts.clear();
        snapshot = saved;
    }

    // Mic failures toast once per call; mute, system mute and deafen suppress it.
    for (int muted = 0; muted < 3; ++muted)
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::ready;
        snapshot.health = all_ok;
        snapshot.voice.state = discord::VoiceState::connected;
        snapshot.voice.channel_id = "call";
        auto app = make_app();
        g_toasts.clear();
        snapshot.mic_input_failures = 2;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty());
        snapshot.voice.muted = muted == 0;
        snapshot.voice.system_mute = muted == 1;
        snapshot.voice.deafened = muted == 2;
        snapshot.mic_input_failures = 3;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.empty());
        snapshot.voice.muted = snapshot.voice.system_mute = snapshot.voice.deafened = false;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1 && g_toasts[0].title == "Microphone not working");
        assert(g_toasts[0].body == "Dcord could not open the microphone. Choose another input or restart Dcord.");
        snapshot.mic_input_failures = 0;
        app->update({}, 0.25f, feedback);
        snapshot.mic_input_failures = 9;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 1);
        snapshot.voice.channel_id = "other-call"; // active-to-active switches rearm
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 2 && g_toasts[1].title == "Microphone not working");
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 2);
        snapshot.mic_input_failures = 0; // a working call between two failing ones rearms the first
        snapshot.voice.channel_id = "call";
        app->update({}, 0.25f, feedback);
        snapshot.mic_input_failures = 3;
        snapshot.voice.channel_id = "other-call";
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 3);
        g_toasts.pop_back();
        ++snapshot.account;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 3);
        snapshot.voice.state = discord::VoiceState::idle;
        app->update({}, 0.25f, feedback);
        snapshot.voice.state = discord::VoiceState::connected;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 4 && g_toasts[3].title == "Microphone not working");
        snapshot.voice.state = discord::VoiceState::connecting; // the same call reconnects: no second toast
        app->update({}, 0.25f, feedback);
        snapshot.voice.state = discord::VoiceState::connected;
        app->update({}, 0.25f, feedback);
        assert(g_toasts.size() == 4);
        // The last call's count is still up while joining or after a failed call.
        for (const auto state : {discord::VoiceState::joining, discord::VoiceState::error})
        {
            snapshot.voice.state = state;
            snapshot.voice.channel_id = state == discord::VoiceState::error ? "" : "next-call";
            app->update({}, 0.25f, feedback);
            assert(g_toasts.size() == 4);
        }
        // A failed call may keep its channel; rejoining it is a new call.
        snapshot.voice.channel_id = "failed-call";
        for (const std::size_t toasts : {5u, 6u})
        {
            snapshot.voice.state = discord::VoiceState::connected;
            app->update({}, 0.25f, feedback);
            assert(g_toasts.size() == toasts);
            snapshot.voice.state = discord::VoiceState::error;
            app->update({}, 0.25f, feedback);
        }
        snapshot = saved;
    }

    // Rows read blocks, then warnings, then the rest in their usual order.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::signing_in;
        snapshot.health = all_ok;
        snapshot.health.checks.push_back({"voice", discord::HealthStatus::warn, "", ""});
        snapshot.health.checks.push_back({"clock", discord::HealthStatus::block, "", ""});
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        const auto at = [&](const std::string &title) {
            const auto found = std::find(g_drawn_texts.begin(), g_drawn_texts.end(), title);
            assert(found != g_drawn_texts.end());
            return found - g_drawn_texts.begin();
        };
        assert(at("Date and time") < at("Call audio") && at("Call audio") < at("Dcord core"));
        assert(at("Dcord core") < at("Internet and Discord"));
        snapshot = saved;
    }

    // Back on both QR and phone-approval screens requests a fresh Discord QR.
    for (bool scanned : {false, true})
    {
        snapshot.connection = discord::Connection::signing_in;
        snapshot.login_scanned = scanned;
        snapshot.login_browser = false;
        auto app = make_app();
        submitted.clear();
        app->update(hui::InputFrame{}, 0.016f, feedback);
        acknowledge(*app);
        draw_app(*app);
        assert(!has_text("System check") && g_sign_in_drawn == 1 && submitted.empty());
        hui::InputFrame back;
        back.pressed = hui::action_bit(hui::Action::back);
        app->update(back, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == (scanned ? discord::Request::Kind::qr_restart
                                                                     : discord::Request::Kind::link_login));
    }
    snapshot.login_scanned = false;
    {
        using Kind = discord::Request::Kind;
        const struct { bool browser; hui::Action press; int asked; } keys[] = {
            {false, hui::Action::confirm, static_cast<int>(Kind::link_login)},
            {false, hui::Action::west, static_cast<int>(Kind::qr_restart)},
            {false, hui::Action::back, static_cast<int>(Kind::link_login)},
            {true, hui::Action::confirm, static_cast<int>(Kind::browser_login)},
            {true, hui::Action::west, static_cast<int>(Kind::browser_cancel)},
            {true, hui::Action::back, static_cast<int>(Kind::browser_cancel)}};
        for (const auto &key : keys)
        {
            snapshot.login_browser = key.browser;
            auto app = make_app();
            app->update(hui::InputFrame{}, 0.016f, feedback);
            acknowledge(*app);
            submitted.clear();
            hui::InputFrame press;
            press.pressed = hui::action_bit(key.press);
            app->update(press, 0.016f, feedback);
            assert(submitted.size() == 1 && static_cast<int>(submitted[0].kind) == key.asked);
        }
        // Whose account: Cross keeps it, Square refuses, Back does nothing, and no browser opens.
        snapshot.login_link = snapshot.login_browser = false;
        snapshot.login_confirm = true;
        snapshot.login_name = "Nice Name";
        for (const auto &[button, asked] : {std::pair{hui::Action::confirm, static_cast<int>(Kind::login_keep)},
                                            std::pair{hui::Action::west, static_cast<int>(Kind::login_other)},
                                            std::pair{hui::Action::back, -1}})
        {
            auto app = make_app();
            app->update(hui::InputFrame{}, 0.016f, feedback);
            acknowledge(*app);
            submitted.clear();
            hui::InputFrame press;
            press.pressed = hui::action_bit(button);
            app->update(press, 0.016f, feedback);
            assert(submitted.empty()); // the question has only just come up
            app->update(hui::InputFrame{}, 1.0f, feedback);
            app->update(press, 0.016f, feedback);
            for (int i = 0; i < 200; ++i)
                app->update(hui::InputFrame{}, 0.016f, feedback);
            assert(submitted.size() == (asked < 0 ? 0u : 1u));
            assert(asked < 0 || (static_cast<int>(submitted[0].kind) == asked && submitted[0].content == "Nice Name"));
        }
        // Opened again after Dcord's own browser: straight to the question, no welcome or system check once more.
        const auto question = snapshot;
        for (const bool returning : {false, true})
        {
            snapshot.login_returning = returning;
            snapshot.prefs_loaded = true;
            snapshot.welcome = "new";
            snapshot.welcome_user = 7;
            auto app = make_app();
            app->update(hui::InputFrame{}, 0.016f, feedback);
            app->update(hui::InputFrame{}, 0.016f, feedback);
            draw_app(*app);
            assert((g_sign_in_drawn == 1) == returning);
            if (!returning)
                continue;
            snapshot.connection = discord::Connection::ready; // signed in; later someone who has to
            snapshot.login_confirm = false;
            auto later = make_app();
            later->update(hui::InputFrame{}, 0.016f, feedback);
            snapshot.connection = discord::Connection::signing_in;
            snapshot.login_returning = false; // the core's new sign-in
            snapshot.welcome.clear();
            later->update(hui::InputFrame{}, 0.016f, feedback);
            draw_app(*later);
            assert(has_text("System check"));
            snapshot = question;
        }
        snapshot = question;
        snapshot.login_confirm = false;
        snapshot.login_name.clear();
        // The choice comes first and nothing opens by itself. Then the browser waits for the core, once.
        snapshot.login_link = true;
        snapshot.login_link_ready = false;
        hui::InputFrame cross, circle, to_qr;
        cross.pressed = hui::action_bit(hui::Action::confirm);
        circle.pressed = hui::action_bit(hui::Action::back);
        to_qr.nav = hui::Direction::right;
        auto app = make_app();
        const auto wait = [&] {
            for (int i = 0; i < 300; ++i)
                app->update(hui::InputFrame{}, 0.016f, feedback);
        };
        const auto choice_up = [&] { draw_app(*app); return g_choice_drawn == 1 && g_sign_in_drawn == 0; };
        app->update(hui::InputFrame{}, 0.016f, feedback);
        acknowledge(*app);
        submitted.clear();
        wait();
        app->update(circle, 0.016f, feedback);
        assert(submitted.empty() && choice_up());
        app->update(cross, 0.016f, feedback);
        wait();
        assert(submitted.empty() && !choice_up()); // the core is not ready
        snapshot.login_link_ready = true;
        wait();
        wait();
        assert(submitted.size() == 1 && submitted[0].kind == Kind::link_browser);
        app->update(cross, 0.016f, feedback); // closed too soon: once more
        wait();
        assert(submitted.size() == 2 && submitted[1].kind == Kind::link_browser);
        app->update(circle, 0.016f, feedback);
        assert(choice_up() && submitted.size() == 2);
        app->update(to_qr, 0.016f, feedback);
        app->update(cross, 0.016f, feedback);
        assert(submitted.size() == 3 && submitted[2].kind == Kind::qr_login && choice_up());
        snapshot.login_link = snapshot.login_link_ready = false; // the QR code is up; Cross goes to the browser without another press
        wait();
        app->update(cross, 0.016f, feedback);
        assert(submitted.size() == 4 && submitted[3].kind == Kind::link_login);
        snapshot.login_link = snapshot.login_link_ready = true;
        wait();
        assert(submitted.size() == 5 && submitted[4].kind == Kind::link_browser);
        snapshot.connection = discord::Connection::ready; // signed in, then out: the choice again
        app->update(hui::InputFrame{}, 0.016f, feedback);
        snapshot.connection = discord::Connection::signing_in;
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(choice_up() && submitted.size() == 5);
        // The third choice, below: the core is told first, and the browser opens once it waits for that sign-in.
        hui::InputFrame down, up, left;
        down.nav = hui::Direction::down, up.nav = hui::Direction::up, left.nav = hui::Direction::left;
        const auto press = [&](const hui::InputFrame &frame) { app->update(frame, 0.016f, feedback); wait(); };
        const auto asked = [&](std::initializer_list<Kind> kinds) {
            const bool same = std::equal(submitted.begin(), submitted.end(), kinds.begin(), kinds.end(),
                                         [](const auto &request, Kind kind) { return request.kind == kind; });
            submitted.clear();
            return same;
        };
        wait();
        submitted.clear();
        for (const auto &move : {to_qr, down, left, to_qr})
            press(move);
        press(cross);
        assert(asked({Kind::browser_login}) && !choice_up());
        snapshot.login_theirs = true;
        wait();
        assert(asked({Kind::link_browser}));
        app->update(circle, 0.016f, feedback); // nothing goes on behind the choice
        assert(submitted.empty() && choice_up());
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(asked({Kind::link_login}));
        app->update(hui::InputFrame{}, 0.6f, feedback); // the core did not hear it: again, soon
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(asked({Kind::link_login}));
        app->update(cross, 0.6f, feedback); // the third one again, before the core has changed over
        assert(asked({Kind::browser_login}));
        wait();
        assert(asked({Kind::link_browser}));
        press(circle);
        submitted.clear();
        snapshot.login_theirs = false;
        wait();
        assert(asked({}) && choice_up());
        press(up);
        press(cross);
        wait();
        assert(asked({Kind::link_browser}));
        // The core did not hear the choice: Cross tells it again, Back takes it back.
        press(circle);
        press(down);
        assert(asked({}));
        press(cross);
        press(cross);
        assert(asked({Kind::browser_login, Kind::browser_login}));
        press(circle);
        assert(asked({}) && choice_up());
        snapshot.login_theirs = true; // it did, late
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(asked({Kind::link_login}));
        snapshot.login_theirs = false;
        press(hui::InputFrame{});
        press(up);
        submitted.resize(5);
        // The browser comes back at once: the question listens after its own short pause.
        {
            auto quick = make_app();
            quick->update(hui::InputFrame{}, 0.016f, feedback);
            acknowledge(*quick);
            submitted.clear();
            quick->update(cross, 0.016f, feedback);
            assert(asked({Kind::link_browser}));
            snapshot.login_confirm = true;
            quick->update(cross, 0.016f, feedback); // meant for the page before
            quick->update(hui::InputFrame{}, 0.9f, feedback);
            assert(asked({}));
            quick->update(cross, 0.016f, feedback);
            assert(asked({Kind::login_keep}));
            snapshot.login_confirm = false;
        }
        submitted.resize(5);
        // Another person's turn while the browser was still wanted: it does not open for them.
        wait();
        snapshot.login_link_ready = false;
        app->update(cross, 0.016f, feedback);
        ++snapshot.account;
        snapshot.login_link_ready = true;
        wait();
        assert(choice_up() && submitted.size() == 5);
        snapshot.login_link_ready = false;
        snapshot.login_link = false;
    }
    snapshot.connection = discord::Connection::ready;

    // All quit entry points enqueue one informational toast; other Settings actions do not.
    for (int path = 0; path < 3; ++path)
    {
        auto app = make_app();
        settle(*app);
        submitted.clear();
        g_toast_pushes = 0;
        hui::InputFrame confirm, back, menu;
        confirm.pressed = hui::action_bit(hui::Action::confirm);
        back.pressed = hui::action_bit(hui::Action::back);
        menu.pressed = hui::action_bit(hui::Action::menu);
        if (path == 0)
        {
            snapshot.reinstall_needed = snapshot.prefs_loaded = true;
            app->update(confirm, 0.016f, feedback); // meant for the page before
            assert(submitted.empty());
            app->update(hui::InputFrame{}, 1.0f, feedback);
        }
        else if (path == 1)
            app->update(back, 0.016f, feedback);
        else
        {
            app->update(menu, 0.016f, feedback);
            for (auto kind : {discord::Request::Kind::update_restore, discord::Request::Kind::sign_out})
            {
                g_settings_request = kind;
                app->update(confirm, 0.016f, feedback);
                assert(g_toast_pushes == 0);
            }
            submitted.clear();
            g_settings_request = discord::Request::Kind::quit;
        }
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);
        assert(g_toast_pushes == 1);
        assert(g_toasts.back().kind == hui::ui::StatusKind::info && g_toasts.back().seconds == 0.0f);
        draw_app(*app);
        assert(has_text("Quitting Dcord"));
        assert(std::count(g_drawn_texts.begin(), g_drawn_texts.end(), "Quitting Dcord") == 1);
        assert(g_drawn_texts.back() == "This takes a few seconds.");
        app->update(hui::InputFrame{}, 0.016f, feedback);
        if (path == 1)
            app->update(back, 0.016f, feedback);
        else if (path == 2)
            g_settings_request = discord::Request::Kind::quit;
        app->update(confirm, 0.016f, feedback);
        assert(g_toast_pushes == 1);
        snapshot.reinstall_needed = snapshot.prefs_loaded = false;
    }

    // The app's own settings go with the PS5's icon: the core has them on disk before the card asks
    // to delete it, and gives them back only to an app without a file of its own.
    {
        using screens::pack_app_settings;
        const discord::Snapshot before = snapshot;
        const auto step = [&](auto &app, float dt = 0.016f) {
            submitted.clear();
            app->update(hui::InputFrame{}, dt, feedback);
            std::erase_if(submitted, [](const auto &r) { return r.content != "app_settings"; });
            draw_app(*app);
        };
        const auto card = [] {
            return std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "One more step to finish the update") == 1;
        };
        settings = {}, settings.stored = true, settings.reduced_motion = true, settings.ui_volume = 3;
        snapshot.prefs_loaded = true, snapshot.prefs.has_app_settings = true, snapshot.prefs.app_settings = 0;
        snapshot.prefs.user = 7;
        snapshot.reinstall_needed = true;
        auto app = make_app();
        step(app);
        const int mine = pack_app_settings(settings, 1);
        assert(mine == 10308101 && submitted.size() == 1 && submitted[0].value == mine && submitted[0].user_id == "7");
        assert(!card());
        step(app);
        assert(submitted.empty() && !card()); // sent, not known to be saved
        step(app, 2.1f);
        assert(submitted.size() == 1 && !card()); // the core could not save it: again
        step(app, 7.0f);
        assert(!card());
        step(app, 1.0f);
        assert(card()); // it never can: the card comes all the same
        // The same without any settings from the core.
        snapshot.prefs_loaded = false;
        app = make_app();
        step(app, 9.9f);
        assert(!card() && submitted.empty());
        step(app, 0.2f);
        assert(card());
        snapshot.prefs_loaded = true;
        app = make_app();
        step(app);
        assert(submitted.size() == 1 && !card());
        snapshot.prefs.app_settings = mine;
        step(app);
        assert(submitted.empty() && card());
        // Changed and changed back before the core reported the change: it may still save that one.
        settings.ui_volume = 4;
        step(app, 2.1f);
        assert(submitted.size() == 1 && !card());
        settings.ui_volume = 3;
        step(app);
        assert(submitted.empty() && !card());
        step(app, 2.1f);
        assert(submitted.size() == 1 && submitted[0].value == mine);
        step(app);
        assert(submitted.empty() && card());
        // The app's file wins over another number, for whoever is in front.
        snapshot.reinstall_needed = false, snapshot.prefs.user = 8, snapshot.prefs.app_settings = 11010002;
        step(app, 2.1f);
        assert(settings.ui_volume == 3 && submitted.size() == 1 && submitted[0].value == mine && submitted[0].user_id == "8");
        // The icon was deleted: a user without a number gets the defaults and sends nothing; the next
        // one's number is taken once and saved in the app's file.
        settings = {}, snapshot.prefs.app_settings = 0, context.settings_changed = false;
        app = make_app();
        step(app, 2.1f);
        assert(submitted.empty() && !context.settings_changed && settings.ui_volume == 7);
        snapshot.prefs.user = 7, snapshot.prefs.app_settings = mine + 8; // text size 9: no such size
        step(app);
        assert(settings.ui_volume == 3 && settings.sfx_volume == 8 && settings.reduced_motion && !settings.swap_confirm);
        assert(context.settings_changed);
        // A slider moved on a new install: the core's answer to its first step does not bring that back.
        settings = {}, snapshot.prefs.app_settings = 0;
        app = make_app();
        settings.ui_volume = 6;
        step(app);
        assert(submitted.size() == 1);
        snapshot.prefs.app_settings = submitted[0].value;
        for (int volume : {5, 7})
        {
            settings.ui_volume = volume; // not in the app's file yet
            step(app);
            assert(settings.ui_volume == volume);
        }
        // The text size has a file of its own: that one stays.
        settings = {}, screens::g_text_level = 2, screens::g_text_stored = true, snapshot.prefs.app_settings = mine - 1; // size 0
        app = make_app();
        step(app);
        assert(settings.ui_volume == 3 && screens::g_text_level == 2 && submitted.size() == 1 && submitted[0].value == mine + 1);
        screens::g_text_level = screens::kTextLevelDefault, screens::g_text_stored = false;
        context.settings_changed = false;
        // A damaged number: each field out of its range keeps the default.
        hui::Settings s;
        int level = 1;
        screens::unpack_app_settings(19999999, &s, &level);
        assert(pack_app_settings(s, level) == pack_app_settings({}, 1));
        screens::unpack_app_settings(5, &s, &level);
        screens::unpack_app_settings(-1, &s, &level);
        assert(pack_app_settings(s, level) == pack_app_settings({}, 1));
        screens::unpack_app_settings(19904012, &s, &level); // only the first is out of range
        assert(s.ui_volume == 7 && s.sfx_volume == 4 && !s.reduced_motion && s.swap_confirm && level == 2);
        // An older core knows no such setting: nothing sent, the card as before.
        settings = {}, settings.stored = true, settings.swap_confirm = false, settings.reduced_motion = true;
        snapshot.prefs.has_app_settings = false, snapshot.reinstall_needed = true;
        app = make_app();
        step(app);
        assert(submitted.empty() && card());
        settings = {}, context.settings_changed = false;
        snapshot = before;
    }

    // R10-12: Update card must stay hidden while overlay prompt owns input; input and drawing agree.
    {
        auto app = make_app();
        settle(*app);
        submitted.clear();
        g_voice_opened.clear();
        snapshot.update = {};
        snapshot.voice = {};

        // Trigger a voice join from Home so overlay_prompt_ opens.
        g_home_next_open = screens::HomeOpen{"guild1", "raid", "", true};
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_join);

        // An update offer arrives while the overlay prompt is open.
        snapshot.update.state = "available";
        snapshot.update.version = "0.9.0";
        draw_app(*app);
        assert(g_confirm_titles.size() == 1 && g_confirm_titles[0] == "Load the in-game overlay?");
        assert(!has_text("A new version is available"));

        // Confirm acts on the visible overlay prompt (overlay_reload), not a hidden/competing update card.
        submitted.clear();
        hui::InputFrame confirm;
        confirm.pressed = hui::action_bit(hui::Action::confirm);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::overlay_reload);

        // Now that the overlay prompt is dismissed, the update card takes over on the next frame.
        app->update(hui::InputFrame{}, 0.016f, feedback);
        draw_app(*app);
        assert(g_confirm_titles.empty());
        assert(has_text("A new version is available"));
    }

    // R10-13 (part 1): Voice join completes while overlay prompt is open without leaking prompt input.
    {
        auto app = make_app();
        settle(*app);
        submitted.clear();
        g_voice_opened.clear();
        snapshot.update = {};
        snapshot.voice = {};

        g_home_next_open = screens::HomeOpen{"guild1", "raid", "", true};
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_join);

        // Core reports connected to "raid" while overlay prompt is still up.
        snapshot.voice.state = discord::VoiceState::connected;
        snapshot.voice.channel_id = "raid";
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(g_voice_opened == "raid");

        // Prompt stays visible; voice room is already active behind it and join spinner is gone.
        draw_app(*app);
        assert(g_confirm_titles.size() == 1 && g_confirm_titles[0] == "Load the in-game overlay?");
        assert(g_busy_titles.empty());
        assert(g_voice_drawn == 1);

        // Dismiss prompt with Back: must NOT cancel or leave the call.
        submitted.clear();
        hui::InputFrame back;
        back.pressed = hui::action_bit(hui::Action::back);
        app->update(back, 0.016f, feedback);
        assert(submitted.empty());
    }

    // R10-13 (part 2): Voice join timeout advances while overlay prompt is open and submits voice_leave;
    // dismissing the prompt with Back does not simultaneously dismiss the timeout error card.
    {
        auto app = make_app();
        settle(*app);
        submitted.clear();
        g_voice_opened.clear();
        snapshot.update = {};
        snapshot.voice = {};

        g_home_next_open = screens::HomeOpen{"guild1", "raid", "", true};
        app->update(hui::InputFrame{}, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_join);
        submitted.clear();

        // Core reports join in progress while overlay prompt stays open; advance past the 30 s timeout.
        snapshot.voice.state = discord::VoiceState::joining;
        snapshot.voice.channel_id = "raid";
        for (int i = 0; i < 31; ++i)
            app->update(hui::InputFrame{}, 1.0f, feedback);

        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_leave);
        draw_app(*app);
        assert(g_confirm_titles.size() == 1 && g_confirm_titles[0] == "Load the in-game overlay?");
        assert(g_busy_titles.size() == 1 && g_busy_titles[0] == "Couldn't join raid");

        // Back closes the overlay prompt; empty input to update_voice_wait keeps the error card visible.
        hui::InputFrame back;
        back.pressed = hui::action_bit(hui::Action::back);
        app->update(back, 0.016f, feedback);
        draw_app(*app);
        assert(g_confirm_titles.empty());
        assert(g_busy_titles.size() == 1 && g_busy_titles[0] == "Couldn't join raid");

        // Closing the card asks the core to forget the failure, with either button, once, and
        // without a "Leaving the call" card; not when a call or join has come up since.
        const auto close = [&](hui::Action button, discord::VoiceState now, const char *channel) {
            snapshot.voice.state = now;
            snapshot.voice.channel_id = channel;
            submitted.clear();
            hui::InputFrame press;
            press.pressed = hui::action_bit(button);
            app->update(press, 0.016f, feedback);
            draw_app(*app);
            assert(g_busy_titles.empty());
            return submitted;
        };
        const auto fail_again = [&] {
            snapshot.voice = {};
            g_home_next_open = screens::HomeOpen{"guild1", "raid", "", true};
            app->update(hui::InputFrame{}, 0.016f, feedback);
            snapshot.voice.state = discord::VoiceState::joining;
            snapshot.voice.channel_id = "raid";
            app->update(hui::InputFrame{}, 1.0f, feedback);
            snapshot.voice.state = discord::VoiceState::error;
            snapshot.voice.channel_id.clear();
            submitted.clear();
            app->update(hui::InputFrame{}, 1.0f, feedback);
            draw_app(*app);
            assert(submitted.empty() && g_busy_titles.size() == 1 && g_busy_titles[0] == "Couldn't join raid");
        };
        for (const hui::Action button : {hui::Action::back, hui::Action::confirm})
        {
            if (button == hui::Action::confirm)
                fail_again();
            const auto sent = close(button, discord::VoiceState::error, "");
            assert(sent.size() == 1 && sent[0].kind == discord::Request::Kind::voice_dismiss);
        }
        for (const auto now : {discord::VoiceState::joining, discord::VoiceState::connecting,
                               discord::VoiceState::connected, discord::VoiceState::idle})
        {
            fail_again();
            assert(close(hui::Action::back, now, now == discord::VoiceState::idle ? "" : "other").empty());
        }
    }

    // The open chat's newest message is reported once, and not while something covers the chat,
    // the PS5's home screen is in front or nobody has pressed a button for five minutes.
    {
        const auto saved = snapshot;
        snapshot.voice = {};
        snapshot.update = {};
        snapshot.calls.clear();
        snapshot.connection = discord::Connection::ready;
        auto app = make_app();
        settle(*app);
        const auto seen = [&](const hui::InputFrame &input, float dt) {
            submitted.clear();
            app->update(input, dt, feedback);
            std::string out = "-"; // nothing said
            for (const discord::Request &r : submitted)
                if (r.kind == discord::Request::Kind::mark_read)
                {
                    assert(out == "-" && r.channel_id == "dm1");
                    out = r.message_id;
                }
            return out;
        };
        g_newest = "501";
        g_home_next_open = screens::HomeOpen{"", "dm1", "", false};
        assert(seen({}, 0.016f) == "-"); // the frame that opens it
        assert(seen({}, 0.016f) == "501" && seen({}, 0.016f) == "-");
        g_newest = "502";
        assert(seen({}, 0.016f) == "502");
        g_newest.clear(); // scrolled up
        assert(seen({}, 0.016f).empty() && seen({}, 0.016f) == "-");
        g_newest = "503";
        snapshot.in_background = true;
        assert(seen({}, 0.016f) == "-");
        snapshot.in_background = false;
        assert(seen({}, 0.016f) == "503");
        discord::Call ring;
        ring.channel_id = "incoming";
        ring.ringing = {snapshot.me.id};
        snapshot.calls = {ring};
        assert(seen({}, 0.016f).empty());
        snapshot.calls.clear();
        assert(seen({}, 0.016f) == "503");
        snapshot.connection = discord::Connection::reconnecting;
        assert(seen({}, 0.016f).empty());
        snapshot.connection = discord::Connection::ready;
        assert(seen({}, 0.016f) == "503" && seen({}, 200.0f) == "-" && seen({}, 200.0f).empty());
        hui::InputFrame resting; // a controller lying on a trigger is nobody
        resting.held = hui::action_bit(hui::Action::west);
        assert(seen(resting, 0.016f) == "-" && seen(right, 0.016f) == "503");
        // The touchpad opens a banner's chat: the old chat's message is not the new one's.
        discord::Notice notice;
        notice.seq = 900;
        notice.channel_id = "dm2";
        snapshot.notices = {notice};
        snapshot.prefs.notify_dm = true;
        assert(seen({}, 0.016f) == "-");
        hui::InputFrame touch;
        touch.pressed = hui::action_bit(hui::Action::touch);
        assert(seen(touch, 0.016f).empty());
        g_newest.clear();
        snapshot = saved;
    }

    // The first pages. Each step: a press, then what is in front.
    {
        const discord::Snapshot before = snapshot;
        const auto front = [&](hui::app::Concept &app, const char *text) {
            g_drawn_texts.clear();
            draw_app(app);
            const bool there = std::find(g_drawn_texts.begin(), g_drawn_texts.end(), text) != g_drawn_texts.end();
            if (!there)
                std::fprintf(stderr, "not in front: %s\n", text);
            return there;
        };
        const auto idle = [&](hui::app::Concept &app) { app.update(hui::InputFrame{}, 0.016f, feedback); };
        const auto press = [&](hui::app::Concept &app, hui::Action action) {
            for (int i = 0; i < 2; ++i) // a page that came up by itself ignores Cross for a moment
                app.update(hui::InputFrame{}, 0.3f, feedback);
            hui::InputFrame input;
            input.pressed = hui::action_bit(action);
            app.update(input, 0.016f, feedback);
            idle(app);
        };
        const auto move = [&](hui::app::Concept &app, hui::Direction nav) {
            hui::InputFrame input;
            input.nav = nav;
            app.update(input, 0.016f, feedback);
        };
        const auto sent = [&](discord::Request::Kind kind, int value, const char *key = "") {
            return std::count_if(submitted.begin(), submitted.end(), [&](const discord::Request &r) {
                return r.kind == kind && r.value == value && r.content == key;
            });
        };
        using Kind = discord::Request::Kind;
        const auto fresh = [&](const char *kind, bool check) {
            snapshot = before;
            snapshot.connection = discord::Connection::ready;
            snapshot.health = all_ok;
            snapshot.voice = {};
            snapshot.calls.clear();
            snapshot.update = {};
            snapshot.overlay_state = "running";
            snapshot.prefs = {};
            snapshot.prefs.user = 7;
            snapshot.prefs_loaded = true;
            snapshot.welcome = kind;
            snapshot.welcome_check = check;
            submitted.clear();
        };

        // Not for a moment before the card that waits for the app's settings to be saved.
        fresh("news", true);
        snapshot.reinstall_needed = snapshot.prefs.has_app_settings = true;
        settings.stored = settings.reduced_motion = true;
        auto waits = make_app();
        waits->update(hui::InputFrame{}, 0.016f, feedback);
        waits->update(hui::InputFrame{}, 0.016f, feedback);
        assert(!front(*waits, "System check") && g_confirm_titles.empty());
        settings = {}, context.settings_changed = false;

        // A new install, all the way.
        fresh("new", true);
        snapshot.prefs.overlay_menu = false;
        snapshot.connection = discord::Connection::signing_in;
        auto app = make_app();
        idle(*app);
        assert(front(*app, "Welcome to Dcord"));
        press(*app, hui::Action::back); // Quit? No.
        assert(!g_confirm_titles.empty() || front(*app, "Welcome to Dcord"));
        draw_app(*app);
        assert(g_confirm_titles.size() == 1 && g_confirm_titles[0] == "Quit Dcord?");
        press(*app, hui::Action::back);
        assert(submitted.empty());
        press(*app, hui::Action::confirm);
        assert(front(*app, "System check") && submitted.empty());
        press(*app, hui::Action::back); // back to the first page, not Quit
        assert(front(*app, "Welcome to Dcord"));
        press(*app, hui::Action::confirm);
        press(*app, hui::Action::confirm);
        assert(sent(Kind::welcome_seen, 2) == 1);
        snapshot.welcome_check = false;
        for (int i = 0; i < 30; ++i)
            idle(*app);
        g_sign_in_drawn = 0;
        draw_app(*app);
        assert(g_sign_in_drawn == 1);
        snapshot.connection = discord::Connection::ready;
        ++snapshot.account; // signing in counts as another account
        idle(*app);
        assert(front(*app, "Pick a colour theme"));
        press(*app, hui::Action::back); // Skip
        assert(front(*app, "Choose your menus") && !sent(Kind::set_pref, 5, "theme"));
        press(*app, hui::Action::back);
        press(*app, hui::Action::confirm);
        assert(front(*app, "Choose your menus") && sent(Kind::set_pref, 5, "theme") == 1);
        assert(submitted.back().user_id == "7"); // for the user on screen
        move(*app, hui::Direction::up);
        press(*app, hui::Action::confirm);
        assert(sent(Kind::set_pref, 0, "control_center") == 1);
        move(*app, hui::Direction::right);
        press(*app, hui::Action::confirm);
        assert(sent(Kind::set_pref, 1, "overlay_menu") == 1 && !sent(Kind::set_pref, 1, "overlay"));
        assert(!sent(Kind::welcome_seen, 1));
        move(*app, hui::Direction::down);
        press(*app, hui::Action::confirm);
        assert(front(*app, "Getting started") && sent(Kind::welcome_seen, 1) == 1);
        // Two rows of cards over the button. A setting opens from its card and Back returns to it.
        const auto card = [&](std::initializer_list<hui::Direction> way, const char *setting) {
            for (const hui::Direction nav : way)
                move(*app, nav);
            g_setting.clear();
            g_settings_back = false;
            press(*app, hui::Action::confirm);
            assert(g_setting == setting);
            assert(!front(*app, "Getting started"));
            g_settings_back = true;
            idle(*app);
            assert(front(*app, "Getting started"));
        };
        using hui::Direction;
        card({Direction::up}, "1voice_chat_audio");
        card({Direction::left, Direction::left}, "4overlay_glance");
        card({Direction::up, Direction::up}, "2usb_headset");
        card({Direction::right}, "3golive_quality");
        card({Direction::right, Direction::right}, "5notify_dm");
        card({Direction::down}, "7share_game");
        g_settings_back = false;
        move(*app, Direction::down);
        press(*app, hui::Action::confirm);
        assert(!front(*app, "Getting started")); // even while the core still says "new"
        snapshot.welcome.clear();

        // The menu needs its overlay: turning one on turns on the other.
        fresh("new", false);
        snapshot.prefs.overlay = snapshot.prefs.overlay_menu = false;
        app = make_app();
        idle(*app);
        press(*app, hui::Action::back);
        move(*app, hui::Direction::up);
        move(*app, hui::Direction::right);
        press(*app, hui::Action::confirm);
        assert(sent(Kind::set_pref, 1, "overlay_menu") == 1 && sent(Kind::set_pref, 1, "overlay") == 1);

        // A call rings over a page: the press answers it and the page waits for its end.
        discord::Call call;
        call.channel_id = "dm";
        call.ringing = {snapshot.me.id};
        snapshot.calls = {call};
        submitted.clear();
        idle(*app);
        press(*app, hui::Action::confirm);
        assert(std::any_of(submitted.begin(), submitted.end(), [](const auto &r) { return r.kind == Kind::voice_answer; }));
        snapshot.calls.clear();
        snapshot.voice.state = discord::VoiceState::connected;
        snapshot.voice.channel_id = "dm";
        idle(*app);
        idle(*app);
        assert(!front(*app, "Choose your menus"));
        snapshot.voice = {};
        idle(*app);
        assert(front(*app, "Choose your menus"));

        // After an update: the check, then the news. An update on offer waits for both.
        fresh("upgrade", true);
        snapshot.update.state = "available";
        snapshot.update.version = "9.9.9";
        app = make_app();
        idle(*app);
        assert(front(*app, "System check"));
        press(*app, hui::Action::back); // Circle goes on, too
        assert(sent(Kind::welcome_seen, 2) == 1);
        assert(front(*app, "What's new") && !sent(Kind::welcome_seen, 1));
        move(*app, hui::Direction::down);
        press(*app, hui::Action::confirm);
        assert(front(*app, "Choose your menus"));
        press(*app, hui::Action::back);
        press(*app, hui::Action::confirm); // See menus again
        assert(front(*app, "Choose your menus"));
        press(*app, hui::Action::back);
        move(*app, hui::Direction::up);
        press(*app, hui::Action::confirm);
        assert(front(*app, "Pick a colour theme"));
        press(*app, hui::Action::back);
        assert(front(*app, "What's new"));
        // Release notes: they scroll to the end and no further, and Circle leads back to their button.
        const auto top = [&] {
            draw_app(*app);
            return g_transform_y;
        };
        const auto scroll_through = [&] {
            const float start = top();
            move(*app, hui::Direction::up);
            assert(top() == start);
            move(*app, hui::Direction::down);
            idle(*app);
            // The rest of the last line and the gap below it are 22, the page shows 756. Few notes (0.9.2) fit on it.
            const float beyond = std::max(0.0f, g_notes_end + 22.0f - 756.0f);
            const bool scrolls = beyond > 0.0f;
            assert(scrolls ? top() < start : top() == start);
            for (int i = 0; i < 60; ++i)
                move(*app, hui::Direction::down);
            app->update(hui::InputFrame{}, 1.0f, feedback); // the glide is over
            const float end = top();
            move(*app, hui::Direction::down);
            app->update(hui::InputFrame{}, 1.0f, feedback);
            assert(std::fabs(top() - end) < 0.1f && std::fabs(start - end - beyond) < 0.5f);
            idle(*app);
            hui::InputFrame stick;
            stick.stick2_y = -1.0f;
            for (int i = 0; i < 5; ++i)
                app->update(stick, 0.016f, feedback);
            idle(*app);
            assert(scrolls ? top() > end + 1.0f && top() < start : top() == start);
            press(*app, hui::Action::confirm); // nothing to select
            assert(front(*app, "Release notes") && !front(*app, "What's new"));
        };
        for (int i = 0; i < 4; ++i)
            move(*app, hui::Direction::down);
        move(*app, hui::Direction::left); // Done is the first of the three
        move(*app, hui::Direction::right);
        press(*app, hui::Action::confirm);
        scroll_through();
        press(*app, hui::Action::back);
        assert(front(*app, "What's new") && !sent(Kind::welcome_seen, 1));
        press(*app, hui::Action::confirm); // the focus is still on their button, and they start at the top
        const float from_top = top();
        move(*app, hui::Direction::up);
        idle(*app);
        assert(!front(*app, "What's new") && top() == from_top);
        press(*app, hui::Action::back);
        move(*app, hui::Direction::right);
        move(*app, hui::Direction::right); // Getting started is the last
        press(*app, hui::Action::confirm);
        assert(front(*app, "Go to Home") == false && front(*app, "Share game activity"));
        press(*app, hui::Action::back);
        assert(front(*app, "What's new"));
        press(*app, hui::Action::confirm); // the focus is still on the button that led there
        assert(front(*app, "Share game activity"));
        press(*app, hui::Action::back);
        press(*app, hui::Action::back);
        assert(sent(Kind::welcome_seen, 1) == 1 && !front(*app, "What's new"));
        // See mentions is the last row, above Done: it ends the news and shows Home's Mentions tab.
        const auto see_mentions = [&] {
            for (int i = 0; i < 4; ++i)
                move(*app, hui::Direction::down);
            move(*app, hui::Direction::up);
            g_home_tab = -1;
            press(*app, hui::Action::confirm);
            assert(g_home_tab == static_cast<int>(screens::HomeTab::mentions) && !front(*app, "What's new"));
        };
        fresh("upgrade", false);
        app = make_app();
        idle(*app);
        assert(front(*app, "What's new"));
        see_mentions();
        assert(sent(Kind::welcome_seen, 1) == 1);
        idle(*app);
        assert(!front(*app, "What's new"));

        // A fault never locks anybody in, and the check is not counted as done.
        fresh("", true);
        snapshot.health.checks[0].status = discord::HealthStatus::block;
        app = make_app();
        idle(*app);
        assert(front(*app, "System check"));
        press(*app, hui::Action::back);
        assert(!front(*app, "System check") && submitted.empty());

        // The press that was on its way when a page comes up is not for the page, and no other
        // screen shows between the welcome and what follows it.
        hui::InputFrame down;
        down.pressed = hui::action_bit(hui::Action::confirm);
        fresh("new", true);
        snapshot.connection = discord::Connection::signing_in;
        snapshot.welcome_user = 1;
        app = make_app();
        app->update(down, 0.016f, feedback);
        assert(front(*app, "Welcome to Dcord"));
        app->update(down, 0.3f, feedback); // nor is the next one, right after it
        idle(*app);
        assert(front(*app, "Welcome to Dcord"));
        app->update({}, 0.3f, feedback);
        app->update(down, 0.016f, feedback);
        g_sign_in_drawn = 0;
        assert(front(*app, "Welcome to Dcord") && !g_sign_in_drawn);
        app->update(down, 0.016f, feedback);
        assert(front(*app, "System check") && !g_sign_in_drawn && submitted.empty());
        app->update(down, 0.016f, feedback); // a double press does not skip the check
        assert(submitted.empty());
        app->update({}, 0.6f, feedback);
        app->update(down, 0.016f, feedback); // Continue already has the focus
        assert(sent(Kind::welcome_seen, 2) == 1);
        // Another PS5 user, new as well: from the start.
        snapshot.welcome_user = 2;
        idle(*app);
        assert(front(*app, "Welcome to Dcord"));

        // "What's new" from Settings in the middle of the welcome does not end it, and Getting
        // started from there does not lead to the news.
        fresh("new", false);
        app = make_app();
        idle(*app);
        assert(front(*app, "Pick a colour theme"));
        snapshot.connection = discord::Connection::reconnecting;
        idle(*app);
        move(*app, hui::Direction::right);
        press(*app, hui::Action::confirm); // Settings
        snapshot.connection = discord::Connection::ready;
        g_settings_pages = static_cast<int>(screens::SettingsScreen::Pages::news);
        idle(*app);
        assert(front(*app, "What's new"));
        press(*app, hui::Action::back);
        assert(!sent(Kind::welcome_seen, 1));
        g_settings_back = true;
        idle(*app);
        idle(*app);
        assert(front(*app, "Pick a colour theme"));
        fresh("", false);
        app = make_app();
        idle(*app);
        press(*app, hui::Action::menu);
        const auto drawn = [&](int &screen) {
            screen = 0;
            draw_app(*app);
            return screen == 1;
        };
        const auto about = [&](screens::SettingsScreen::Pages pages) {
            g_setting.clear();
            g_settings_pages = static_cast<int>(pages);
            idle(*app);
        };
        // Circle and Done lead back to the row in About, only "Go to Home" to Home.
        about(screens::SettingsScreen::Pages::news);
        press(*app, hui::Action::back);
        assert(drawn(g_settings_drawn) && g_setting == "9whats_new own");
        about(screens::SettingsScreen::Pages::notes);
        scroll_through();
        press(*app, hui::Action::back);
        assert(drawn(g_settings_drawn) && g_setting == "9release_notes own" && submitted.empty());
        // See mentions means Home as well, and tells the core nothing.
        about(screens::SettingsScreen::Pages::news);
        see_mentions();
        assert(drawn(g_home_drawn) && g_setting.empty() && submitted.empty());
        press(*app, hui::Action::menu);
        about(screens::SettingsScreen::Pages::start);
        assert(front(*app, "Go to Home"));
        press(*app, hui::Action::back);
        assert(!front(*app, "What's new") && !front(*app, "Go to Home") && submitted.empty());
        assert(drawn(g_settings_drawn) && g_setting == "9getting_started own");
        about(screens::SettingsScreen::Pages::start);
        press(*app, hui::Action::confirm);
        assert(drawn(g_home_drawn) && g_setting.empty());
        // Settings itself still leads back to where it was opened, also after a setting of a card.
        snapshot.guilds.resize(1);
        snapshot.guilds[0].id = "guild1";
        g_home_next_open = screens::HomeOpen{"guild1", "", "", false};
        idle(*app);
        assert(drawn(g_server_drawn));
        snapshot.connection = discord::Connection::reconnecting; // its card opens Settings from any screen
        idle(*app);
        move(*app, hui::Direction::right);
        press(*app, hui::Action::confirm);
        snapshot.connection = discord::Connection::ready;
        about(screens::SettingsScreen::Pages::start);
        move(*app, hui::Direction::up);
        press(*app, hui::Action::confirm);
        assert(drawn(g_settings_drawn) && !g_setting.empty());
        about(screens::SettingsScreen::Pages::news); // from that setting on to About, and round again
        press(*app, hui::Action::back);
        assert(drawn(g_settings_drawn) && g_setting == "9whats_new own");
        about(screens::SettingsScreen::Pages::start);
        move(*app, hui::Direction::up);
        press(*app, hui::Action::confirm);
        g_settings_back = true;
        idle(*app);
        assert(front(*app, "Go to Home"));
        press(*app, hui::Action::back);
        assert(drawn(g_settings_drawn) && g_setting == "9getting_started own");
        g_settings_back = true;
        idle(*app);
        assert(drawn(g_server_drawn));

        // An update waits for the end of a page, also behind the setting it opened. Asked for, it shows.
        for (const bool asked : {false, true})
        {
            fresh("", false);
            app = make_app();
            idle(*app);
            press(*app, hui::Action::menu);
            about(screens::SettingsScreen::Pages::start);
            move(*app, hui::Direction::up);
            press(*app, hui::Action::confirm);
            snapshot.update.state = "available";
            snapshot.update.version = "9.9.9";
            idle(*app);
            assert(drawn(g_settings_drawn) && !front(*app, "A new version is available"));
            g_settings_update = asked;
            g_settings_back = !asked;
            idle(*app);
            idle(*app);
            assert(front(*app, "Go to Home") == !asked && front(*app, "A new version is available") == asked);
            if (!asked)
            {
                move(*app, hui::Direction::down);
                press(*app, hui::Action::confirm); // Go to Home
            }
            assert(front(*app, "A new version is available"));
            press(*app, hui::Action::back); // Later
            g_settings_back = asked;
            idle(*app);
            assert(drawn(g_home_drawn) && !front(*app, "Go to Home"));
        }

        // Both turn up at once: the page, without a flash of the update.
        fresh("", false);
        app = make_app();
        idle(*app);
        snapshot.welcome = "upgrade";
        snapshot.update.state = "available";
        snapshot.update.version = "9.9.9";
        idle(*app);
        assert(front(*app, "What's new") && !front(*app, "A new version is available"));

        // Nobody new, settings not read yet, or an older core: nothing.
        for (int i = 0; i < 2; ++i)
        {
            fresh(i ? "new" : "", i);
            snapshot.prefs_loaded = !i;
            app = make_app();
            idle(*app);
            g_home_drawn = 0;
            draw_app(*app);
            assert(g_home_drawn == 1);
        }
        snapshot = before;
    }

    // A second press on the PS5's icon lands in Dcord just after it comes back.
    {
        const auto kConfirm = hui::action_bit(hui::Action::confirm), kBack = hui::action_bit(hui::Action::back);
        hui::InputFrame confirm, back;
        confirm.pressed = kConfirm;
        back.pressed = kBack;
        snapshot.voice = {};
        snapshot.update = {};
        snapshot.prefs.overlay = false; // no overlay prompt over the questions here
        const auto question = [&](const hui::app::Concept &app) {
            draw_app(app);
            return std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "Quit Dcord?") == 1;
        };

        // The first Home after a start: confirm does nothing for a moment, other buttons work at once.
        snapshot.connection = discord::Connection::signing_in;
        auto app = make_app();
        app->update({}, 1.0f, feedback);
        snapshot.connection = discord::Connection::ready;
        submitted.clear();
        discord::Call ring;
        ring.channel_id = "ring";
        ring.ringing = {snapshot.me.id};
        snapshot.calls = {ring};
        app->update(confirm, 0.016f, feedback); // on the very frame Home appears: no answer to the call
        assert(submitted.empty());
        snapshot.calls.clear();
        app->update(back, 0.016f, feedback);
        assert(question(*app));
        app->update(confirm, 0.4f, feedback);
        assert(submitted.empty() && question(*app));
        app->update({}, 0.2f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);

        // A call that rings over the question closes it: the press meant for Quit does not answer.
        submitted.clear();
        app->update(back, 0.016f, feedback);
        assert(question(*app));
        snapshot.calls = {ring};
        app->update(confirm, 0.016f, feedback);
        assert(submitted.empty() && !question(*app));
        app->update({}, 1.0f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::voice_answer);
        snapshot.calls.clear();
        app = make_app();
        app->update({}, 1.0f, feedback);

        // Leaving for the PS5 home screen closes the question; confirm works again shortly after the return.
        submitted.clear();
        app->update(back, 0.016f, feedback);
        assert(question(*app));
        snapshot.in_background = true;
        app->update({}, 0.016f, feedback);
        assert(!question(*app));
        snapshot.calls = {ring};
        app->update(confirm, 5.0f, feedback); // the press arrives before the PS5 says Dcord is in front
        assert(submitted.empty());
        snapshot.calls.clear();
        snapshot.in_background = false;
        app->update(back, 0.016f, feedback);
        assert(question(*app));
        app->update(confirm, 0.4f, feedback);
        assert(submitted.empty() && question(*app));
        app->update({}, 0.2f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);

        // Held on, the ignored press stays up for the screens until it is let go: held, it repeats a key.
        app = make_app();
        settle(*app);
        snapshot.in_background = true;
        app->update({}, 0.016f, feedback);
        snapshot.in_background = false;
        app->update({}, 0.016f, feedback);
        hui::InputFrame hold = confirm;
        hold.held = kConfirm | kBack;
        app->update(hold, 0.016f, feedback);
        assert(g_home_held == kBack);
        hold.pressed = 0;
        app->update(hold, 1.0f, feedback);
        app->update(hold, 1.0f, feedback);
        assert(g_home_held == kBack);
        app->update({}, 0.016f, feedback);
        hold.pressed = kConfirm;
        app->update(hold, 0.016f, feedback); // a new press counts, and so does holding it
        assert(g_home_held == hold.held);
        hold.pressed = 0;
        app->update(hold, 0.016f, feedback);
        assert(g_home_held == hold.held);

        // A question in Settings closes as well.
        hui::InputFrame menu;
        menu.pressed = hui::action_bit(hui::Action::menu);
        app = make_app();
        settle(*app);
        app->update(menu, 0.016f, feedback);
        g_settings_ask = true;
        app->update({}, 0.016f, feedback);
        assert(g_settings_asking);
        snapshot.in_background = true;
        app->update({}, 0.016f, feedback);
        assert(!g_settings_asking);
        snapshot.in_background = false;
        app = make_app();
        settle(*app);

        // A reconnect is no new Home: confirm is not held back.
        submitted.clear();
        snapshot.connection = discord::Connection::reconnecting;
        app->update({}, 1.0f, feedback);
        snapshot.connection = discord::Connection::ready;
        app->update(back, 0.016f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);
    }

    {
        // Signed out, Triangle asks as well: Circle leads back to the same page, Cross quits.
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        snapshot.connection = discord::Connection::signing_in;
        snapshot.health = all_ok;
        auto app = make_app();
        app->update({}, 1.0f, feedback);
        draw_app(*app);
        if (!g_sign_in_drawn)
            app->update(confirm, 0.016f, feedback);
        app->update({}, 1.0f, feedback);
        draw_app(*app);
        assert(g_sign_in_drawn == 1 && g_confirm_titles.empty());
        const auto asked = [&] {
            draw_app(*app);
            return std::count(g_confirm_titles.begin(), g_confirm_titles.end(), "Quit Dcord?") == 1;
        };
        hui::InputFrame triangle;
        triangle.pressed = hui::action_bit(hui::Action::north);
        submitted.clear();
        app->update(triangle, 0.016f, feedback);
        assert(asked() && submitted.empty());
        app->update(back, 0.016f, feedback);
        assert(!asked() && g_sign_in_drawn == 1 && submitted.empty());
        app->update(triangle, 0.016f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::quit);
        snapshot = saved;
    }

    {
        // "Swap Cross and Circle" switched with Cross: Cross still held is no press of Back.
        hui::InputTracker tracker;
        hui::PadSample cross;
        cross.connected = true;
        cross.buttons = hui::pad_bits::kCross;
        assert(tracker.update({&cross, 1}, 0).is_pressed(hui::Action::confirm));
        hui::InputSettings swapped;
        swapped.swap_confirm = true;
        tracker.set_settings(swapped);
        assert(!tracker.update({&cross, 1}, 16000).pressed);
        hui::PadSample none;
        none.connected = true;
        (void)tracker.update({&none, 1}, 32000);
        assert(tracker.update({&cross, 1}, 48000).is_pressed(hui::Action::back));
    }

    std::puts("App: system checks, health warnings, overlay prompt, join completion/timeout, and quit toast passed");
    // Discord's captcha opens over the app once, keeps the controller, and goes when answered.
    {
        const auto saved = snapshot;
        int opened = 0, closed = 0;
        bool up = false, refuse = false;
        std::string shown;
        art.web_open = [&](const std::string &url) {
            if (up || refuse) return false;
            ++opened;
            shown = url;
            return up = true;
        };
        art.web_poll = [&] { return up; };
        art.web_close = [&] { closed += up; up = false; };
        snapshot.connection = discord::Connection::signing_in;
        snapshot.health = all_ok;
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        acknowledge(*app);
        app->update({}, 4.0f, feedback);
        submitted.clear();
        snapshot.login_captcha = "http://192.0.2.1:5/a";
        app->update({}, 0.016f, feedback);
        assert(opened == 1 && shown == snapshot.login_captcha);
        app->update(confirm, 0.016f, feedback); // these belong to the page
        app->update(back, 0.016f, feedback);
        assert(opened == 1 && submitted.empty());
        up = false; // closed too soon: not again by itself, but with Cross
        app->update({}, 0.016f, feedback); // the pad is not ours again yet
        hui::InputFrame closing = back;
        closing.held = closing.pressed;
        app->update(closing, 0.016f, feedback); // the button that closed it does nothing here
        closing.pressed = 0;
        app->update(closing, 1.0f, feedback);
        app->update({}, 1.0f, feedback);
        assert(opened == 1 && submitted.empty());
        app->update(confirm, 0.016f, feedback);
        assert(opened == 2 && submitted.empty());
        snapshot.login_captcha = "http://192.0.2.1:6/b"; // refused by Discord: the next one
        app->update({}, 0.016f, feedback);
        assert(closed == 1 && opened == 3 && shown == snapshot.login_captcha);
        snapshot.connection = discord::Connection::reconnecting; // the core went away with its page
        app->update({}, 0.016f, feedback);
        assert(closed == 2 && opened == 3 && !up);
        snapshot.in_background = true; // behind the home screen: it waits
        snapshot.connection = discord::Connection::signing_in;
        snapshot.login_captcha = "http://192.0.2.1:6/c";
        app->update({}, 0.016f, feedback);
        assert(opened == 3);
        snapshot.in_background = false;
        app->update({}, 0.016f, feedback);
        assert(opened == 4 && shown == snapshot.login_captcha);
        snapshot.login_captcha.clear(); // answered
        app->update({}, 0.016f, feedback);
        assert(closed == 3 && opened == 4 && !up);
        app->update({}, 1.0f, feedback); // back in front: confirm counts again
        // The console refuses the page: Cross asks the core for the console's browser.
        refuse = true;
        snapshot.login_captcha = "http://192.0.2.1:7/d";
        app->update({}, 0.016f, feedback);
        app->update(confirm, 0.016f, feedback);
        assert(opened == 4 && submitted.size() == 1 &&
               submitted[0].kind == discord::Request::Kind::captcha_browser);
        submitted.clear();
        art.web_open = {};
        art.web_poll = {};
        art.web_close = {};
        snapshot = saved;
    }

    std::puts("App: captcha page, system checks, health warnings, overlay prompt, join completion/timeout, and quit toast passed");
    return 0;
}
