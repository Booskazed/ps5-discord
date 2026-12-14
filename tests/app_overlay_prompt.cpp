// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise DiscordApp overlay prompt draw/input ownership (R10-12), background
// voice join progress/timeout (R10-13), quit toasts, and real system-check routing.
#include "../app/src/screens/app.cpp"
#include "../app/src/screens/update.cpp"
#include "ui/components/overlay.hpp"

#include <cassert>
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
int g_sign_in_drawn = 0;
int g_waiting_drawn = 0;
int g_home_drawn = 0;
int g_server_drawn = 0, g_chat_drawn = 0, g_settings_drawn = 0;
std::optional<screens::HomeOpen> g_home_next_open;
std::optional<discord::Request::Kind> g_settings_request;
int g_toast_pushes = 0;
struct ToastRecord
{
    hui::ui::StatusKind kind;
    std::string title, body;
    float seconds;
};
std::vector<ToastRecord> g_toasts;
} // namespace

namespace hui::sys
{
void log(const char *, ...) {}
}

namespace hui::gfx
{
void DrawList::clear() {}
void DrawList::rounded_rect(const Rect &, float, Color) {}
void DrawList::shadow(const Rect &, float, float, Color) {}
void DrawList::push_opacity(float) {}
void DrawList::pop_opacity() {}
void DrawList::push_clip(const Rect &) {}
void DrawList::pop_clip() {}
float DrawList::text(const Font &, std::uint32_t, std::string_view text, float, float, float, Color, Align, float)
{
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
    return g_toast_pushes;
}
void ToastStack::update(float, Feedback &) {}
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
void draw_status_icon(Canvas &, const Theme &, StatusKind, float, float, float) {}
float draw_hints(gfx::DrawList &, const Fonts &, const GlyphStyle &, const Hint *, int, float, bool,
                 const HintLayout &)
{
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
void spinner(DrawList &, float, float, float, float) {}
void avatar(DrawList &, const Ink &, const discord::User &, float, float, float, bool) {}
float count_badge(DrawList &, const Ink &, int, float, float, float) { return 0.0f; }
std::string fit(const hui::ui::FontRef &, const std::string &text, float, float) { return text; }
hui::ui::GlyphStyle hint_glyphs() { return {}; }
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
void draw_waiting(DrawList &, const Ink &, const discord::Snapshot &, float) { ++g_waiting_drawn; }
void draw_reconnecting(DrawList &, const Ink &, const discord::Snapshot &, float, int) {}
void draw_incoming(DrawList &, const Ink &, const discord::Snapshot &, const discord::Call &) {}
std::string room_title(const discord::Snapshot &, const std::string &channel) { return channel; }

void Home::enter() {}
void Home::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &)
{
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
void Chat::open(const discord::Snapshot &, const std::string &g, const std::string &c, std::vector<discord::Request> &)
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

SettingsScreen::SettingsScreen(const Ink &ink) : ink_(ink) {}
void SettingsScreen::open() {}
bool SettingsScreen::update(const discord::Snapshot &, const hui::InputFrame &, float, hui::ui::Feedback &,
                            std::vector<discord::Request> &requests, hui::Settings &, bool &)
{
    if (g_settings_request)
    {
        discord::Request request;
        request.kind = *g_settings_request;
        requests.push_back(request);
        g_settings_request.reset();
    }
    return true;
}
void SettingsScreen::draw(const discord::Snapshot &, const hui::Settings &, DrawList &) const { ++g_settings_drawn; }
} // namespace screens

int main()
{
    hui::gfx::Font dummy_font;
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
    auto draw_app = [&](const hui::app::Concept &app) {
        g_confirm_titles.clear();
        g_busy_titles.clear();
        g_busy_notes.clear();
        g_drawn_texts.clear();
        g_voice_drawn = 0;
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

    // Cold launch and normal transitions never turn missing health into a takeover.
    {
        const auto saved = snapshot;
        snapshot = discord::Snapshot{};
        auto app = make_app();
        app->update({}, 0.016f, feedback);
        draw_app(*app);
        assert(!has_text("System check") && g_waiting_drawn == 1);
        for (const char *note : {"Starting the new Dcord core.", "Back to the QR code in a moment.",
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
        app->update(hui::InputFrame{}, 0.016f, feedback);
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
        assert(submitted.size() == 1 && submitted[0].kind == discord::Request::Kind::qr_restart);
    }
    snapshot.connection = discord::Connection::ready;
    snapshot.login_scanned = false;

    // All quit entry points enqueue one informational toast; other Settings actions do not.
    for (int path = 0; path < 3; ++path)
    {
        auto app = make_app();
        submitted.clear();
        g_toast_pushes = 0;
        hui::InputFrame confirm, back, menu;
        confirm.pressed = hui::action_bit(hui::Action::confirm);
        back.pressed = hui::action_bit(hui::Action::back);
        menu.pressed = hui::action_bit(hui::Action::menu);
        if (path == 0)
            snapshot.reinstall_needed = true;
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
        snapshot.reinstall_needed = false;
    }

    // R10-12: Update card must stay hidden while overlay prompt owns input; input and drawing agree.
    {
        auto app = make_app();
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
    }

    std::puts("App: system checks, health warnings, overlay prompt, join completion/timeout, and quit toast passed");
    return 0;
}
