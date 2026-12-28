#include <cstring>
// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise shipped Settings input, row/picker builders, and dropdowns without a renderer or PS5 SDK.
#include "../src/languages.h"
#include "core/i18n.hpp"
#include "../app/src/screens/settings.cpp"
#include "../app/src/discord/audio_devices.hpp"
#include "../app/src/discord/audio_health.hpp"
#include "../app/src/discord/golive_health.hpp"
#include <cassert>
#include <utility>
#include <cmath>
#include <cstdio>

namespace
{
std::vector<std::string> g_drawn_hints;
std::vector<std::string> g_drawn_texts;
int g_focus_outlines = 0;
} // namespace

namespace hui::gfx
{
void DrawList::rounded_rect(const Rect &, float, Color) {}
void DrawList::shadow(const Rect &, float, float, Color) {}
void DrawList::push_opacity(float) {}
void DrawList::pop_opacity() {}
float DrawList::text(const Font &, std::uint32_t, std::string_view text, float, float, float, Color, Align, float)
{
    g_drawn_texts.emplace_back(text);
    return 0.0f;
}
std::vector<std::string> Font::wrap(std::string_view text, float, float) const
{
    return {std::string(text)};
}
std::string Font::fit(std::string_view text, float, float, float) const
{
    return std::string(text);
}
float Font::measure(std::string_view text, float size, float) const
{
    return static_cast<float>(text.size()) * size * 0.5f;
}
} // namespace hui::gfx

namespace hui::ui
{
float draw_hints(gfx::DrawList &, const Fonts &, const GlyphStyle &, const Hint *hints, int count, float, bool,
                 const HintLayout &)
{
    g_drawn_hints.clear();
    for (int i = 0; i < count; ++i)
        g_drawn_hints.emplace_back(hints[i].label);
    return 0.0f;
}
} // namespace hui::ui

namespace screens
{
void focus_outline(DrawList &, const Rect &, float, float) { ++g_focus_outlines; }
void spinner(DrawList &, float, float, float, float) {}
std::string fit(const hui::ui::FontRef &, const std::string &text, float, float) { return text; }
float fit_size(const hui::ui::FontRef &, const std::string &, float size, float) { return size; }
hui::ui::GlyphStyle hint_glyphs(bool) { return {}; }

struct SettingsTestAccess
{
    static void draw_bt(const SettingsScreen &screen, const discord::Snapshot &s, DrawList &list, float t)
    {
        screen.draw_bt(s, list, t);
    }
    static void draw_usb(const SettingsScreen &screen, const discord::Snapshot &s, DrawList &list)
    {
        screen.draw_usb(s, list);
    }
    static void draw_pair(const SettingsScreen &screen, const discord::Snapshot &s, DrawList &list, float t)
    {
        screen.draw_pair(s, list, t);
    }
    static bool bt_open(const SettingsScreen &screen) { return screen.bt_open_; }
    static int bt_at(const SettingsScreen &screen) { return screen.bt_at_; }
    static bool usb_open(const SettingsScreen &screen) { return screen.usb_open_; }
    static int pair_user_at(const SettingsScreen &screen) { return screen.user_at_; }
    static const std::string &bt_connecting_addr(const SettingsScreen &screen) { return screen.bt_connecting_addr_; }
};
} // namespace screens

int main()
{
    // Ids and messages the code compares stay English in every language; only what is drawn changes.
    for (int language = LANGUAGE_ENGLISH; language < LANGUAGE_COUNT; ++language)
    {
        hui::i18n::set_choice(language);
        discord::Snapshot s;
        hui::Settings app;
        for (const char *id : {"app", "controller", "remote_play"})
        {
            s.voice.speaker.effective = id;
            assert(discord::audio_device_active(s, false) == T("TV / Controller"));
        }
        s.bt.state = "idle";
        s.bt.enabled = true;
        s.bt.on = false;
        s.bt.message = "The adapter did not start; retrying.";
        bool shown = false;
        for (const auto &row : screens::rows_for(2, s, app, "test"))
            shown |= row.desc == T(s.bt.message);
        assert(shown);
        for (int section = 0; section < screens::kSectionCount; ++section) // each row still finds its help
            for (const auto &row : screens::rows_for(section, s, app, "test"))
                assert(!row.title.empty());
    }
    hui::i18n::set_choice(LANGUAGE_ENGLISH);
    {
        discord::Snapshot s;
        hui::Settings app;
        s.prefs_loaded = true;
        s.voice.encoder_present = true;
        s.voice.encoder = "ok";
        const std::pair<const char *, const char *> states[] = {
            {"testing", "Testing H.265. This takes a few seconds."},
            {"refused", "H.265 didn't work on this firmware. Go Live uses H.264."},
            {"unknown", "H.265 couldn't be tested. Try again."},
            {"busy", ""},
            {"untested", "Not tested yet, so Go Live uses H.264. Turn it off and on to test it."},
            {"unavailable", "There's no H.265 support for this firmware yet. Go Live uses H.264."},
            {"stuck", "The encoder is stuck. Restart the PS5."}, {"ok", ""}, {"", ""}};
        for (const auto &[state, detail] : states) {
            s.voice.encoder_h265 = state;
            const auto rows = screens::rows_for(3, s, app, "test");
            assert(rows[3].desc == detail);
            assert(rows[3].on == (s.voice.encoder_h265 == "testing"));
            assert(rows[3].help_id && *rows[3].help_id);
            const auto health = discord::golive_health(s);
            assert(health.size() == 1);
            if (s.voice.encoder_h265 == "testing") assert(health[0].status == discord::HealthStatus::running);
            if (s.voice.encoder_h265 == "refused") {
                assert(health[0].status == discord::HealthStatus::ok);
                assert(health[0].detail == "Go Live uses H.264. H.265 didn't work on this firmware.");
            }
        }
    }
    {
        discord::Snapshot s;
        hui::Settings app;
        s.prefs_loaded = true;
        s.voice.encoder_h265 = "busy";
        s.voice.state = discord::VoiceState::connected;
        s.voice.channel_id = "call";
        assert(screens::rows_for(3, s, app, "test")[3].desc == "Leave the call to turn on H.265.");
        s.voice.state = discord::VoiceState::idle;
        s.voice.channel_id.clear();
        assert(screens::rows_for(3, s, app, "test")[3].desc.empty());
    }
    // Encoder advice follows call activity only for the encoder method.
    for (bool active : {false, true})
    {
        discord::Snapshot s;
        const hui::Settings app;
        s.prefs_loaded = true;
        s.voice.encoder_present = true;
        s.voice.state = active ? discord::VoiceState::connected : discord::VoiceState::idle;
        s.voice.channel_id = active ? "call" : "";
        s.voice.rp_dummy = {true, true, true, true, false, "dummy"};
        s.voice.rp_dummy.remote_play = "on";
        s.voice.rp_use = "dummy";
        for (const char *state : {"", "refused", "failed"})
        {
            s.voice.encoder = state;
            s.voice.encoder_failed = s.voice.encoder == "failed";
            s.voice.rp_dummy.paired = s.voice.encoder != "refused";
            const auto detail = discord::golive_health(s)[0].detail;
            const std::string expected = !*state
                ? (active ? "Not tested yet. Leave the call, then press Check again." : "Not tested yet. Press Check again.")
                : s.voice.encoder == "refused"
                ? (active ? "The encoder didn't work. Leave the call to check again or set up Remote Play."
                          : "The encoder didn't work. Check again, or set up Remote Play instead.")
                : (active ? "Go Live uses Remote Play because the encoder didn't work. Leave the call, then check again to retest." : "Go Live uses Remote Play because the encoder didn't work. Check again to retest.");
            assert(detail == expected);
            if (s.voice.encoder == "refused")
            {
                assert(discord::golive_remote_play_offered(s) && !discord::golive_remote_play_wanted(s));
                assert(screens::rows_for(3, s, app, "test").back().title == "Set up Remote Play");
            }
            if (s.voice.encoder_failed)
            {
                const auto method = screens::rows_for(3, s, app, "test")[2];
                assert(method.value == "Automatic" && method.desc == "Using Remote Play.");
            }
            s.prefs.golive_method = 1;
            assert(discord::golive_health(s)[0].detail.empty() == s.voice.rp_dummy.paired);
            s.prefs.golive_method = 0;
        }
    }
    {
        discord::Snapshot s;
        for (int method : {0, 1})
            for (const char *encoder : {"", "testing", "refused", "stuck", "ok", "failed", "future"})
                for (bool ready : {false, true})
                {
                    s.prefs.golive_method = method;
                    s.voice.encoder = encoder;
                    s.voice.encoder_present = true;
                    s.voice.encoder_failed = s.voice.encoder == "failed";
                    s.voice.backend = ready ? "wireless" : "remote_play"; // the running stream never decides
                    s.voice.rp_dummy = {};
                    if (ready) s.voice.rp_dummy = {true, true, true, true, false, "00000200"};
                    s.voice.rp_dummy.remote_play = ready ? "on" : "";
                    s.voice.rp_use = ready ? "00000200" : "";
                    const bool wanted = method == 1 || s.voice.encoder == "failed";
                    assert(discord::golive_remote_play_wanted(s) == wanted);
                    assert(discord::golive_remote_play_ready(s) == ready);
                    s.prefs_loaded = false;
                    assert(discord::golive_health(s).empty());
                    s.prefs_loaded = true;
                    // One switch per method; Automatic shows both once Remote Play is set up.
                    const auto shown = screens::rows_for(3, s, {}, "test");
                    const auto has = [&](const char *key) {
                        return std::count_if(shown.begin(), shown.end(),
                                             [&](const auto &r) { return r.key && !std::strcmp(r.key, key); });
                    };
                    assert(has("golive_h265") == (method == 0));
                    assert(has("golive_rp_hevc") == (method == 1 || ready));
                    assert(shown[3].title == (method == 1 ? "H.265 (Remote Play)" : "H.265 (encoder, experimental)"));
                    assert(shown[3].on == (method == 1));
                    const auto rows = discord::golive_health(s);
                    assert(rows.size() == 1);
                    if (method == 0 && s.voice.encoder != "ok" && s.voice.encoder != "failed")
                    {
                        const bool bad = s.voice.encoder == "refused" || s.voice.encoder == "stuck";
                        assert(rows[0].id == "golive" && rows[0].fix.empty());
                        assert(rows[0].status == (bad ? discord::HealthStatus::warn : s.voice.encoder == "testing" ?
                            discord::HealthStatus::running : discord::HealthStatus::info));
                        const char *detail = s.voice.encoder == "testing" ? "Testing the encoder. This takes a few seconds." :
                            s.voice.encoder == "refused" ? "The encoder didn't work. Check again, or set up Remote Play instead." :
                            s.voice.encoder == "stuck" ? "The encoder is stuck. Restart the PS5." :
                            "Not tested yet. Press Check again.";
                        assert(rows[0].detail == detail);
                        continue;
                    }
                    assert(rows[0].id == "golive" && rows[0].fix.empty());
                    const bool warn = wanted && !ready;
                    assert(rows[0].status == (warn ? discord::HealthStatus::warn : discord::HealthStatus::ok));
                    const std::string problem = method == 1
                        ? "Go Live needs Remote Play, which isn't set up."
                        : "Go Live can't use this PS5's encoder. Set up Remote Play instead.";
                    const bool automatic = method == 0 && s.voice.encoder == "failed" && ready;
                    assert(rows[0].detail == (warn ? problem : automatic ?
                        "Go Live uses Remote Play because the encoder didn't work. Check again to retest." : ""));
                }
        s.prefs.golive_method = 0;
        s.voice.encoder_present = false;
        for (const char *encoder : {"", "testing", "future"})
        {
            s.voice.encoder = encoder;
            assert(discord::golive_health(s).empty()); // old core has no method-0 row
        }
        s.voice.encoder_present = true;
        s.voice.encoder = "testing";
        s.voice.encoder_failed = true;
        s.voice.rp_dummy = {};
        assert(discord::golive_remote_play_wanted(s));
        assert(!discord::golive_problem(s).empty()); // retained failure still needs setup
        s.prefs.golive_method = 1;
        s.voice.rp_dummy = {};
        const auto needs_setup = [&] {
            assert(!discord::golive_problem(s).empty());
        };
        needs_setup();
        auto &dummy = s.voice.rp_dummy;
        dummy.id = "00000200";
        dummy.exists = dummy.activated = dummy.paired = true;
        dummy.remote_play = "on";
        s.voice.rp_use = "00000100";
        needs_setup();
        s.voice.rp_use = dummy.id;
        assert(discord::golive_problem(s).empty());
        dummy.remote_play = "off";
        needs_setup();
        dummy.remote_play.clear();
        needs_setup();
        dummy.remote_play = "on";
        dummy.restart_needed = true;
        needs_setup();
        dummy.restart_needed = false;
        dummy.activated = false; // a pairing file can outlive the account ID
        needs_setup();
        s.prefs.golive_method = 0;
        s.voice.encoder.clear();
        s.voice.encoder_failed = false;
        assert(discord::golive_problem(s).empty());
    }
    // These rows use only known startup/routes; settle time belongs to Shell.
    {
        using discord::AudioOutputStartup;
        using discord::HealthStatus;
        discord::Snapshot s;
        auto rows = discord::audio_health(s, true, true);
        assert(rows.empty() && s.mic_input_failures == 0);
        s.connection = discord::Connection::ready;
        s.overlay_state = "off";
        s.prefs.speaker = 3;
        s.voice.speaker.fallback = true;
        assert(discord::audio_overlay_problem(s).empty() && discord::audio_headset_problem(s).empty());
        assert(discord::audio_health(s, true, true).empty()); // no first voice reply yet
        s.audio_output_startup = AudioOutputStartup::started;
        rows = discord::audio_health(s, false, false);
        assert(rows.size() == 1 && rows[0].id == "sound" && rows[0].status == HealthStatus::ok);
        s.audio_output_startup = AudioOutputStartup::failed;
        rows = discord::audio_health(s, false, false);
        assert(rows.size() == 1 && rows[0].status == HealthStatus::warn && rows[0].fix == "restart");
        assert(rows[0].detail == "Sound in Dcord is unavailable. Restart Dcord.");
        s = {};
        s.connection = discord::Connection::ready;
        s.prefs_loaded = true;
        s.prefs.speaker = s.prefs.microphone = 3; // isolate the overlay from the other direction
        for (bool input : {false, true})
        {
            int &choice = input ? s.prefs.microphone : s.prefs.speaker;
            auto &route = input ? s.voice.microphone : s.voice.speaker;
            for (int pick : {1, 2})
            {
                choice = pick;
                assert(discord::audio_overlay_needed(s));
                choice = 3;
            }
            choice = 0;
            route.effective = "app";
            assert(discord::audio_overlay_needed(s));
            for (const char *state : {"connecting", "scanning"})
            {
                s.bt.state = state;
                s.overlay_state = "stopped";
                assert(!discord::audio_overlay_needed(s) && discord::audio_overlay_problem(s).empty());
                for (const auto &row : discord::audio_health(s, true, true)) assert(row.id != "overlay");
                for (int pick : {1, 2})
                {
                    choice = pick;
                    assert(discord::audio_overlay_needed(s) && !discord::audio_overlay_problem(s).empty());
                }
                choice = 0;
            }
            s.bt.state.clear();
            for (const char *effective : {"bluetooth", "usb_headset", "controller", "remote_play", ""})
            {
                route.effective = effective;
                assert(!discord::audio_overlay_needed(s));
            }
            choice = 3;
        }
        s.prefs.speaker = s.prefs.microphone = 1;
        auto overlay = [&](bool settled) {
            const auto r = discord::audio_health(s, settled, false);
            for (const auto &row : r) assert(row.status == HealthStatus::ok || row.status == HealthStatus::warn);
            return r;
        };
        for (const char *state : {"", "starting", "reloading", "unknown"})
        {
            s.overlay_state = state;
            assert(discord::audio_overlay_problem(s).empty() && overlay(true).empty());
        }
        const std::string load = "Call audio in games needs the overlay. Load it in Settings > Overlay and menus.";
        const std::string reload = "Call audio in games is unavailable. Reload the overlay in Settings.";
        s.overlay_state = "off"; // on purpose
        assert(overlay(true).empty() && discord::audio_overlay_problem(s).empty());
        s.overlay_state = "stopped";
        assert(overlay(false).empty());
        rows = overlay(true);
        assert(rows.size() == 1 && rows[0].id == "overlay" && rows[0].status == HealthStatus::warn);
        assert(rows[0].detail == load && discord::audio_overlay_problem(s) == load);
        for (const char *state : {"running", "outdated"})
        {
            s.overlay_state = state;
            s.overlay_relay = false;
            assert(overlay(false).empty() && discord::audio_overlay_problem(s) == reload);
            rows = overlay(true);
            assert(rows.size() == 1 && rows[0].status == HealthStatus::warn && rows[0].detail == reload);
            s.overlay_relay = true;
            rows = overlay(false);
            assert(rows.size() == 1 && rows[0].status == HealthStatus::ok && rows[0].detail.empty());
        }
        s = {};
        s.connection = discord::Connection::ready;
        s.prefs_loaded = true;
        s.prefs.speaker = s.prefs.microphone = 5; // neither overlay nor headset needed
        assert(discord::audio_health(s, true, true).empty());
        const std::string bt = "Your Bluetooth headset is not connected. Connect it or choose another device.";
        const std::string usb = "Your USB audio device is not connected. Reconnect it or choose another device.";
        const std::string mic = "Your headset's microphone is unavailable. Choose another input.";
        for (bool input : {false, true})
        {
            int &choice = input ? s.prefs.microphone : s.prefs.speaker;
            auto &route = input ? s.voice.microphone : s.voice.speaker;
            for (int pick : {3, 4})
            {
                choice = pick;
                route.fallback = false;
                rows = discord::audio_health(s, false, false);
                assert(rows.size() == 1 && rows[0].id == "headset" && rows[0].status == HealthStatus::ok);
                route.fallback = true;
                assert(discord::audio_health(s, true, false).empty());
                rows = discord::audio_health(s, false, true);
                assert(rows.size() == 1 && rows[0].status == HealthStatus::warn);
                assert(rows[0].detail == (pick == 3 ? bt : usb));
                assert(discord::audio_headset_problem(s) == rows[0].detail);
                if (pick == 3)
                {
                    for (const char *state : {"connecting", "scanning"})
                    {
                        s.bt.state = state;
                        assert(discord::audio_headset_problem(s).empty());
                        assert(discord::audio_health(s, true, true).empty());
                    }
                    s.bt.state = "connected";
                    s.bt.name = "Headset";
                    rows = discord::audio_health(s, false, true);
                    if (input) assert(rows.size() == 1 && rows[0].detail == mic);
                    else assert(rows.empty() && discord::audio_headset_problem(s).empty());
                    s.bt.name.clear();
                }
            }
            choice = 5;
            route.fallback = false;
        }
        s.prefs.speaker = 4;
        s.prefs.microphone = 3;
        s.voice.speaker.fallback = s.voice.microphone.fallback = true;
        s.bt.name = "Headset";
        assert(discord::audio_headset_problem(s) == usb); // output wins mixed failures
        s.prefs.speaker = 3;
        s.prefs.microphone = 4;
        assert(discord::audio_headset_problem(s) == usb); // named output is pending; inspect input
        s.bt.name.clear();
        assert(discord::audio_headset_problem(s) == bt); // genuinely missing output wins
        s.bt.state = "connecting";
        assert(discord::audio_headset_problem(s) == usb); // connecting BT does not hide missing USB input
        s.voice.microphone.fallback = false;
        assert(discord::audio_health(s, true, true).empty());
        s.bt.state = "connected";
        s.bt.name = "Headset";
        s.prefs.speaker = s.prefs.microphone = 3;
        s.voice.speaker.fallback = s.voice.microphone.fallback = true;
        assert(discord::audio_headset_problem(s) == mic); // pending output cannot hide broken mic
        rows = discord::audio_health(s, true, true);
        assert(rows.size() == 1 && rows[0].detail == mic);
        for (const char *state : {"connecting", "scanning"})
        {
            s.bt.state = state;
            assert(discord::audio_headset_problem(s).empty());
            assert(discord::audio_health(s, true, true).empty());
        }
        s.bt.state = "connected";
        s.voice.microphone.fallback = false;
        assert(discord::audio_health(s, true, true).empty()); // healthy input cannot mask pending output
        for (bool input : {false, true})
        {
            s.prefs.speaker = s.prefs.microphone = 4;
            s.voice.speaker.fallback = !input;
            s.voice.microphone.fallback = input;
            s.prefs.usb_out_vid = 1; s.prefs.usb_out_pid = 2;
            s.prefs.usb_in_vid = 3; s.prefs.usb_in_pid = 4;
            s.voice.usb_devices = {{input ? 3 : 1, input ? 4 : 2, "PS5-owned", false, false, true, false, ""}};
            assert(discord::audio_headset_problem(s).empty());
            assert(discord::audio_health(s, true, true).empty());
            ++s.voice.usb_devices[0].vid;
            assert(discord::audio_headset_problem(s) == usb);
            --s.voice.usb_devices[0].vid;
            ++s.voice.usb_devices[0].pid;
            assert(discord::audio_headset_problem(s) == usb);
        }
        s.prefs.usb_out_vid = s.prefs.usb_out_pid = s.prefs.usb_in_vid = s.prefs.usb_in_pid = 0;
        s.voice.usb_devices[0].play = true; // microphone fallback here: a playback-only DAC is no microphone
        assert(discord::audio_headset_problem(s) == usb);
        s.voice.usb_devices[0].record = true;
        assert(discord::audio_headset_problem(s).empty()); // no saved id: the core picks one that fits
        s.voice.usb_devices.clear();
        assert(discord::audio_headset_problem(s) == usb);
        s.prefs_loaded = false; // the core still serves default settings
        s.prefs.speaker = 1;
        s.overlay_state = "off";
        assert(!discord::audio_overlay_needed(s) && !discord::audio_headset_needed(s));
        assert(discord::audio_overlay_problem(s).empty() && discord::audio_headset_problem(s).empty());
        assert(discord::audio_health(s, true, true).empty());
        s.audio_output_startup = AudioOutputStartup::failed;
        rows = discord::audio_health(s, true, true);
        assert(rows.size() == 1 && rows[0].id == "sound" && rows[0].status == HealthStatus::warn);
    }
    assert(discord::mic_display_level(0.8f, 0) == 0.0f);
    assert(discord::mic_display_level(0.4f, 5) == 0.4f);
    assert(discord::mic_display_level(0.4f, 10) == 0.8f);
    assert(discord::mic_display_level(0.8f, 10) == 1.0f);
    assert(discord::mic_display_level(-0.1f, 5) == 0.0f);
    for (int quality = 0; quality < 4; quality++) {
        const auto row = screens::bitrate_row(quality, 0);
        assert(row.value == "Auto" && row.level == 0);
        assert(row.count == (quality < 2 ? 10 : 20));
        assert(row.desc.find("Recommended") == std::string::npos);
        const auto manual = screens::bitrate_row(quality, 19);
        assert(manual.value == (quality < 2 ? "10 Mbit/s" : "20 Mbit/s"));
    }
    // A request target is short-lived, never inferred from focus or a connected address.
    {
        discord::Bluetooth b;
        const discord::Bluetooth::Device old_device{"old", "Old headset", true};
        const discord::Bluetooth::Device new_device{"new", "New headset", false};
        b.state = "connecting";
        assert(screens::bt_pending_valid(b, "old", 1.0f, 20.0f));
        assert(!screens::bt_pending_valid(b, "old", 20.0f, 20.0f));
        assert(!screens::bt_pending_valid(b, "", 1.0f, 20.0f));
        assert(screens::bt_row_connecting(b, old_device, "old"));
        assert(!screens::bt_row_connecting(b, new_device, "old"));
        b.addr = "new";
        assert(!screens::bt_pending_valid(b, "old", 1.0f, 20.0f));
        assert(!screens::bt_row_connecting(b, old_device, "old"));
        b.addr.clear();
        for (const char *state : {"off", "idle", "connected"}) {
            b.state = state;
            assert(!screens::bt_pending_valid(b, "old", 1.0f, 20.0f));
            assert(!screens::bt_row_connecting(b, old_device, "old"));
        }
        b.state = "scanning";
        assert(screens::bt_pending_valid(b, "old", 1.0f, 20.0f));
        assert(!screens::bt_row_connecting(b, old_device, "old"));
        b.state = "connecting";
        assert(!screens::bt_row_connecting(b, old_device, "")); // later auto-connect has no old target
        b.connecting_addr = "new"; // realistic tour target, with addr/name empty
        assert(screens::bt_row_connecting(b, new_device, ""));
        assert(!screens::bt_row_connecting(b, old_device, "old"));
    }
    // Exercise the same pending-choice state used by SettingsScreen. Browsing
    // never applies a value: only picked asks the caller to save option.
    {
        using Event = screens::SettingsDropdown::Event;
        screens::SettingsDropdown drop;
        hui::InputFrame input;
        auto nav = [&](hui::Direction direction, int count = 3) {
            input = {};
            input.nav = direction;
            return drop.handle(input, "test_choice", count);
        };
        auto press = [&](hui::Action action, int count = 3) {
            input = {};
            input.pressed = hui::action_bit(action);
            return drop.handle(input, "test_choice", count);
        };
        assert(!drop.open && press(hui::Action::confirm) == Event::none);
        drop.begin("test_choice", 3, 1);
        assert(drop.open && drop.option == 1);
        assert(nav(hui::Direction::down) == Event::moved && drop.option == 2);
        assert(nav(hui::Direction::down) == Event::moved && drop.option == 0);
        assert(nav(hui::Direction::up) == Event::moved && drop.option == 2);
        assert(nav(hui::Direction::left) == Event::none && drop.option == 2 && drop.open);
        assert(nav(hui::Direction::right) == Event::none && drop.option == 2 && drop.open);
        assert(press(hui::Action::back) == Event::closed && !drop.open);
        drop.begin("test_choice", 3, 1); // reopening starts at saved value, discards cancelled highlight
        assert(drop.option == 1);
        assert(nav(hui::Direction::down) == Event::moved);
        assert(press(hui::Action::confirm) == Event::picked && !drop.open && drop.option == 2);
        drop.begin("test_choice", 3, 2);
        assert(press(hui::Action::confirm) == Event::picked && drop.option == 2); // unchanged pick
        drop.begin("test_choice", 20, 19);
        assert(nav(hui::Direction::down, 20) == Event::moved && drop.option == 0);
        for (int i = 1; i < 20; ++i) {
            assert(nav(hui::Direction::down, 20) == Event::moved && drop.option == i);
        }
        assert(press(hui::Action::confirm, 10) == Event::closed && !drop.open); // option count changed
        drop.begin("test_choice", 1, 0);
        assert(nav(hui::Direction::up, 1) == Event::moved && drop.option == 0);
        assert(press(hui::Action::confirm, 0) == Event::closed && !drop.open);
        drop.begin("test_choice", 3, 1);
        drop = {}; // SettingsScreen::open resets pending state
        assert(!drop.open && drop.option == 0);
    }
    {
        using Event = screens::SettingsDropdown::Event;
        screens::SettingsDropdown drop;
        hui::InputFrame cross;
        cross.pressed = hui::action_bit(hui::Action::confirm);
        char key[] = "bt_handsfree";
        drop.begin(key, 2, 1);
        key[0] = 'x'; // owns the identity, does not retain the caller's buffer
        assert(drop.key == "bt_handsfree" && drop.count == 2);
        assert(drop.handle(cross, "usb_headset", 4) == Event::closed && !drop.open);
        drop.begin("bt_handsfree", 2, 1);
        assert(drop.handle(cross, "overlay_open", 2) == Event::closed && !drop.open); // same count, different key
        drop.begin("bt_handsfree", 2, 1);
        assert(drop.handle(cross, nullptr, 0) == Event::closed && !drop.open);
        drop.begin("golive_bitrate", 20, 19);
        assert(drop.handle(cross, "golive_bitrate", 10) == Event::closed && !drop.open);
        drop.begin("bt_handsfree", 2, 1);
        assert(drop.handle(cross, "bt_handsfree", 2) == Event::picked);
        assert(drop.key == "bt_handsfree" && drop.option == 1);
    }
    // Drive the actual screen state machine with simultaneous pad input and
    // live snapshot changes. No draw path, fonts, or renderer is needed.
    {
        using hui::Action;
        using hui::Direction;
        hui::ui::Fonts fonts;
        hui::app::ArtSet art;
        screens::Ink ink{fonts, art};
        screens::SettingsScreen screen(ink);
        discord::Snapshot snapshot;
        hui::Settings settings;
        hui::ui::Feedback feedback;
        std::vector<discord::Request> requests;
        bool changed = false;
        auto step = [&](Direction nav = Direction::none, std::uint32_t pressed = 0) {
            hui::InputFrame input;
            input.nav = nav;
            input.pressed = pressed;
            feedback.clear();
            requests.clear();
            assert(screen.update(snapshot, input, 0.0f, feedback, requests, settings, changed));
            assert(!changed);
        };
        auto cross = [&] { step(Direction::none, hui::action_bit(Action::confirm)); };
        auto back = [&] { step(Direction::none, hui::action_bit(Action::back)); };
        // Leaving Dcord drops an open question: Cross then asks again instead of signing out.
        screen.open();
        step(Direction::right);
        step(Direction::down); // Account: Sign out
        cross();
        screen.drop_question();
        cross();
        assert(requests.empty());
        cross();
        assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::sign_out);
        // About keeps section and row focus when its shell-owned screen returns.
        snapshot.update.state = "none";
        screen.open();
        for (int i = 0; i < 9; ++i) step(Direction::down);
        step(Direction::right);
        step(Direction::down); // Updates
        step(Direction::down); // System check, immediately after Updates
        cross();
        assert(requests.empty() && screen.take_system_check() && !screen.take_system_check());
        cross(); // no open() on return: the same row still owns Cross
        assert(requests.empty() && screen.take_system_check());
        back(); // still About: right returns to its first row
        step(Direction::right);
        step(Direction::down);
        step(Direction::down);
        cross();
        assert(requests.empty() && screen.take_system_check());
        snapshot.update = {};
        auto has_cue = [&](hui::audio::Cue cue) {
            return std::any_of(feedback.cues.begin(), feedback.cues.end(),
                               [&](const auto &event) { return event.cue == cue; });
        };
        auto headsets = [&](bool manual) {
            screen.open();
            snapshot.prefs.usb_headset = manual ? 2 : 0;
            snapshot.bt.state = "ready";
            snapshot.bt.on = snapshot.bt.enabled = true;
            step(Direction::down); // Voice
            step(Direction::down); // Headsets
            step(Direction::right); // USB headset
            for (int i = 0; i < (manual ? 4 : 3); ++i) step(Direction::down);
            cross(); // Bluetooth call mode
            assert(has_cue(hui::audio::Cue::modal_open) && requests.empty());
        };
        for (bool manual : {false, true}) {
            headsets(manual);
            snapshot.bt.on = false; // opening row disappears beyond the new list's end
            cross();
            assert(requests.empty() && has_cue(hui::audio::Cue::modal_close));
            cross(); // repaired focus opens USB headset, does not pick a stale option
            assert(requests.empty() && has_cue(hui::audio::Cue::modal_open));
            back();
        }
        headsets(true);
        snapshot.prefs.usb_headset = 0; // Manual device row disappears; call mode moves 4 -> 3
        cross();
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_close));
        headsets(false);
        snapshot.prefs.usb_headset = 2; // old index 3 becomes Bluetooth headset (not a choice)
        cross();
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_close));
        headsets(false);
        step(Direction::down, hui::action_bit(Action::confirm)); // dropdown navigation wins over Cross
        assert(requests.empty());
        cross();
        assert(requests.size() == 1 && requests[0].content == "bt_handsfree" && requests[0].value == 1);

        screen.open();
        snapshot.prefs.golive_quality = 0;
        snapshot.prefs.golive_bitrate = 3;
        // Section Down+Cross must only move, then a fresh Cross enters Voice.
        step(Direction::down, hui::action_bit(Action::confirm));
        cross();
        step(Direction::right); // microphone gain slider, proving row focus was not entered early
        assert(requests.size() == 1 && requests[0].content == "mic_gain");
        for (int i = 0; i < 4; ++i) step(Direction::down); // Chat audio to headphones
        cross();
        assert(requests.size() == 1 && requests[0].content == "voice_chat_audio" && requests[0].value == 1);
        back();
        step(Direction::down); // Headsets
        step(Direction::down); // Go Live
        step(Direction::right);
        step(Direction::down, hui::action_bit(Action::confirm)); // only move quality -> bitrate
        assert(requests.empty() && !has_cue(hui::audio::Cue::modal_open));
        cross(); // starts at bitrate 3, not old quality 0
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_open));
        cross(); // same option -> no request
        assert(requests.empty());
        step(Direction::up); // quality
        step(Direction::right, hui::action_bit(Action::confirm)); // quality warning only
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_open));
        cross(); // must reach warning, not a simultaneously opened dropdown
        assert(requests.size() == 1 && requests[0].content == "golive_quality" && requests[0].value == 1);
        cross(); // a new Cross opens choices only after warning is gone
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_open));
        back();
        step(Direction::down); // bitrate
        step(Direction::right, hui::action_bit(Action::confirm));
        assert(requests.size() == 1 && requests[0].content == "golive_bitrate" && requests[0].value == 4);
        assert(!has_cue(hui::audio::Cue::modal_open));
        // A count change with the same key cancels before Cross can save.
        snapshot.prefs.golive_quality = 2;
        snapshot.prefs.golive_bitrate = 19;
        cross();
        assert(has_cue(hui::audio::Cue::modal_open));
        snapshot.prefs.golive_quality = 0;
        cross();
        assert(requests.empty() && has_cue(hui::audio::Cue::modal_close));

        // Confirming the displayed clamp repairs the stored bitrate.
        cross();
        cross();
        assert(requests.size() == 1 && requests[0].content == "golive_bitrate" && requests[0].value == 9);

        // R10-1 + R10-14: draw_bt and update_bt track Bluetooth focus by address;
        // shrinking/reordering must never OOB or silently retarget Confirm/Forget.
        {
            hui::gfx::Font dummy_font;
            fonts.regular.font = fonts.semibold.font = fonts.display.font = &dummy_font;
            screen.open();
            snapshot = {};
            snapshot.bt.state = "idle";
            snapshot.bt.on = snapshot.bt.enabled = true;
            snapshot.bt.devices = {{"aa:bb:cc:dd:ee:01", "First", true}, {"aa:bb:cc:dd:ee:02", "Second", true}};
            step(Direction::down);  // Voice
            step(Direction::down);  // Headsets
            step(Direction::right); // USB headset
            step(Direction::down);  // Bluetooth
            step(Direction::down);  // Bluetooth headset
            cross();                // open headset dialog
            assert(screens::SettingsTestAccess::bt_open(screen) && screens::SettingsTestAccess::bt_at(screen) == 0);
            step(Direction::down);  // focus second headset (bt_at_ == 1)
            assert(screens::SettingsTestAccess::bt_at(screen) == 1);

            // Reorder list [Second, First]: focus follows Second to index 0; Forget/Connect target Second.
            std::swap(snapshot.bt.devices[0], snapshot.bt.devices[1]);
            step(Direction::none, hui::action_bit(Action::north));
            assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::bt &&
                   requests[0].content == "forget" && requests[0].user_id == "aa:bb:cc:dd:ee:02");
            assert(screens::SettingsTestAccess::bt_at(screen) == 0);
            std::swap(snapshot.bt.devices[0], snapshot.bt.devices[1]);
            step(); // focus follows Second back to index 1
            assert(screens::SettingsTestAccess::bt_at(screen) == 1);

            // Shrink device list to 1 before update() runs (Second disappears):
            // must not OOB-read devices[1], must not highlight First, and must not offer Connect/Forget.
            snapshot.bt.devices.pop_back();
            hui::gfx::DrawList list;
            g_focus_outlines = 0;
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 0);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Connect") == g_drawn_hints.end());
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Forget") == g_drawn_hints.end());

            // Confirm and Forget do nothing across multiple frames until user navigates.
            cross();
            assert(requests.empty());
            cross();
            assert(requests.empty());
            step(Direction::none, hui::action_bit(Action::north));
            assert(requests.empty());

            // Navigating adopts First; Forget hint returns for paired First and hides when unpaired.
            step(Direction::down);
            assert(screens::SettingsTestAccess::bt_at(screen) == 0);
            g_focus_outlines = 0;
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Forget") != g_drawn_hints.end());

            snapshot.bt.devices[0].paired = false;
            g_focus_outlines = 0;
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Forget") == g_drawn_hints.end());

            // Empty device list before update(): no OOB, no focus outline, no Forget hint.
            snapshot.bt.devices.clear();
            g_focus_outlines = 0;
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 0);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Forget") == g_drawn_hints.end());

            // R10-9: keep Disconnect-before-Connect; show pending/connecting only after core accepts
            // Connect (no invented grace timer).
            snapshot.bt.devices = {{"aa:bb:cc:dd:ee:01", "First", true}, {"aa:bb:cc:dd:ee:02", "Second", true}};
            snapshot.bt.state = "connected";
            snapshot.bt.addr = "aa:bb:cc:dd:ee:01";
            snapshot.bt.name = "First";
            snapshot.voice_seq = 5;
            step(Direction::down); // First (0) -> Second (1)
            assert(screens::SettingsTestAccess::bt_at(screen) == 1);
            cross();               // switching while First is connected must be refused
            assert(requests.empty() && has_cue(hui::audio::Cue::error));
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());

            // Disconnect First, now idle: pressing Connect emits request ONLY, no pending yet.
            snapshot.bt.state = "idle";
            snapshot.bt.addr.clear();
            snapshot.bt.name.clear();
            cross();
            assert(requests.size() == 1 && requests[0].content == "connect" &&
                   requests[0].user_id == "aa:bb:cc:dd:ee:02");
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(), "Connecting…") == g_drawn_texts.end());

            // Rejected Connect reply: still no pending indicator even if core enters connecting for another peer.
            snapshot.bt_connect = {1, "aa:bb:cc:dd:ee:02", false, snapshot.voice_seq};
            snapshot.bt.state = "connecting";
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());
            snapshot.bt.state = "idle";

            // Accepted Connect reply before next /api/voice poll (stale idle snapshot): shows pending for Second.
            snapshot.bt_connect = {2, "aa:bb:cc:dd:ee:02", true, snapshot.voice_seq};
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen) == "aa:bb:cc:dd:ee:02");
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_bt(screen, snapshot, list, 0.0f);
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(), "Connecting…") != g_drawn_texts.end());
            cross(); // busy while accepted connect is pending
            assert(requests.empty() && has_cue(hui::audio::Cue::error));

            // Idle polls may beat the queued connect command; keep accepted indication.
            snapshot.voice_seq = 6;
            snapshot.bt.message = "ready";
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen) == "aa:bb:cc:dd:ee:02");

            // Fresh post-accept /api/voice poll reports connecting: indicator stays.
            snapshot.voice_seq = 6;
            snapshot.bt.state = "connecting";
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen) == "aa:bb:cc:dd:ee:02");

            // Next /api/voice poll reports idle: indicator clears IMMEDIATELY (no grace timer, dt == 0).
            snapshot.voice_seq = 7;
            snapshot.bt.state = "idle";
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());

            // Explicit failure clears accepted connect even before connecting is observed.
            snapshot.bt_connect = {3, "aa:bb:cc:dd:ee:02", true, snapshot.voice_seq};
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen) == "aa:bb:cc:dd:ee:02");
            snapshot.voice_seq = 8;
            snapshot.bt.state = "idle";
            snapshot.bt.message = "Could not connect. Is the headset on and close by?";
            step();
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());

            snapshot.bt.message = "ready";
            snapshot.bt_connect = {4, "aa:bb:cc:dd:ee:02", true, snapshot.voice_seq};
            step();
            assert(!screens::SettingsTestAccess::bt_connecting_addr(screen).empty());
            assert(screen.update(snapshot, hui::InputFrame{}, 20.0f, feedback, requests, settings, changed));
            assert(screens::SettingsTestAccess::bt_connecting_addr(screen).empty());

            // R10-7: Settings USB picker tracks focus by (vid, pid); removing focused device
            // blocks Confirm until navigation.
            back(); // close BT dialog
            snapshot.prefs.usb_headset = 2; // Manual
            snapshot.prefs.usb_headset_vid = 0;
            snapshot.prefs.usb_headset_pid = 0;
            snapshot.voice.usb_devices = {{0x1111, 0x2222, "USB A", true, true, false, false, ""},
                                          {0x3333, 0x4444, "USB B", true, true, false, false, ""}};
            screen.open();
            step(Direction::down);  // Voice
            step(Direction::down);  // Headsets
            step(Direction::right); // USB headset
            step(Direction::down);  // USB headset device
            cross();                // open USB picker (focuses USB A)
            assert(screens::SettingsTestAccess::usb_open(screen));
            step(Direction::down);  // focus USB B (0x3333:0x4444)

            // Remove USB A above USB B: focus follows USB B to index 0.
            snapshot.voice.usb_devices.erase(snapshot.voice.usb_devices.begin());
            cross();
            assert(requests.size() == 2 && requests[0].content == "usb_headset_vid" && requests[0].value == 0x3333);
            assert(requests[1].content == "usb_headset_pid" && requests[1].value == 0x4444);
            assert(!screens::SettingsTestAccess::usb_open(screen));

            // Reopen with [USB A, USB B], focus USB B, then unplug USB B: Confirm ignored until navigation.
            snapshot.voice.usb_devices = {{0x1111, 0x2222, "USB A", true, true, false, false, ""},
                                          {0x3333, 0x4444, "USB B", true, true, false, false, ""}};
            cross();
            assert(screens::SettingsTestAccess::usb_open(screen));
            step(Direction::down); // focus USB B
            snapshot.voice.usb_devices.pop_back(); // USB B disappears
            g_focus_outlines = 0;
            screens::SettingsTestAccess::draw_usb(screen, snapshot, list);
            assert(g_focus_outlines == 0);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Use") == g_drawn_hints.end());
            cross();
            assert(requests.empty() && screens::SettingsTestAccess::usb_open(screen));
            cross();
            assert(requests.empty() && screens::SettingsTestAccess::usb_open(screen));
            step(Direction::down); // navigate to USB A
            g_focus_outlines = 0;
            screens::SettingsTestAccess::draw_usb(screen, snapshot, list);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_hints.begin(), g_drawn_hints.end(), "Use") != g_drawn_hints.end());
            cross();
            assert(requests.size() == 2 && requests[0].value == 0x1111 && requests[1].value == 0x2222);
            assert(!screens::SettingsTestAccess::usb_open(screen));

            // A press meant for "Set up Remote Play" must not flip the H.265 row that just took its place.
            snapshot = {};
            snapshot.voice.encoder_failed = true;
            snapshot.voice.rp_dummy = {true, true, true, true, false, "00000200"};
            snapshot.voice.rp_dummy.loaded = true;
            snapshot.voice.rp_use = snapshot.voice.rp_dummy.id;
            screen.open();
            for (int i = 0; i < 3; ++i) step(Direction::down); // Go Live
            step(Direction::right);
            for (int i = 0; i < 4; ++i) step(Direction::down); // Set up Remote Play
            step();
            snapshot.voice.rp_dummy.remote_play = "on";
            requests.clear();
            cross();
            assert(requests.empty());
            cross();
            assert(requests.size() == 1 && requests[0].content == "golive_rp_hevc" && requests[0].value == 0);

            // Pairing dialog scrolls when >4 users exist so a dummy at index >= 4 is visible.
            snapshot = {};
            snapshot.prefs.golive_method = 1;
            snapshot.voice.rp_dummy = {true, false, false, false, false, "00000200"};
            snapshot.voice.rp_users = {
                {"00000001", "User 1", true, false, true, "", 0, false},
                {"00000002", "User 2", true, false, false, "", 0, false},
                {"00000003", "User 3", true, false, false, "", 0, false},
                {"00000004", "User 4", true, false, false, "", 0, false},
                {"00000200", "dcord-live-dummy", false, false, false, "", 0, true},
            };
            screen.open();
            step(Direction::down);  // Voice
            step(Direction::down);  // Headsets
            step(Direction::down);  // Go Live
            step(Direction::right); // Stream quality
            step(Direction::down);  // Bitrate
            step(Direction::down);  // Capture method
            step(Direction::down);  // H.265 (Remote Play)
            step(Direction::down);  // Set up Remote Play
            cross();
            assert(screen.take_setup());
            snapshot.voice.rp_dummy.activated = snapshot.voice.rp_dummy.paired = true;
            snapshot.voice.rp_dummy.loaded = true;
            snapshot.voice.rp_dummy.remote_play = "on";
            snapshot.voice.rp_use = snapshot.voice.rp_dummy.id;
            snapshot.voice.rp_users.back().account = snapshot.voice.rp_users.back().paired = true;
            step();                 // the row is another one now: Cross on this frame would not count
            cross();                // open pairing dialog (focus lands on dummy at index 4)
            assert(screens::SettingsTestAccess::pair_user_at(screen) == 4);
            g_focus_outlines = 0;
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_pair(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(),
                             "dcord-live-dummy  · Go Live dummy") != g_drawn_texts.end());
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(), "5 / 5") != g_drawn_texts.end());
            step(Direction::down); // wrap to index 0
            assert(screens::SettingsTestAccess::pair_user_at(screen) == 0);
            g_focus_outlines = 0;
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_pair(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(),
                             "User 1  · on screen") != g_drawn_texts.end());
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(), "1 / 5") != g_drawn_texts.end());
            step(Direction::up); // wrap back to index 4
            assert(screens::SettingsTestAccess::pair_user_at(screen) == 4);
            snapshot.voice.pair_state = "paired";
            cross(); // a saved success must not consume Remove pairing
            cross();
            assert(requests.size() == 1 && requests.front().kind == discord::Request::Kind::remoteplay_unpair &&
                   requests.front().user_id == "00000200");
            snapshot.voice.rp_users.resize(2);
            g_focus_outlines = 0;
            g_drawn_texts.clear();
            screens::SettingsTestAccess::draw_pair(screen, snapshot, list, 0.0f);
            assert(g_focus_outlines == 1);
            assert(std::find(g_drawn_texts.begin(), g_drawn_texts.end(), "User 2") != g_drawn_texts.end());
            back();

            fonts.regular.font = fonts.semibold.font = fonts.display.font = nullptr;
        }
    }
    // Screen-space placement accounts for the row viewport's scroll transform.
    // Long bitrate menus expose every option through a bounded visible window.
    for (int count : {2, 3, 4, 13, 20}) {
        for (float y : {282.0f, 498.0f, 714.0f, 870.0f}) {
            const hui::gfx::Rect anchor{224.0f, y, 1176.0f, 96.0f};
            for (int option = 0; option < count; ++option) {
                const auto drop = screens::dropdown_layout(anchor, count, option);
                assert(drop.rect.y >= screens::kRowY);
                assert(drop.rect.y + drop.rect.h <= screens::kPanelY + screens::kPanelH - 16);
                assert(drop.rect.x >= anchor.x && drop.rect.x + drop.rect.w <= anchor.x + anchor.w);
                assert(drop.visible > 0 && drop.visible <= count && drop.visible <= 8);
                assert(drop.first >= 0 && drop.first + drop.visible <= count);
                assert(option >= drop.first && option < drop.first + drop.visible);
                if (y == 282.0f) assert(drop.rect.y > anchor.y + anchor.h);
                if (y == 870.0f) assert(drop.rect.y + drop.rect.h < anchor.y);
            }
        }
    }
    discord::Snapshot s;
    hui::Settings app;
    assert(s.prefs.overlay && s.prefs.overlay_open == 0 && s.prefs.overlay_combo == 0);
    s.prefs.set("overlay_combo", 1088);assert(s.prefs.overlay_combo == 1088);
    s.overlay_state = "running"; // the Overlay page lists its rows only for a build with an overlay
    for (int mode : {0, 1}) {
        s.prefs.set("overlay_open", mode);
        bool found_open = false, found_hold = false;
        for (const auto &row : screens::rows_for(4, s, app, "test")) {
            if (row.key && !std::strcmp(row.key, "overlay_open")) {
                found_open = true;
                assert(row.title == "Overlay button" && row.level == mode);
                assert(row.value == (mode ? "Circle + L1" : "Hold Options"));
                assert(row.desc.empty());
            }
            if (row.key && !std::strcmp(row.key, "overlay_hold")) {
                found_hold = true;assert(row.title == "Button hold time");
            }
        }
        assert(found_open && found_hold);
    }
    assert(setting_help_text(nullptr) == nullptr);
    assert(setting_help_text("missing") == nullptr);
    assert(setting_help_text("mic_gain") == setting_help_entry("mic_gain")->text); // every row id resolves (below)
    assert(!std::strcmp(setting_help_entry("mic_gain")->title, "Microphone volume"));
    const char *sections[] = {"Account", "Voice", "Headsets", "Go Live", "Overlay and menus", "Notifications",
                              "Sounds and controls", "Privacy", "Appearance", "About"};
    for (int i=0;i<screens::kSectionCount;++i) assert(!std::strcmp(screens::kSections[i].name,sections[i]));
    auto every = s; // with the rows that only show sometimes
    every.prefs.usb_headset = 2;
    every.bt.state = "idle";
    every.bt.on = true;
    every.update.state = "none";
    every.update.previous = "0.1";
    every.prefs.golive_method = 1;
    assert(screens::rows_for(2, every, app, "test").size() > screens::rows_for(2, s, app, "test").size());
    assert(screens::rows_for(9, every, app, "test").size() == screens::rows_for(9, s, app, "test").size() + 2);
    assert(screens::rows_for(8, every, app, "test").empty()); // Appearance: the theme page instead
    assert(setting_help_text("theme"));
    for (int i=0;i<screens::kSectionCount;++i)
        for (const auto &row : screens::rows_for(i, every, app, "test"))
            if (row.act != screens::Act::setup && row.act != screens::Act::pair && !setting_help_text(row.help_id)) {
                std::fprintf(stderr, "no help text: %s > %s\n", sections[i], row.title.c_str());
                assert(false);
            }
    {
        // The theme page: tried on as focus moves, kept by Cross, given up by Circle.
        using hui::Action;
        using hui::Direction;
        hui::ui::Fonts fonts;
        hui::app::ArtSet art;
        const screens::Ink ink{fonts, art};
        screens::SettingsScreen screen(ink);
        std::vector<discord::Request> sent;
        hui::ui::Feedback cues;
        bool changed = false;
        const auto press = [&](Direction nav, Action action = Action::count) {
            hui::InputFrame in;
            in.connected = true;
            in.nav = nav;
            if (action != Action::count)
                in.pressed = hui::action_bit(action);
            assert(screen.update(every, in, 1.0f, cues, sent, app, changed));
        };
        every.prefs.set("theme", 0);
        for (int i = 0; i < 8; ++i)
            press(Direction::down);
        assert(screen.preview() && !screen.preview()->focused); // at a glance, beside the sections
        press(Direction::right);
        press(Direction::right);
        assert(screen.theme(0, true, 0.0f) == theme_in_order(1) && screen.theme(0, false, 0.0f) == 0);
        press(Direction::up);
        press(Direction::right); // the next screen, not the next theme
        assert(screen.preview()->focused && screen.preview()->page > 0.9f);
        assert(screen.theme(0, true, 0.0f) == theme_in_order(1));
        press(Direction::none, Action::back);
        assert(sent.empty() && screen.theme(0, true, 0.0f) == 0);
        press(Direction::none, Action::confirm);
        press(Direction::none, Action::page_prev); // no group before the first
        assert(screen.theme(0, true, 0.0f) == theme_in_order(0));
        press(Direction::none, Action::page_next);
        const int second = screen.theme(0, true, 0.0f);
        assert(std::strcmp(theme_by_id(second)->group, theme_by_id(0)->group) != 0);
        press(Direction::none, Action::page_next);
        press(Direction::none, Action::page_next); // the last group: stays
        press(Direction::none, Action::page_prev);
        assert(screen.theme(0, true, 0.0f) == second);
        press(Direction::none, Action::confirm);
        assert(sent.size() == 1 && sent[0].content == "theme" && sent[0].value == second);
        press(Direction::none, Action::confirm); // open again before the core has answered: still the accepted one
        assert(screen.theme(0, true, 0.0f) == second);
        press(Direction::none, Action::back);
        assert(screen.theme(0, true, 0.0f) == second && sent.size() == 1);
        press(Direction::none, Action::confirm);
        assert(screen.theme(0, true, 6.0f) == second); // no answer while the page is open: given up
        press(Direction::none, Action::back);
        assert(screen.theme(0, true, 0.0f) == 0);
        screen.forget_theme();
        every.prefs.has_theme = false; // an older core could not save it: the page stays shut
        press(Direction::none, Action::confirm);
        press(Direction::right);
        assert(screen.theme(0, true, 0.0f) == 0 && sent.size() == 1);
        every.prefs.has_theme = true;
        press(Direction::up);
        assert(!screen.preview()); // another section
    }
    const auto preview = screens::settings_layout(false), focused = screens::settings_layout(true);
    assert(focused.section_width == 96 && focused.row_width > preview.row_width);
    s.watch_limit = 2; // several pictures in a call: which one is big is a setting then
    assert(std::string(screens::rows_for(1, s, app, "test").back().key) == "call_big_picture");
    s.watch_limit = 0;
    auto voice_rows = screens::rows_for(1, s, app, "test");
    const char *voice[] = {"Microphone volume", "Microphone sensitivity", "Call volume", "Headset volume",
                          "Chat audio to headphones", "Game sound during calls", "Mute TV when using a headset"};
    assert(voice_rows.size()==7);
    for (unsigned i=0;i<voice_rows.size();++i) {
        assert(voice_rows[i].title==voice[i] && voice_rows[i].desc.empty());
        assert(voice_rows[i].help_id==voice_rows[i].key);
    }
    assert(voice_rows[4].kind == screens::Kind::toggle && !voice_rows[4].on && // off by default
           !std::strcmp(voice_rows[4].key, "voice_chat_audio"));
    { // Game cover source: only with a core that knows it, and while the game is shared
        auto n = s;
        n.prefs.share_game = true;
        const auto count = screens::rows_for(7, n, app, "test").size();
        n.prefs.has_game_cover_source = true;
        auto rows = screens::rows_for(7, n, app, "test");
        assert(rows.size() == count + 1 && !std::strcmp(rows[0].key, "share_game"));
        assert(rows[1].kind == screens::Kind::choice && !std::strcmp(rows[1].key, "game_cover_source"));
        assert(rows[1].count == 2 && rows[1].value == "Discord first" && !std::strcmp(rows[1].help_id, "game_cover_source"));
        n.prefs.set("game_cover_source", 1);
        assert(screens::rows_for(7, n, app, "test")[1].value == "Patch sites first");
        n.prefs.set("share_game", 0);
        assert(screens::rows_for(7, n, app, "test").size() == count);
    }
    { // only with a core that knows it; the line above the help says why it is not working now
        auto n = s;
        n.prefs.has_noise_removal = true;
        n.voice.noise_removal_state = "paused";
        auto row = screens::rows_for(1, n, app, "test")[2];
        assert(row.title == "Noise removal (experimental)" && !row.on && row.desc.empty() && !std::strcmp(row.help_id, "noise_removal"));
        n.prefs.set("noise_removal", 1);
        row = screens::rows_for(1, n, app, "test")[2];
        assert(row.on && row.desc.find("paused") != std::string::npos);
        n.voice.noise_removal_state = "off";
        assert(screens::rows_for(1, n, app, "test")[2].desc.find("running in this call") != std::string::npos);
        n.voice.noise_removal_state = "on";
        assert(screens::rows_for(1, n, app, "test")[2].desc.empty());
        n.prefs.has_echo_removal = true;
        n.voice.echo_removal_state = "paused";
        row = screens::rows_for(1, n, app, "test")[2];
        assert(row.title == "Echo removal (experimental)" && !row.on && row.desc.empty() && !std::strcmp(row.help_id, "echo_removal"));
        assert(screens::rows_for(1, n, app, "test")[3].title == "Noise removal (experimental)");
        n.prefs.set("echo_removal", 1);
        row = screens::rows_for(1, n, app, "test")[2];
        assert(row.on && row.desc.find("Echo removal is paused") != std::string::npos);
        n.voice.echo_removal_state = "off";
        assert(screens::rows_for(1, n, app, "test")[2].desc.find("running in this call") != std::string::npos);
    }
    s.prefs.set("voice_chat_audio", 1);
    assert(screens::rows_for(1, s, app, "test")[4].on);
    s.prefs.set("voice_chat_audio", 0);
    assert(screens::focusable(screens::rows_for(7,s,app,"test")[1])); // info rows have help too.
    s.prefs.overlay_open=1;s.prefs.overlay_combo=0;
    assert(screens::rows_for(4,s,app,"test")[2].value=="Not set");
    s.prefs.overlay_combo=0xc00;
    assert(screens::rows_for(4,s,app,"test")[2].value=="L1 + R1");
    s.overlay_relay = false;
    assert(screens::rows_for(4,s,app,"test")[0].desc=="Loaded. Call audio in games is unavailable.");
    s.overlay_relay = true;
    assert(screens::rows_for(4,s,app,"test")[0].desc=="Loaded and ready");
    s.overlay_state = "starting";
    assert(screens::rows_for(4,s,app,"test")[0].desc=="Loading…");
    s.overlay_state = "reloading";
    assert(screens::rows_for(4,s,app,"test")[0].desc=="Reloading the home screen…");
    s.overlay_state = "running";
    const char *overlay_keys[] = {"overlay", "overlay_menu", "overlay_open", "overlay_hold", "control_center", "overlay_glance",
                                  "overlay_card_style", "overlay_card_opacity",
                                  "overlay_card_corner", "overlay_pill_corner", "overlay_load_on_start"};
    s.prefs.set("overlay_glance",0);
    auto overlay_rows=screens::rows_for(4,s,app,"test");
    assert(overlay_rows.size()==12 && !std::strcmp(overlay_rows[11].help_id,"reload_overlay"));
    assert(overlay_rows[1].on && overlay_rows[1].help_id && overlay_rows[4].on && overlay_rows[4].help_id);
    s.prefs.set("control_center",0);
    assert(!screens::rows_for(4,s,app,"test")[4].on);
    {
        // The welcome's cards offer settings, not the lines that say why there is none.
        discord::Snapshot bare = s;
        for (const char *state : {"", "unavailable", "idle"})
        {
            bare.bt = {};
            bare.bt.state = state;
            assert(screens::setting_value(bare, 2, "bluetooth").has_value() == !std::strcmp(state, "idle"));
            assert(!screens::setting_value(bare, 2, "bt_device") && screens::setting_value(bare, 2, "usb_headset"));
        }
    }
    s.prefs.set("control_center",1);
    for(unsigned i=0;i<11;++i) assert(!std::strcmp(overlay_rows[i].key,overlay_keys[i]));
    assert(overlay_rows[6].value=="Full" && overlay_rows[6].count==3 && screens::focusable(overlay_rows[6]));
    assert(overlay_rows[7].value=="100%" && overlay_rows[7].count==5 && screens::focusable(overlay_rows[7]));
    s.prefs.set("overlay_card_style",2);
    s.prefs.set("overlay_card_opacity",4);
    s.prefs.set("overlay_glance",1);
    overlay_rows=screens::rows_for(4,s,app,"test");
    assert(overlay_rows[6].value=="Avatar only" && overlay_rows[7].value=="None");
    s.prefs.set("overlay_menu",0); // no menu, no button to open it with
    overlay_rows=screens::rows_for(4,s,app,"test");
    assert(overlay_rows.size()==10 && !std::strcmp(overlay_rows[2].key,"control_center"));
    s.prefs.set("overlay_menu",1);
    s.prefs.has_overlay_menu=false; // an older core could not save it
    assert(!std::strcmp(screens::rows_for(4,s,app,"test")[1].key,"overlay_open"));
    s.prefs.has_overlay_menu=true;
    s.prefs.overlay=false;
    overlay_rows=screens::rows_for(4,s,app,"test"); // no overlay, no menu in it
    assert(overlay_rows.size()==9 && !std::strcmp(overlay_rows[1].key,"control_center"));
    s.prefs.overlay=true;
    s.bt.state="ready";s.bt.enabled=true;s.bt.on=false;
    auto headsets=screens::rows_for(2,s,app,"test");
    assert(headsets.size()==2 && headsets.back().title=="Bluetooth");
    s.bt.on=true;s.bt.adapter="USB adapter";s.bt.name="AirPods";s.bt.route="airpods";
    headsets=screens::rows_for(2,s,app,"test");
    assert(headsets.size()==4 && headsets[1].desc=="USB adapter");
    assert(headsets[2].title=="Bluetooth headset" && headsets[2].desc=="Sound and mic in high quality");
    assert(headsets[3].title=="Bluetooth call mode");
    s.bt={};
    s.prefs.golive_method = 0;
    {
        auto gl = screens::rows_for(3, s, app, "test");
        assert(gl.size() == 4 && !std::strcmp(gl[2].key, "golive_method") && gl[2].value == "Automatic");
        assert(!std::strcmp(gl[3].key, "golive_h265") && gl[3].kind == screens::Kind::toggle);
        assert(gl[3].title == "H.265 (encoder, experimental)" && !gl[3].on); // encoder H.265 defaults off
        assert(setting_help_entry("golive_method"));
        s.voice.rp_dummy.loaded = true;
    }
    for (const char *encoder : {"", "ok", "failed", "testing"})
    {
        s.voice.encoder = encoder;
        s.voice.encoder_failed = s.voice.encoder == "failed" || s.voice.encoder == "testing";
        const auto gl = screens::rows_for(3, s, app, "test");
        assert(gl.size() == (s.voice.encoder_failed ? 5u : 4u));
        assert(!std::strcmp(gl[3].key, "golive_h265"));
        if (gl.size() == 5) assert(gl[4].title == "Set up Remote Play" && gl[4].value == "Create user");
    }
    s.voice.encoder.clear();
    s.prefs.golive_method = 1;
    s.voice.rp_dummy = {true, false, false, false, false, "00000200"};
    s.voice.rp_dummy.loaded = true;
    {
        auto gl = screens::rows_for(3, s, app, "test");
        assert(gl.size() == 5 && !std::strcmp(gl[2].key, "golive_method") && gl[2].value == "Remote Play");
        // Remote Play shows its own H.265 switch, on by default.
        assert(gl[3].title == "H.265 (Remote Play)" && !std::strcmp(gl[3].key, "golive_rp_hevc") && gl[3].on);
        assert(setting_help_entry("golive_rp_hevc") &&
               std::strstr(setting_help_entry("golive_rp_hevc")->text, "Turn it off"));
        assert(gl[3].desc.empty());
        const auto *hevc_help = setting_help_entry("golive_h265");
        assert(hevc_help && std::strstr(hevc_help->text, "Discord desktop app") &&
               std::strstr(hevc_help->text, "Turning it on tests it") &&
               std::strstr(hevc_help->text, "never loads") && std::strstr(hevc_help->text, "next stream") &&
               std::strstr(hevc_help->text, "it stays off and Go Live uses H.264"));
        assert(gl[3].kind == screens::Kind::toggle && gl[3].act == screens::Act::pref);
        s.prefs.set("golive_rp_hevc", 0);
        assert(!screens::rows_for(3, s, app, "test")[3].on);
        s.prefs.set("golive_rp_hevc", 1);
        assert(gl[4].title == "Set up Remote Play" && gl[4].value == "Activate" &&
               gl[4].act == screens::Act::setup && gl[4].help_id);
    }
    s.voice.rp_dummy = {true, true, true, true, false, "00000200"};
    s.voice.rp_dummy.loaded = true;
    s.voice.rp_dummy.remote_play = "on";
    s.voice.rp_use = "00000100";
    assert(screens::rows_for(3, s, app, "test")[4].value == "Pair");
    s.voice.rp_use = "00000200";
    assert(screens::rows_for(3, s, app, "test")[4].value == "Ready");
    s.voice.rp_dummy.activated = false;
    assert(screens::rows_for(3, s, app, "test")[4].value == "Activate");
    s.voice.rp_use.clear();
    s.voice.rp_dummy = {};
    s.prefs.golive_method = 0;
    s.prefs.speaker = s.prefs.microphone = 2;
    for (bool input : {false, true}) {
        const auto devices = discord::audio_devices(s, input);
        assert(discord::audio_device_selected(s, input, devices) == 1);
        for (const auto &device : devices) assert(device.choice != 2);
    }
    s.prefs.speaker = 3;
    s.prefs.microphone = 1;
    s.voice.speaker = {3, "bluetooth", false};
    s.voice.microphone = {1, "app", false};
    auto rows = screens::rows_for(2, s, app, "test");
    assert(rows[0].title == "USB headset");
    for (const auto &row : rows) assert(row.title != "Speaker" && row.title != "Microphone");
    for (int mode = 0; mode < 4; mode++) {
        s.prefs.set("usb_headset", mode);
        rows = screens::rows_for(2, s, app, "test");
        assert(rows[0].level == mode && rows[0].value == screens::kUsbModes[mode]);
        assert(rows.size() == (mode == 2 ? 3u : 2u));
        assert(rows.back().title == "Bluetooth");
        for (const auto &row : rows) assert(!row.key || std::strcmp(row.key, "controller_audio"));
        if (mode == 2) assert(rows[1].title == "USB headset device" && rows[1].value == "None");
    }
    s.prefs.set("usb_headset", 2);
    s.prefs.set("usb_headset_vid", 0x1234);
    s.prefs.set("usb_headset_pid", 0x5678);
    rows = screens::rows_for(2, s, app, "test");
    assert(rows[1].value == "USB audio 1234:5678" && rows[1].desc == "Not connected");
    auto choices = screens::usb_choices(s);
    assert(choices.size() == 1 && choices[0].vid == 0x1234 && choices[0].pid == 0x5678);
    s.voice.usb_devices.push_back({0x1234, 0x5678, "Desk headset", true, true, true, false,
                                 "PS5 is using it; taken during calls"});
    choices = screens::usb_choices(s);
    assert(choices.size() == 1); // Connected saved device appears once, even when PS5-owned.
    rows = screens::rows_for(2, s, app, "test");
    assert(rows[1].value == "Desk headset" && rows[1].desc == "PS5 is using it; taken during calls");
    s.voice.usb_devices[0].reason = "Replug to use again";
    rows = screens::rows_for(2, s, app, "test");
    assert(rows[1].desc == "Replug to use again");
    s.voice.usb_devices[0].ps5 = false;
    s.voice.usb_devices[0].active = true;
    s.voice.usb_devices[0].reason.clear();
    rows = screens::rows_for(2, s, app, "test");
    assert(rows[1].desc == "In use");
    s.prefs.set("usb_out_vid", 0x1234);
    s.prefs.set("usb_out_pid", 0x5678);
    s.prefs.set("speaker", 4);
    s.prefs.set("microphone", 3);
    assert(s.prefs.speaker == 4 && s.prefs.microphone == 3);
    auto input = discord::audio_devices(s, true), output = discord::audio_devices(s, false);
    assert(input.size() == 3 && output.size() == 3);
    assert(input[0].name == "Automatic" /* microphone 3 picked */ && output[1].name == "TV / Controller");
    assert(input[1].name == "TV / Controller" && input[1].choice == 1);
    assert(input[2].name == "Desk headset" && input[2].choice == 4);
    s.bt.name = "AirPods Pro";
    s.bt.mic = "off"; // Available mic can start when selected.
    s.voice.controller_available = true;
    s.voice.usb_devices.push_back({1, 2, "USB mic", false, true, false, false, ""});
    s.voice.usb_devices.push_back({3, 4, "USB DAC", true, false, false, false, ""});
    input = discord::audio_devices(s, true); output = discord::audio_devices(s, false);
    assert(input.size() == 5 && output.size() == 5);
    assert(input[2].name == "AirPods Pro" && input[3].name == "Desk headset");
    assert(input.back().name == "USB mic" && output.back().name == "USB DAC");
    assert(discord::audio_device_selected(s, true, input) == 2);
    assert(discord::audio_device_selected(s, false, output) == 3);
    s.bt.mic = "failed";
    input = discord::audio_devices(s, true);
    assert(input[2].name == "Desk headset" && discord::audio_device_selected(s, true, input) == 0);
    s.prefs.microphone = 4;
    s.prefs.set("usb_out_vid", 3); s.prefs.set("usb_out_pid", 4);
    s.prefs.set("usb_in_vid", 1); s.prefs.set("usb_in_pid", 2);
    assert(discord::audio_device_selected(s, true, input) == 3);
    assert(discord::audio_device_selected(s, false, output) == 4);
    assert(s.prefs.usb_headset_vid == 0x1234 && s.prefs.usb_headset_pid == 0x5678);
    s.prefs.microphone = 1;
    assert(discord::audio_device_selected(s, true, input) == 1 && input[1].name == "TV / Controller");
    for (int mode = 0; mode < 4; ++mode) {
        s.prefs.usb_headset = mode;
        s.voice.usb_devices[0].ps5 = true;
        for (bool recording : {false, true}) {
            const auto devices = discord::audio_devices(s, recording);
            bool found = false;
            for (const auto &device : devices) found |= device.name == "Desk headset";
            assert(found == (mode == 1 || mode == 2));
            if (mode == 3)
                for (const auto &device : devices) assert(device.choice != 4);
        }
    }
    s.voice.controller_available = false;
    s.bt.name.clear(); s.voice.usb_devices.clear();
    input = discord::audio_devices(s, true); output = discord::audio_devices(s, false);
    assert(input.size() == 2 && output.size() == 2);
    assert(discord::audio_device_selected(s, false, output) == 0);
    // Automatic remains choice 0, but names the effective route independently per direction.
    s.prefs.speaker = s.prefs.microphone = 0;
    s.voice.speaker.effective = "usb_headset";
    s.voice.microphone.effective = "bluetooth";
    s.bt.name = "AirPods Pro";
    s.voice.usb_devices = {{1, 2, "Desk mic", false, true, false, true, "", false, true},
                           {3, 4, "ddHiFi DAC", true, false, false, true, "", true, false}};
    output = discord::audio_devices(s, false); input = discord::audio_devices(s, true);
    assert(output[0].choice == 0 && output[0].name == "Automatic (ddHiFi DAC)");
    assert(input[0].name == "Automatic (AirPods Pro)");
    assert(discord::audio_device_selected(s, false, output) == 0);
    s.voice.microphone.effective = "usb_headset";
    assert(discord::audio_devices(s, true)[0].name == "Automatic (Desk mic)");
    s.voice.speaker.effective = "remote_play";
    assert(discord::audio_devices(s, false)[0].name == "Automatic (TV / Controller)");
    s.prefs.speaker = 1; // a device picked: Automatic names nothing (it would route elsewhere)
    assert(discord::audio_devices(s, false)[0].name == "Automatic");
    s.prefs.speaker = 0;
    s.voice.speaker.effective.clear();
    assert(discord::audio_devices(s, false)[0].name == "Automatic");
    s.voice.speaker.effective = "usb_headset";
    s.voice.usb_devices[1].active_out = false;
    assert(discord::audio_devices(s, false)[0].name == "Automatic");
    s.voice.speaker.effective = "bluetooth";
    s.bt.name = std::string(26, 'x') + "é long"; // UTF-8 crosses the device-name limit.
    const auto label = discord::audio_devices(s, false)[0].name;
    assert(label == "Automatic (" + std::string(26, 'x') + ")" && label.size() < 40);
    // A closed row names the device in use when the core could not use the saved one.
    for (bool in : {false, true}) {
        auto &route = in ? s.voice.microphone : s.voice.speaker;
        s.bt.name = "WH-1000XM4";
        s.prefs.speaker = s.prefs.microphone = 1;
        route = {1, "app", false};
        assert(discord::audio_device_shown(s, in) == "TV / Controller");
        route = {1, "bluetooth", true}; // overlay not loaded: calls moved to the headset
        assert(discord::audio_device_shown(s, in) == "WH-1000XM4");
        assert(discord::audio_device_selected(s, in, discord::audio_devices(s, in)) == 1); // the choice stays
        route = {1, "usb_headset", true}; // device not listed yet: keep the saved name
        s.voice.usb_devices.clear();
        assert(discord::audio_device_shown(s, in) == "TV / Controller");
        s.prefs.speaker = s.prefs.microphone = 0;
        route = {0, "bluetooth", false};
        assert(discord::audio_device_shown(s, in) == "WH-1000XM4");
    }
    // About gets two more rows once the settings are read. Cross on that frame was meant for the old one.
    {
        hui::ui::Fonts fonts;
        hui::app::ArtSet art;
        const screens::Ink ink{fonts, art};
        screens::SettingsScreen screen(ink);
        discord::Snapshot s;
        s.connection = discord::Connection::ready;
        s.prefs.has_overlay_menu = true;
        s.update.previous = "0.9";
        s.update.state = "none";
        hui::Settings app;
        hui::ui::Feedback cues;
        std::vector<discord::Request> sent;
        bool changed = false;
        hui::InputFrame none, cross;
        cross.pressed = hui::action_bit(hui::Action::confirm);
        screen.open_at(9, "previous_version");
        assert(screen.update(s, none, 0.0f, cues, sent, app, changed));
        s.prefs_loaded = true;
        assert(screen.update(s, cross, 0.0f, cues, sent, app, changed));
        assert(screen.take_pages() == screens::SettingsScreen::Pages::none);
        assert(screen.update(s, cross, 0.0f, cues, sent, app, changed)); // now it is the row on screen
        assert(screen.take_pages() == screens::SettingsScreen::Pages::news);
        // From a page of the app Circle leaves at once; back in About it goes to the sections first.
        hui::InputFrame circle;
        circle.pressed = hui::action_bit(hui::Action::back);
        screen.open_at(9, "whats_new");
        assert(!screen.update(s, circle, 0.0f, cues, sent, app, changed));
        screen.open_at(9, "release_notes");
        assert(screen.update(s, cross, 0.0f, cues, sent, app, changed));
        assert(screen.take_pages() == screens::SettingsScreen::Pages::notes);
        screen.open_at(9, "whats_new", false);
        assert(screen.update(s, cross, 0.0f, cues, sent, app, changed));
        assert(screen.take_pages() == screens::SettingsScreen::Pages::news);
        assert(screen.update(s, circle, 0.0f, cues, sent, app, changed));
        assert(!screen.update(s, circle, 0.0f, cues, sent, app, changed));
    }
    puts("Audio settings: dropdown identity/count invalidation, simultaneous input priority, pending/pick/cancel/wrap and placement, route choices/fallbacks, dynamic call devices, USB direction fallback, four USB modes, Manual saved/disconnected/PS5-owned devices passed");
}
