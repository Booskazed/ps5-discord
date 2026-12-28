// ps5-discord - Settings (framework frame 11).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Section focus shows a list and row preview. Row focus shows an icon rail,
// wider rows and contextual help; descriptions never appear inside rows.
// Controls are cards; facts (who is signed in, the version) stay plain text.
// Every row can receive focus for help. D-pad up/down moves, right (or Cross) enters the rows, left or Circle
// leaves them; on a slider or a choice left/right change it. Cross opens choices. Circle on the sections
// leaves the screen.

#include "screens/settings.hpp"
#include "../../../src/settings_help_lookup.h"
#include "../../../overlay/src/app/overlay_buttons.hpp"
#include "../../../src/languages.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "core/save_file.hpp"
#include "core/version.hpp"
#include "discord/golive_health.hpp"
#include "discord/golive_setup.hpp"
#include "screens/style.hpp"
#include "core/i18n.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

enum class Act
{
    none,
    pair,
    setup,
    sign_out,
    quit,
    system_check,
    news,
    notes,
    start,
    update, // Check for updates, or open the update dialog
    restore, // the previous version back (asks first)
    pref, // a console-side setting (Row::key, discord::Prefs)
    bt_power,
    bt_devices, // the headset dialog
    usb_devices, // the Manual USB headset device picker
    overlay_reload,
    ui_volume,
    sfx_volume,
    motion,
    swap,
};

enum class Kind
{
    info,   // text only
    value,  // a value at the right, with a chevron when it opens something
    choice, // one of a few values, left/right picks
    toggle,
    slider, // 0..10, shown as a percentage
    button,
};

struct Row
{
    Kind kind = Kind::info;
    std::string title, desc, value;
    int level = 0;
    bool on = false;
    bool soon = false; // not in this build: drawn faint, not focusable
    Act act = Act::none;
    int percent = 10;   // a slider's step in percent
    bool meter = false; // live mic level, shown in the help pane during a call
    const char *key = nullptr;             // Act::pref: the setting
    const char *const *options = nullptr;  // a choice's values, level indexes them
    int count = 0;
    const char *help_id = nullptr;
};

constexpr const char *kOverlayOpen[] = {TN("Hold Options"), TN("Custom buttons")};
// Prefs::golive_quality. Remote Play streams 1080p at most.
constexpr const char *kQualities[] = {TN("720p · 30 fps"), TN("720p · 60 fps"), TN("1080p · 30 fps"), TN("1080p · 60 fps")};
constexpr const char *kMethods[] = {TN("Automatic"), TN("Remote Play")};
// Prefs::golive_bitrate: 0 is Auto (Nitro-aware in the core), level n
// is n + 1 Mbit/s. Custom stops at what the stream tells Discord it may send: 10 Mbit/s at 720p,
// 20 at 1080p (src/stream.c max_bitrate).
constexpr const char *kBitrates[] = {TN("Auto"),        TN("2 Mbit/s"),  TN("3 Mbit/s"),  TN("4 Mbit/s"),  TN("5 Mbit/s"),
                                     "6 Mbit/s",    "7 Mbit/s",  "8 Mbit/s",  "9 Mbit/s",  "10 Mbit/s",
                                     "11 Mbit/s",   "12 Mbit/s", "13 Mbit/s", "14 Mbit/s", "15 Mbit/s",
                                     "16 Mbit/s",   "17 Mbit/s", "18 Mbit/s", "19 Mbit/s", "20 Mbit/s"};

Row bitrate_row(int quality, int level)
{
    const int q = std::clamp(quality, 0, 3);
    const int count = q >= 2 ? 20 : 10; // up to 20 or 10 Mbit/s
    Row r{Kind::choice, T("Bitrate"), "", "", 0};
    r.level = std::clamp(level, 0, count - 1);
    r.value = T(kBitrates[r.level]);
    r.desc = T("Auto adjusts for Nitro. Lower it if viewers stutter. Applies to your next Go Live.");
    r.act = Act::pref;
    r.key = "golive_bitrate";
    r.options = kBitrates;
    r.count = count;
    return r;
}
// Prefs::notify_server and quiet_hours (the core's notify.c has the same hours).
constexpr const char *kServerMessages[] = {TN("Off"), TN("Follow Discord"), TN("All messages")};
// Prefs::bt_handsfree: the headset in calls (overlay/src/app/discord_app.inc says the same).
constexpr const char *kCallModes[] = {TN("High quality"), TN("Low latency")};
// Integer route and USB mode preferences.
constexpr const char *kUsbModes[] = {TN("Automatic"), TN("Always"), TN("Manual"), TN("Off")};
constexpr const char *kUsbHelp[] = {TN("Uses devices the PS5 can't."), TN("Takes PS5-supported devices during calls. Experimental."),
                                    TN("Uses saved device; takes PS5-supported devices during calls. Experimental."), TN("USB audio is off; devices stay listed.")};
// Prefs::call_game_audio: game sound on external headsets during calls.
constexpr const char *kCallGameAudio[] = {TN("Off"), TN("Lowered while talking"), TN("Full")};
// Prefs::overlay_glance.
constexpr const char *kGlance[] = {TN("Off"), TN("While someone talks"), TN("Always")};
constexpr const char *kCardStyle[] = {TN("Full"), TN("Compact"), TN("Avatar only")};
constexpr const char *kLanguages[] = {TN("Automatic"), LANGUAGE_NAMES}; // by languages.h value
constexpr const char *kCardOpacity[] = {"100%", "75%", "50%", "25%", TN("None")};
constexpr const char *kBadgePlaces[] = {TN("Top middle"), TN("Bottom middle")};
constexpr const char *kCardPlaces[] = {TN("Top left"), TN("Top right"), TN("Bottom left"), TN("Bottom right"),
                                       TN("Middle left"), TN("Middle right"), TN("Top middle"), TN("Bottom middle")};
constexpr const char *kHold[] = {"0.3 s", "0.4 s", "0.5 s", "0.6 s", "0.7 s", "0.8 s", "0.9 s",
                                 "1.0 s", "1.1 s", "1.2 s", "1.3 s", "1.4 s", "1.5 s"};
constexpr const char *kQuiet[] = {TN("Off"), "22:00 – 07:00", "23:00 – 08:00", "00:00 – 08:00", "21:00 – 06:00"};
constexpr const char *kGameCoverSources[] = {TN("Discord first"), TN("Patch sites first")};

template <int N>
Row choice_row(const char *title, const char *desc, const char *key, const char *const (&options)[N], int level)
{
    Row r{Kind::choice, title, desc, T(options[std::clamp(level, 0, N - 1)]), std::clamp(level, 0, N - 1)};
    r.act = Act::pref;
    r.key = key;
    r.options = options;
    r.count = N;
    return r;
}

std::string usb_device_label(const discord::UsbAudioDevice &d)
{
    if (!d.name.empty()) return d.name;
    char id[32];
    std::snprintf(id, sizeof id, "USB audio %04x:%04x", d.vid, d.pid);
    return id;
}

std::vector<discord::UsbAudioDevice> usb_choices(const discord::Snapshot &s)
{
    auto devices = s.voice.usb_devices;
    bool found = false;
    for (const auto &d : devices)
        found |= d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid;
    if (!found && (s.prefs.usb_headset_vid || s.prefs.usb_headset_pid))
        devices.push_back({s.prefs.usb_headset_vid, s.prefs.usb_headset_pid, "", false, false, false, false, T("Not connected")});
    return devices;
}

Row toggle_row(const char *title, const char *desc, const char *key, bool on)
{
    Row r{Kind::toggle, title, desc, "", 0, on};
    r.act = Act::pref;
    r.key = key;
    return r;
}

struct Section
{
    const char *name;
    const char *about;
};

constexpr Section kSections[] = {
    {TN("Account"), TN("Who is signed in on this console.")},
    {TN("Voice"), TN("Your microphone and the call's sound.")},
    {TN("Headsets"), TN("USB and Bluetooth headsets for games and calls.")},
    {TN("Go Live"), TN("Streaming your game to the call.")},
    {TN("Overlay and menus"), TN("Your call over your games, without leaving them.")},
    {TN("Notifications"), TN("What shows a banner while you are elsewhere.")},
    {TN("Sounds and controls"), TN("How the app sounds and moves.")},
    {TN("Privacy"), TN("What is kept on the console and who can see it.")},
    {TN("Appearance"), TN("Choose a colour theme for Dcord.")},
    {TN("About"), TN("This build and where it comes from.")},
};
constexpr int kSectionCount = sizeof kSections / sizeof *kSections;
constexpr int kAppearance = 8;

std::vector<Row> build_rows(int section, const discord::Snapshot &s, const hui::Settings &app, const std::string &version)
{
    const discord::Voice &v = s.voice;
    switch (section)
    {
    case 0:
        return {
            {Kind::value, T("Account"), T("Your Discord account on this console."), s.me.name},
            {Kind::button, T("Sign out"),
             s.sign_out_error.empty() ? T("Ends this session with Discord and forgets it here.") : s.sign_out_error,
             T("Sign out"), 0, false, false, Act::sign_out},
            {Kind::button, T("Quit Dcord"),
             T("Stops calls and alerts. To keep them on, start a game or press PS, then Close app on Dcord in the console menu."),
             T("Quit"),
             0, false, false, Act::quit},
        };
    case 1: {
        Row mic{Kind::slider, T("Microphone volume"), T("Your microphone level appears below during a call."), "",
                s.prefs.mic_gain, false, false, Act::pref};
        mic.key = "mic_gain";
        mic.percent = 20;
        mic.meter = v.active();
        Row sensitivity{Kind::slider, T("Microphone sensitivity"), T("Higher picks up quieter speech and more background noise."), "",
                        s.prefs.mic_sensitivity, false, false, Act::pref};
        sensitivity.key = "mic_sensitivity";
        Row heard{Kind::slider, T("Call volume"),
                  T("How loud the others sound to you."), "",
                  s.prefs.call_volume, false, false, Act::pref};
        heard.key = "call_volume";
        heard.percent = 20;
        Row headphones{Kind::slider, T("Headset volume"),
                       T("Bluetooth and USB headphones. TV / Controller uses the PS5 volume."), "",
                       s.prefs.headset_volume, false, false, Act::pref};
        headphones.key = "headset_volume";
        std::vector<Row> rows = {mic, sensitivity, heard, headphones,
                toggle_row(T("Chat audio to headphones"), "", "voice_chat_audio", s.prefs.voice_chat_audio),
                choice_row(T("Game sound during calls"), "", "call_game_audio", kCallGameAudio, s.prefs.call_game_audio),
                toggle_row(T("Mute TV when using a headset"), "", "mute_tv", s.prefs.mute_tv)};
        if (s.watch_limit > 1) // with one picture there is nothing to choose
            rows.push_back(choice_row(T("Big picture"), "", "call_big_picture", kBigPictures, s.prefs.call_big_picture));
        if (s.prefs.has_noise_removal) {
            const std::string &state = s.voice.noise_removal_state;
            rows.insert(rows.begin() + 2, toggle_row(T("Noise removal (experimental)"),
                !s.prefs.noise_removal ? "" :
                state == "paused" ? T("Noise removal is paused while your PS5 is busy. It'll come back by itself.") :
                state == "off" ? T("Noise removal isn't running in this call. Turn it off and on to try again.") : "",
                "noise_removal", s.prefs.noise_removal));
        }
        if (s.prefs.has_echo_removal) {
            const std::string &state = s.voice.echo_removal_state;
            rows.insert(rows.begin() + 2, toggle_row(T("Echo removal (experimental)"),
                !s.prefs.echo_removal ? "" :
                state == "paused" ? T("Echo removal is paused while your PS5 is busy. It'll come back by itself.") :
                state == "off" ? T("Echo removal isn't running in this call. Turn it off and on to try again.") : "",
                "echo_removal", s.prefs.echo_removal));
        }
        return rows;
    }
    case 3: {
        const bool auto_remote = s.prefs.golive_method == 0 && v.encoder_failed && discord::golive_remote_play_ready(s);
        std::vector<Row> rows = {
            choice_row(T("Stream quality"), T("From the next Go Live on. Above 720p · 30 fps may need Nitro."),
                       "golive_quality", kQualities, s.prefs.golive_quality),
            bitrate_row(s.prefs.golive_quality, s.prefs.golive_bitrate),
            choice_row(T("Capture method"), auto_remote ? T("Using Remote Play.") : "",
                       "golive_method", kMethods, s.prefs.golive_method),
        };
        const Row remote_h265 = toggle_row(T("H.265 (Remote Play)"), "", "golive_rp_hevc", s.prefs.golive_rp_hevc);
        if (s.prefs.golive_method == 1)
            rows.push_back(remote_h265);
        else // Automatic can use either once Remote Play is set up, so it shows both switches.
        {
            const auto &state = v.encoder_h265;
            const char *desc = state == "testing" ? T("Testing H.265. This takes a few seconds.")
                : state == "refused" ? T("H.265 didn't work on this firmware. Go Live uses H.264.")
                : state == "unknown" ? T("H.265 couldn't be tested. Try again.")
                : state == "untested" ? T("Not tested yet, so Go Live uses H.264. Turn it off and on to test it.")
                : state == "busy" && s.voice.active() ? T("Leave the call to turn on H.265.")
                : state == "unavailable" ? T("There's no H.265 support for this firmware yet. Go Live uses H.264.")
                : state == "stuck" ? T("The encoder is stuck. Restart the PS5.") : "";
            rows.push_back(toggle_row(T("H.265 (encoder, experimental)"), desc, "golive_h265",
                                      s.prefs.golive_h265 || state == "testing"));
            if (discord::golive_remote_play_ready(s)) rows.push_back(remote_h265);
        }
        if (discord::golive_remote_play_offered(s))
        {
            const auto page = discord::setup_page(s);
            rows.push_back({Kind::value, T("Set up Remote Play"), "", T(discord::setup_value(page)), 0, false, false,
                            page == discord::SetupPage::ready ? Act::pair : Act::setup});
            if (page != discord::SetupPage::ready &&
                std::any_of(v.rp_users.begin(), v.rp_users.end(), [](const auto &u) { return u.paired; }))
                rows.push_back({Kind::value, T("Manage pairings"), "", T("Open"), 0, false, false, Act::pair});
        }
        return rows;
    }
    case 2: {
        std::vector<Row> rows = {
            choice_row(T("USB headset"), T(kUsbHelp[std::clamp(s.prefs.usb_headset, 0, 3)]), "usb_headset", kUsbModes, s.prefs.usb_headset),
        };
        if (s.prefs.usb_headset == 2)
        {
            Row device{Kind::value, T("USB headset device"), T("Select a connected USB audio device."), T("None"), 0, false, false, Act::usb_devices};
            for (const auto &d : usb_choices(s))
                if (d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid)
                {
                    device.value = usb_device_label(d);
                    device.desc = d.reason.empty() ? (d.active ? T("In use") : T("Saved USB headset device")) : d.reason;
                    break;
                }
            rows.push_back(device);
        }
        const discord::Bluetooth &b = s.bt;
        if (b.state.empty() || b.state == "unavailable")
        {
            rows.push_back({Kind::info, "Bluetooth", T("Not in this build."), ""});
            return rows;
        }
        Row power{Kind::toggle, "Bluetooth",
                  !b.enabled                    ? T("Off")
                  : b.on                        ? b.adapter
                  : !b.message.empty() && std::isupper(static_cast<unsigned char>(b.message[0])) ? T(b.message)
                                                : T("Starting the adapter…"),
                  "", 0, b.enabled, false, Act::bt_power};
        if (!b.on)
        {
            rows.push_back(power);
            return rows;
        }
        Row headset{Kind::value, T("Bluetooth headset"), "", T("None"), 0, false, false, Act::bt_devices};
        if (!b.name.empty())
        {
            headset.value = b.name;
            headset.desc = b.mic == "failed"       ? T("Its mic did not start, so calls use hands-free")
                           : b.route == "airpods"  ? T("Sound and mic in high quality")
                           : b.route == "a2dp"     ? T("Calls switch it to hands-free")
                                                   : T("Hands-free for this call");
            if (b.delay_ms > 0 && b.route != "hands-free")
                headset.desc += " · " + Tf("{0} ms delay", {std::to_string(b.delay_ms)});
        }
        else if (b.state == "connecting")
            headset.value = T("Connecting…"), headset.desc = T("A paired headset is coming on.");
        else
            headset.desc = T("Select to connect or pair one.");
        rows.insert(rows.end(), {power, headset});
        rows.push_back(choice_row(T("Bluetooth call mode"), "", "bt_handsfree", kCallModes, s.prefs.bt_handsfree ? 1 : 0));
        return rows;
    }
    case 4: {
        const std::string &st = s.overlay_state;
        if (st.empty())
            return {{Kind::info, T("Overlay"), T("Not in this build."), ""}};
        Row on = toggle_row(T("Overlay"),
                            !s.prefs.overlay      ? T("Off")
                            : st == "running"     ? (s.overlay_relay ? T("Loaded and ready") : T("Loaded. Call audio in games is unavailable."))
                            : st == "outdated"    ? T("An update is ready. Reload it below.")
                            : st == "starting"    ? T("Loading…")
                            : st == "reloading"   ? T("Reloading the home screen…")
                                                  : T("Not loaded. Reload it below."),
                            "overlay", s.prefs.overlay);
        Row reload{Kind::button, T("Reload overlay"),
                   st == "reloading" ? T("Reloading the home screen…") : "",
                   T("Reload"), 0, false, false, Act::overlay_reload}; // the core refuses one while reloading
        Row open = choice_row(T("Overlay button"), "", "overlay_open", kOverlayOpen, s.prefs.overlay_open);
        if (s.prefs.overlay_open) {
            char names[512];
            oui::combo_text(s.prefs.overlay_combo, names, sizeof names);
            open.value = names;
        }
        std::vector<Row> rows{on};
        if (s.prefs.overlay && s.prefs.has_overlay_menu) // the menu is part of the overlay
            rows.push_back(toggle_row(T("Overlay menu"), "", "overlay_menu", s.prefs.overlay_menu));
        if (s.prefs.overlay && s.prefs.overlay_menu) // without the menu there is nothing to open
        {
            rows.push_back(open);
            rows.push_back(choice_row(T("Button hold time"), "", "overlay_hold", kHold, s.prefs.overlay_hold));
        }
        for (Row &row : std::vector<Row>{
            toggle_row(T("Control Center menu"), "", "control_center", s.prefs.control_center),
            choice_row(T("Speaker card"), "", "overlay_glance", kGlance, s.prefs.overlay_glance),
            choice_row(T("Card style"), "", "overlay_card_style", kCardStyle, s.prefs.overlay_card_style),
            choice_row(T("Background opacity"), "", "overlay_card_opacity", kCardOpacity, s.prefs.overlay_card_opacity),
            choice_row(T("Speaker card position"), "", "overlay_card_corner", kCardPlaces, s.prefs.overlay_card_corner),
            choice_row(T("Live badge position"), "", "overlay_pill_corner", kBadgePlaces, s.prefs.overlay_pill_corner),
            toggle_row(T("Load when Dcord starts"), "", "overlay_load_on_start", s.prefs.overlay_load_on_start),
            reload,
        })
            rows.push_back(std::move(row));
        return rows;
    }
    case 5:
        return {
            toggle_row(T("DMs and mentions"), T("DMs and @mentions. Chats muted in Discord stay quiet."), "notify_dm", s.prefs.notify_dm),
            choice_row(T("Server messages"), T("As in Discord follows each server's notification setting."),
                       "notify_server", kServerMessages, s.prefs.notify_server),
            toggle_row(T("Notifications while gaming"), T("When a game covers the app, the PS5 shows who wrote."),
                       "notify_system", s.prefs.notify_system),
            toggle_row(T("Notifications while streaming"), T("Off hides notifications and message cards."), "notify_live",
                       s.prefs.notify_live),
            choice_row(T("Quiet hours"), T("No sounds and no PS5 alerts; banners in the app still show."), "quiet_hours",
                       kQuiet, s.prefs.quiet_hours),
        };
    case 6:
    {
        std::vector<Row> items{
            {Kind::slider, T("Navigation sounds"), T("Moving around, selecting and going back."), "", app.ui_volume, false, false,
             Act::ui_volume},
            {Kind::slider, T("Notification sounds"), T("Calls, banners and other cues."), "", app.sfx_volume, false, false,
             Act::sfx_volume},
            {Kind::toggle, T("Reduce motion"), T("Fewer and shorter animations."), "", 0, app.reduced_motion, false,
             Act::motion},
            {Kind::toggle, T("Swap Cross and Circle"), T("Circle selects, Cross goes back."), "", 0, app.swap_confirm, false,
             Act::swap},
        };
        if (s.prefs.has_language)
            items.insert(items.begin(), choice_row(T("Language"), "", "language", kLanguages, s.prefs.language));
        return items;
    }
    case 7: {
        std::vector<Row> rows = {
            toggle_row(T("Share game activity"), T("Your PS5 or PS4 game and its cover on your Discord profile"), "share_game", s.prefs.share_game),
            {Kind::info, T("Data on this console"),
             T("Your sign-in is encrypted to this console, and nothing on your network can reach the app."), ""},
        };
        if (s.prefs.share_game && s.prefs.has_game_cover_source)
            rows.insert(rows.begin() + 1, choice_row(T("Game cover source"), T("Where Dcord looks first for your game's cover"), "game_cover_source",
                                                     kGameCoverSources, s.prefs.game_cover_source));
        return rows;
    }
    case 8:
        return {}; // the theme page instead (ThemePicker)
    default: {
        const discord::Update &u = s.update;
        // An older core has no update object: no row.
        std::vector<Row> rows{{Kind::value, T("Version"), "", version.empty() ? "development" : version}};
        if (!u.state.empty())
        {
            const bool open = u.state == "available" || u.state == "ready" || u.state == "downloading" ||
                              u.state == "unpacking";
            std::string desc = u.state == "checking"      ? T("Checking...")
                               : u.state == "available"   ? Tf("Version {0} available", {u.version})
                               : u.state == "downloading" ? std::string(T("Downloading")) + " " + std::to_string(u.total > 0 ? u.done * 100 / u.total : 0) + "%"
                               : u.state == "unpacking"   ? T("Unpacking...")
                               : u.state == "ready"       ? T("Ready: restart to finish")
                               : u.state == "applying"    ? T("Restarting...")
                               : u.state == "restoring"   ? T("Rolling back...")
                               : u.state == "failed"      ? (u.error.empty() ? std::string(T("The last update failed")) : T(u.error))
                               : !u.error.empty()         ? T(u.error)
                               : !u.check_error.empty()   ? T(u.check_error)
                                                          : T("Up to date");
            rows.push_back({Kind::button, T("Updates"), desc, open ? T("Open") : T("Check"), 0, false, false, Act::update});
        }
        rows.push_back({Kind::button, T("System check"), "", T("Open"), 0, false, false, Act::system_check});
        // An older core, kept for a call, knows neither the pages nor their settings.
        if (s.prefs_loaded && s.prefs.has_overlay_menu)
        {
            rows.push_back({Kind::button, T("What's new"), "", T("Open"), 0, false, false, Act::news});
            rows.push_back({Kind::button, T("Release notes"), "", T("Open"), 0, false, false, Act::notes});
            rows.push_back({Kind::button, T("Getting started"), "", T("Open"), 0, false, false, Act::start});
        }
        if (!u.previous.empty() && u.state == "none")
            rows.push_back({Kind::button, T("Previous version"), Tf("Roll back to {0}", {u.previous}), T("Roll back"), 0, false,
                            false, Act::restore});
        rows.insert(rows.end(), {
            {Kind::value, T("License"), "", "AGPL-3.0"},
            {Kind::value, T("Source"), "", "github.com/abhi245y/dcord"},
            {Kind::value, T("Emoji"), "", "Twemoji, CC-BY 4.0"},
        });
        return rows;
    }
    }
}

const char *row_help_id(const Row &row)
{
    if (row.key) return row.key;
    switch (row.act) {
    case Act::sign_out: return "sign_out";
    case Act::quit: return "quit";
    case Act::bt_power: return "bluetooth";
    case Act::bt_devices: return "bt_device";
    case Act::usb_devices: return "usb_device";
    case Act::overlay_reload: return "reload_overlay";
    case Act::update: return "updates";
    case Act::system_check: return "system_check";
    case Act::news: return "whats_new";
    case Act::notes: return "release_notes";
    case Act::start: return "getting_started";
    case Act::setup: return "golive_pairing"; // Act::pair draws its own help
    case Act::restore: return "previous_version";
    case Act::ui_volume: return "ui_volume";
    case Act::sfx_volume: return "sfx_volume";
    case Act::motion: return "reduced_motion";
    case Act::swap: return "swap_confirm";
    default: break;
    }
    if (row.title == T("Account")) return "account";
    if (row.title == "Bluetooth") return "bluetooth";
    if (row.title == T("Overlay")) return "overlay";
    if (row.title == T("Data on this console")) return "privacy_data";
    if (row.title == T("Version")) return "version";
    if (row.title == T("License")) return "license";
    if (row.title == T("Source")) return "source";
    if (row.title == T("Emoji")) return "emoji";
    return nullptr;
}

std::vector<Row> rows_for(int section, const discord::Snapshot &s, const hui::Settings &app, const std::string &version)
{
    auto rows = build_rows(section, s, app, version);
    for (auto &row : rows) {
        row.help_id = row_help_id(row);
        const bool live = row.act == Act::bt_power || row.act == Act::bt_devices || row.act == Act::usb_devices ||
                          row.act == Act::pair || row.act == Act::update || row.act == Act::restore ||
                          row.act == Act::overlay_reload ||
                          (row.key && (!std::strcmp(row.key, "echo_removal") || !std::strcmp(row.key, "noise_removal") || !std::strcmp(row.key, "overlay") || !std::strcmp(row.key, "golive_method") ||
                                       !std::strcmp(row.key, "golive_bitrate") || !std::strcmp(row.key, "golive_h265"))) ||
                          (row.title == "Bluetooth") || row.title == T("Overlay");
        if (!live) row.desc.clear();
        if (row.act == Act::sign_out) row.desc = s.sign_out_error;
    }
    return rows;
}

bool focusable(const Row &r)
{
    return !r.soon;
}

// ---- drawing pieces ------------------------------------------------------------

constexpr float kSecX = kMargin, kSecY = 140.0f, kSecW = 500.0f, kSecH = 84.0f, kSecGap = 12.0f; // the list scrolls past nine
constexpr float kPanelX = 620.0f, kPanelY = 124.0f, kPanelW = 1920.0f - kMargin - kPanelX, kPanelH = 870.0f;
constexpr float kRowX = kPanelX + 32.0f, kRowW = kPanelW - 64.0f, kRowY = 282.0f, kRowH = 96.0f, kRowGap = 12.0f;
constexpr float kScrollMargin = 12.0f;

// Content coordinates include room for the focus outline at both ends.
struct SettingsLayout {
    float section_width, panel_x, panel_width, row_width;
};
constexpr SettingsLayout settings_layout(bool in_rows)
{
    return in_rows ? SettingsLayout{96.0f, 192.0f, 1240.0f, 1176.0f}
                   : SettingsLayout{kSecW, kPanelX, kPanelW, kRowW};
}

Rect section_rect(int index, bool in_rows = false)
{
    return {kScrollMargin, kScrollMargin + index * (kSecH + kSecGap), settings_layout(in_rows).section_width, kSecH};
}

Rect row_rect(int index, bool in_rows = false)
{
    return {kScrollMargin, kScrollMargin + index * (kRowH + kRowGap), settings_layout(in_rows).row_width, kRowH};
}

constexpr float kOptionH = 52.0f, kDropPadding = 8.0f, kDropGap = 8.0f;
struct DropdownLayout
{
    Rect rect;
    int visible, first;
};

DropdownLayout dropdown_layout(const Rect &anchor, int count, int option)
{
    const float top = kRowY, bottom = kPanelY + kPanelH - 16.0f;
    const float below = std::max(0.0f, bottom - anchor.y - anchor.h - kDropGap);
    const float above = std::max(0.0f, anchor.y - kDropGap - top);
    const float wanted = std::min(count, 8) * kOptionH + 2 * kDropPadding;
    const bool upwards = wanted > below && above > below;
    const float room = upwards ? above : below;
    const int visible = std::min({count, 8, std::max(1, static_cast<int>((room - 2 * kDropPadding) / kOptionH))});
    const float height = visible * kOptionH + 2 * kDropPadding;
    const float y = upwards ? anchor.y - kDropGap - height : anchor.y + anchor.h + kDropGap;
    return {{anchor.x + anchor.w - 440.0f, std::clamp(y, top, bottom - height), 408.0f, height},
            visible, std::clamp(option - visible + 1, 0, count - visible)};
}

// Wrap at word boundaries. An unusually long single word is scaled to fit,
// never cut or ellipsized. Returns the next baseline.
float help_paragraph(DrawList &list, const hui::ui::FontRef &font, const std::string &text,
                     float x, float y, float size, float width, Color color)
{
    std::string line;
    auto draw = [&]() {
        const float measured = font.measure(line, size);
        const float actual = measured > width ? size * width / measured : size;
        ui::text(list, font, line, x, y, actual, color);
        y += size * 1.4f;
        line.clear();
    };
    for (std::size_t at = 0; at < text.size();) {
        if (text[at] == '\n') { draw(); ++at; continue; }
        if (text[at] == ' ') { ++at; continue; }
        const auto end = text.find_first_of(" \n", at);
        const auto word = text.substr(at, end == std::string::npos ? end : end - at);
        const auto candidate = line.empty() ? word : line + " " + word;
        if (!line.empty() && font.measure(candidate, size) > width) draw();
        if (!line.empty()) line += " ";
        line += word;
        at += word.size();
    }
    if (!line.empty()) draw();
    return y;
}

} // namespace

void section_icon(DrawList &list, int section, float cx, float cy, Color c)
{
    switch (section)
    {
    case 0: // a person
        list.circle(cx, cy - 9.0f, 9.0f, c);
        list.rounded_rect({cx - 15.0f, cy + 4.0f, 30.0f, 16.0f}, 8.0f, c);
        break;
    case 1:
        mic(list, cx, cy, 36.0f, c);
        break;
    case 3:
        broadcast(list, cx, cy, 40.0f, c);
        break;
    case 2:
        headphones(list, cx, cy, c);
        break;
    case 4: // two layers: the overlay over the game
        list.rounded_rect({cx - 16.0f, cy - 6.0f, 26.0f, 20.0f}, 5.0f, c);
        list.rounded_rect({cx - 8.0f, cy - 16.0f, 26.0f, 20.0f}, 5.0f, kRaisedHigh);
        list.rounded_rect({cx - 6.0f, cy - 14.0f, 22.0f, 16.0f}, 4.0f, c);
        break;
    case 5: // a bell
        list.rounded_rect({cx - 12.0f, cy - 14.0f, 24.0f, 24.0f}, 10.0f, c);
        list.rounded_rect({cx - 16.0f, cy + 6.0f, 32.0f, 6.0f}, 3.0f, c);
        list.circle(cx, cy + 16.0f, 4.0f, c);
        break;
    case 6:
        speaker(list, cx, cy, 40.0f, c);
        break;
    case 7:
        shield(list, cx, cy, 40.0f, c);
        break;
    case 8: // a painter's palette
        list.circle(cx, cy, 18.0f, c);
        for (const auto &[x, y] : {std::pair{-7.0f, -4.0f}, {0.0f, -10.0f}, {8.0f, -4.0f}})
            list.circle(cx + x, cy + y, 3.2f, kRaisedHigh);
        list.circle(cx + 6.0f, cy + 9.0f, 5.5f, kRaisedHigh);
        break;
    default: // i
        list.circle(cx, cy - 11.0f, 3.5f, c);
        list.rounded_rect({cx - 3.0f, cy - 3.0f, 6.0f, 19.0f}, 3.0f, c);
        break;
    }
}

void toggle(DrawList &list, float right, float cy, bool on)
{
    const Rect r{right - 76.0f, cy - 20.0f, 76.0f, 40.0f};
    list.rounded_rect(r, 20.0f, on ? kAccent : kTrack);
    list.circle(on ? r.x + r.w - 20.0f : r.x + 20.0f, cy, 15.0f, on ? kKnobOn : kStrong);
}

void slider(DrawList &list, const Ink &ink, float right, float cy, float level, int percent, int maximum = 10)
{
    const float w = 320.0f, x = right - 110.0f - w, t = level / maximum;
    list.rounded_rect({x, cy - 4.0f, w, 8.0f}, 4.0f, kTrack);
    list.rounded_rect({x, cy - 4.0f, std::max(8.0f, w * t), 8.0f}, 4.0f, kAccent);
    list.circle(x + w * t, cy, 13.0f, kStrong);
    list.circle(x + w * t, cy, 7.0f, kAccent);
    ui::text(list, ink.fonts.regular, std::to_string(std::lround(level * percent)) + "%", right, cy + 9.0f, 25.0f, kText,
             gfx::Align::right);
}

// The release the build wrote (tools/build.sh version.txt), else param.json's content version.
static std::string app_version()
{
    std::string text;
    if (hui::save::read_file("/app0/version.txt", &text, 64))
    {
        while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
            text.pop_back();
        if (!text.empty())
            return text;
    }
    return hui::read_content_version("/app0/sce_sys/param.json");
}

SettingsScreen::SettingsScreen(const Ink &ink) : ink_(ink), version_(app_version())
{
    sections_scroll_.set_bounds({kSecX - kScrollMargin, kSecY - kScrollMargin,
                                 kSecW + 2.0f * kScrollMargin,
                                 kPanelY + kPanelH - kSecY + 2.0f * kScrollMargin});
    rows_scroll_.set_bounds({kRowX - kScrollMargin, kRowY - kScrollMargin,
                             kRowW + 2.0f * kScrollMargin,
                             kPanelY + kPanelH - 16.0f - kRowY + kScrollMargin});
    for (ui::ScrollArea *scroll : {&sections_scroll_, &rows_scroll_})
    {
        scroll->style.margin = kScrollMargin;
        scroll->style.clip_bleed = 0.0f; // keep the rows inside their viewport
        scroll->style.edge_fade = 0.0f;
        scroll->style.stick = false; // focus alone drives these lists
        scroll->style.on_panel = true;
        scroll->style.theme.omega = 16.0f;
    }
}

std::optional<std::string> setting_value(const discord::Snapshot &s, int section, const char *id)
{
    for (const Row &row : rows_for(section, s, {}, {}))
        if (row.kind != Kind::info && row.help_id && !std::strcmp(row.help_id, id) && focusable(row))
            return row.kind == Kind::toggle ? std::string(row.on ? T("On") : T("Off")) : row.value;
    return std::nullopt;
}

void SettingsScreen::open_at(int section, const char *id, bool linked)
{
    open();
    section_ = section;
    wanted_ = id;
    in_rows_ = true;
    linked_ = linked;
}

void SettingsScreen::open()
{
    setup_ = system_check_ = update_dialog_ = false;
    pages_ = Pages::none;
    wanted_.clear();
    linked_ = false;
    section_ = 0;
    row_ = 0;
    in_rows_ = false;
    dropdown_ = {};
    confirm_ = Confirm::none;
    pair_ = Pair::none;
    bt_open_ = false;
    bt_at_ = 0;
    bt_has_focus_ = false;
    bt_focus_addr_.clear();
    bt_connecting_addr_.clear();
    bt_connect_deadline_ = 0.0f;
    bt_connect_voice_seq_ = 0;
    bt_connect_awaiting_poll_ = false;
    usb_open_ = false;
    usb_at_ = 0;
    usb_has_focus_ = false;
    usb_focus_vid_ = usb_focus_pid_ = 0;
    themes_.close();
    sections_scroll_.scroll_to(0.0f, 0.0f, true);
    rows_scroll_.scroll_to(0.0f, 0.0f, true);
}

std::optional<PreviewView> SettingsScreen::preview() const
{
    if (themes_.is_open())
        return themes_.view();
    if (section_ != kAppearance)
        return std::nullopt;
    const auto at = settings_layout(false);
    return ThemePicker::glance({at.panel_x, kPanelY, at.panel_width, kPanelH});
}

void SettingsScreen::start_pin()
{
    pair_ = Pair::pin;
    pin_sent_ = false;
    pin_.reset();
}

namespace
{

enum class Do
{
    use,
    pair,
    remove,
};

struct Option
{
    const char *label;
    Do act;
};

// What can be done for one console user.
std::vector<Option> options_for(const discord::Voice &v, const std::string &id)
{
    for (const discord::RemotePlayUser &u : v.rp_users)
        if (u.id == id)
        {
            if (!u.paired)
                return {{T("Pair"), Do::pair}};
            std::vector<Option> o;
            if (u.account && v.rp_use != u.id)
                o.push_back({T("Use for Go Live"), Do::use});
            if (u.account && u.on_screen) // the console pairs only the user signed in on screen
                o.push_back({T("Pair again"), Do::pair});
            o.push_back({T("Remove pairing"), Do::remove});
            return o;
        }
    return {};
}

} // namespace

// The pairing dialog. After a request the snapshot shows the old state until the next
// poll, so the first second and a half counts as "pairing".
void SettingsScreen::update_pair(const discord::Snapshot &s, const hui::InputFrame &input,
                                 hui::ui::Feedback &feedback, std::vector<discord::Request> &requests)
{
    const discord::Voice &v = s.voice;
    auto pair = [&] {
        request_pairing(requests, target_);
        sent_time_ = 0.0f;
    };
    auto send = [&](discord::Request::Kind kind) {
        discord::Request r;
        r.kind = kind;
        r.user_id = target_;
        requests.push_back(r);
        sent_time_ = 0.0f;
    };
    const bool fresh = sent_time_ < 1.5f;
    const std::string &st = v.pair_state;
    const bool done = !fresh && st == "paired";
    if (pair_ == Pair::users)
    {
        const int n = static_cast<int>(v.rp_users.size());
        if (n > 0)
            user_at_ = std::clamp(user_at_, 0, n - 1);
        if (input.is_pressed(Action::back))
        {
            pair_ = Pair::none;
            feedback.play(hui::audio::Cue::modal_close);
        }
        else if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
        {
            user_at_ = (user_at_ + (input.nav == Direction::down ? 1 : n - 1)) % n;
            feedback.play(hui::audio::Cue::focus);
        }
        else if (input.is_pressed(Action::confirm) && user_at_ < n)
        {
            const discord::RemotePlayUser &u = v.rp_users[user_at_];
            target_ = u.id;
            // The PS5 pairs only the user on screen: another user's account id is refused as
            // 0x80108b02 Invalid PSN ID (tested 2026-12-10 with the Go Live dummy).
            if (!u.paired && (!u.account || !u.on_screen))
                feedback.play(hui::audio::Cue::error); // needs a PSN account, and to be the user on screen
            else if (!u.paired)
            {
                pair_ = Pair::wait; // the core gets the PIN itself; the boxes only if it cannot
                pair();
                feedback.play(hui::audio::Cue::select);
            }
            else
            {
                pair_ = Pair::menu;
                menu_at_ = 0;
                feedback.play(hui::audio::Cue::select);
            }
        }
        return;
    }
    if (input.is_pressed(Action::back) || (pair_ != Pair::menu && done && input.is_pressed(Action::confirm)))
    {
        pair_ = Pair::users;
        feedback.play(hui::audio::Cue::back);
        return;
    }
    if (pair_ == Pair::menu)
    {
        const std::vector<Option> o = options_for(v, target_);
        const int n = static_cast<int>(o.size());
        if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
        {
            menu_at_ = (menu_at_ + (input.nav == Direction::down ? 1 : n - 1)) % n;
            feedback.play(hui::audio::Cue::focus);
        }
        if (input.is_pressed(Action::confirm) && menu_at_ < n)
        {
            switch (o[menu_at_].act)
            {
            case Do::use:
                send(discord::Request::Kind::remoteplay_use);
                pair_ = Pair::users;
                feedback.play(hui::audio::Cue::toggle);
                break;
            case Do::pair:
                pair();
                pair_ = Pair::wait;
                feedback.play(hui::audio::Cue::select);
                break;
            case Do::remove:
                send(discord::Request::Kind::remoteplay_unpair);
                pair_ = Pair::users;
                feedback.play(hui::audio::Cue::favorite_off);
                break;
            }
        }
        return;
    }
    if (pair_ == Pair::wait)
    {
        if (!fresh && st == "need_pin")
            start_pin(); // the console wants its own PIN typed
        else if (!fresh && st == "error" && input.is_pressed(Action::confirm))
            pair();
        else if (!fresh && st == "error" && input.is_pressed(Action::west))
            start_pin();
        return;
    }
    // The PIN boxes.
    if (pin_sent_ && (fresh || st == "pairing"))
        return; // waiting for the console
    if (pin_.update(input, feedback, target_, requests))
    {
        sent_time_ = 0.0f;
        pin_sent_ = true;
    }
}

namespace
{
bool bt_pending_valid(const discord::Bluetooth &b, const std::string &addr, float now, float deadline)
{
    return !addr.empty() && now < deadline &&
           (b.state == "connecting" || b.state == "scanning") &&
           (b.addr.empty() || b.addr == addr);
}

bool bt_row_connecting(const discord::Bluetooth &b, const discord::Bluetooth::Device &device,
                       const std::string &pending, bool awaiting_poll = false)
{
    const std::string &target = b.connecting_addr.empty() ? pending : b.connecting_addr;
    const bool active = b.state == "connecting" || (awaiting_poll && b.connecting_addr.empty() && b.state == "idle");
    return active && !target.empty() && device.addr == target &&
           (b.addr.empty() || b.addr == target);
}
} // namespace

int SettingsScreen::find_bt_focus(const discord::Bluetooth &b, int n) const
{
    if (!bt_has_focus_)
        return -1;
    for (int i = 0; i < n; ++i)
        if (b.devices[i].addr == bt_focus_addr_)
            return i;
    return -1;
}

int SettingsScreen::find_usb_focus(const std::vector<discord::UsbAudioDevice> &devices) const
{
    if (!usb_has_focus_)
        return -1;
    for (int i = 0; i < static_cast<int>(devices.size()); ++i)
        if (devices[i].vid == usb_focus_vid_ && devices[i].pid == usb_focus_pid_)
            return i;
    return -1;
}

bool SettingsScreen::bt_pending_awaiting(const discord::Bluetooth &b) const
{
    return bt_connect_awaiting_poll_ && !bt_connecting_addr_.empty() && time_ < bt_connect_deadline_ && b.on &&
           b.state == "idle" && (b.addr.empty() || b.addr == bt_connecting_addr_);
}

// The headset dialog. One headset at a time: while one is connected, the others wait.
void SettingsScreen::update_bt(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                               std::vector<discord::Request> &requests)
{
    const discord::Bluetooth &b = s.bt;
    const int n = std::min(5, static_cast<int>(b.devices.size()));
    const bool busy = b.state == "scanning" || b.state == "connecting" || bt_pending_awaiting(b);
    auto send = [&](const char *what, const std::string &addr = {}) {
        discord::Request r;
        r.kind = discord::Request::Kind::bt;
        r.content = what;
        r.user_id = addr;
        requests.push_back(r);
    };
    const int focused_idx = find_bt_focus(b, n);
    if (focused_idx >= 0)
        bt_at_ = focused_idx;
    const discord::Bluetooth::Device *d = focused_idx >= 0 ? &b.devices[focused_idx] : nullptr;
    const bool this_one = b.state != "connecting" && !bt_pending_awaiting(b) && d && d->addr == b.addr;
    if (input.is_pressed(Action::back) || !b.on)
    {
        bt_open_ = false;
        bt_has_focus_ = false;
        bt_focus_addr_.clear();
        bt_connecting_addr_.clear();
        bt_connect_deadline_ = 0.0f;
        bt_connect_voice_seq_ = 0;
        bt_connect_awaiting_poll_ = false;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
    {
        if (focused_idx >= 0)
            bt_at_ = (focused_idx + (input.nav == Direction::down ? 1 : n - 1)) % n;
        else if (input.nav == Direction::down)
            bt_at_ = (bt_has_focus_ && bt_at_ >= 0 && bt_at_ < n) ? bt_at_ : 0;
        else
            bt_at_ = (bt_has_focus_ && bt_at_ > 0) ? std::min(bt_at_ - 1, n - 1) : n - 1;
        bt_has_focus_ = true;
        bt_focus_addr_ = b.devices[bt_at_].addr;
        feedback.play(hui::audio::Cue::focus);
    }
    else if (input.is_pressed(Action::confirm) && d)
    {
        if (this_one)
            send("disconnect"), feedback.play(hui::audio::Cue::toggle);
        else if (busy || !b.addr.empty())
            feedback.play(hui::audio::Cue::error);
        else {
            send("connect", d->addr);
            feedback.play(hui::audio::Cue::select);
        }
    }
    else if (input.is_pressed(Action::west))
    {
        if (busy || !b.addr.empty())
            feedback.play(hui::audio::Cue::error);
        else
            send("scan"), feedback.play(hui::audio::Cue::select);
    }
    else if (input.is_pressed(Action::north) && d && d->paired)
    {
        if (busy || this_one)
            feedback.play(hui::audio::Cue::error);
        else
            send("forget", d->addr), feedback.play(hui::audio::Cue::favorite_off);
    }
}

bool SettingsScreen::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                      std::vector<discord::Request> &requests, hui::Settings &app, bool &changed)
{
    time_ += dt;
    sent_time_ += dt;
    if (s.bt_connect.seq != bt_connect_seen_)
    {
        bt_connect_seen_ = s.bt_connect.seq;
        if (bt_open_ && s.bt_connect.accepted && !s.bt_connect.addr.empty())
        {
            bt_connecting_addr_ = s.bt_connect.addr;
            bt_connect_deadline_ = time_ + 20.0f;
            bt_connect_voice_seq_ = s.bt_connect.voice_seq;
            bt_connect_awaiting_poll_ = (s.voice_seq == s.bt_connect.voice_seq && s.bt.state == "idle");
        }
        else
        {
            bt_connecting_addr_.clear();
            bt_connect_deadline_ = 0.0f;
            bt_connect_voice_seq_ = 0;
            bt_connect_awaiting_poll_ = false;
        }
    }
    if (bt_connect_awaiting_poll_ && (s.bt.state != "idle" ||
        s.bt.message == "the paired headset did not answer" || s.bt.message.rfind("Could not connect", 0) == 0))
        bt_connect_awaiting_poll_ = false;
    if (!bt_open_ || !s.bt.on ||
        (!bt_pending_awaiting(s.bt) && !bt_pending_valid(s.bt, bt_connecting_addr_, time_, bt_connect_deadline_))) {
        bt_connecting_addr_.clear();
        bt_connect_deadline_ = 0.0f;
        bt_connect_voice_seq_ = 0;
        bt_connect_awaiting_poll_ = false;
    }
    const int previous_section = section_;
    bool stay = true;
    if (themes_.is_open())
    {
        if (themes_.update(input, dt, app.reduced_motion, feedback)) // sent even if it looks unchanged: an earlier choice may still be on its way
        {
            discord::Request r;
            r.kind = discord::Request::Kind::set_pref;
            r.content = "theme";
            r.value = themes_.chosen();
            requests.push_back(r);
        }
    }
    else
        stay = handle_input(s, input, feedback, requests, app, changed);

    const std::vector<Row> rows = rows_for(section_, s, app, version_);
    const auto layout = settings_layout(in_rows_);
    sections_scroll_.set_bounds({kSecX - kScrollMargin, kSecY - kScrollMargin,
                                layout.section_width + 2 * kScrollMargin,
                                kPanelY + kPanelH - kSecY + 2 * kScrollMargin});
    rows_scroll_.set_bounds({layout.panel_x + 32 - kScrollMargin, kRowY - kScrollMargin,
                            layout.row_width + 2 * kScrollMargin,
                            kPanelY + kPanelH - 16 - kRowY + kScrollMargin});
    sections_scroll_.set_content_size(sections_scroll_.bounds().w,
                                      kSectionCount * (kSecH + kSecGap) - kSecGap + 2.0f * kScrollMargin);
    const float rows_height = rows.empty() ? 0.0f
        : static_cast<float>(rows.size()) * (kRowH + kRowGap) - kRowGap + 2.0f * kScrollMargin;
    rows_scroll_.set_content_size(rows_scroll_.bounds().w, rows_height);
    if (section_ != previous_section || rows_scroll_.max_y() == 0.0f)
        rows_scroll_.scroll_to(0.0f, 0.0f, true);
    sections_scroll_.style.reduced_motion = app.reduced_motion;
    rows_scroll_.style.reduced_motion = app.reduced_motion;
    sections_scroll_.reveal(section_rect(section_, in_rows_), app.reduced_motion);
    if (in_rows_ && row_ >= 0 && row_ < static_cast<int>(rows.size()))
        rows_scroll_.reveal(row_rect(row_, in_rows_), app.reduced_motion);
    for (auto *scroll : {&sections_scroll_, &rows_scroll_}) // the theme may have changed
    {
        scroll->style.theme.text_muted = kDim;
        scroll->style.theme.focus = kAccent;
    }
    // Advance even while a dialog is open so its background can finish scrolling.
    sections_scroll_.update(dt);
    rows_scroll_.update(dt);
    return stay;
}

bool SettingsScreen::handle_input(const discord::Snapshot &s, const hui::InputFrame &input,
                                  hui::ui::Feedback &feedback, std::vector<discord::Request> &requests,
                                  hui::Settings &app, bool &changed)
{
    if (pair_ != Pair::none)
    {
        if (discord::setup_lock(s.voice))
        {
            pair_ = Pair::none;
            return true;
        }
        update_pair(s, input, feedback, requests);
        return true;
    }
    if (bt_open_)
    {
        update_bt(s, input, feedback, requests);
        return true;
    }
    if (usb_open_)
    {
        update_usb(s, input, feedback, requests);
        return true;
    }
    auto set_pref = [&](const char *key, int value) {
        // Only from 720p · 30 fps up: who has chosen more once knows.
        if (std::string(key) == "golive_quality" && s.prefs.golive_quality == 0 && value > 0)
        {
            confirm_ = Confirm::quality;
            quality_ = value;
            feedback.play(hui::audio::Cue::modal_open);
            return;
        }
        discord::Request r;
        r.kind = discord::Request::Kind::set_pref;
        r.content = key;
        r.value = value;
        requests.push_back(r);
    };
    const std::vector<Row> rows = rows_for(section_, s, app, version_);
    // Validate the original index before repairing focus after a dynamic row change.
    // A removed/moved choice consumes this frame, including any simultaneous Cross.
    if (dropdown_.open)
    {
        const Row *row = in_rows_ && row_ >= 0 && row_ < static_cast<int>(rows.size()) &&
                         rows[row_].kind == Kind::choice && focusable(rows[row_]) ? &rows[row_] : nullptr;
        const auto event = dropdown_.handle(input, row ? row->key : nullptr, row ? row->count : 0);
        if (event == SettingsDropdown::Event::picked)
        {
            const int stored = dropdown_.key == "golive_bitrate" ? s.prefs.golive_bitrate : row->level;
            if (dropdown_.option != stored) set_pref(dropdown_.key.c_str(), dropdown_.option);
            feedback.play(hui::audio::Cue::select);
        }
        else if (event == SettingsDropdown::Event::closed)
            feedback.play(hui::audio::Cue::modal_close);
        else if (event == SettingsDropdown::Event::moved)
            feedback.play(hui::audio::Cue::focus);
        return true; // help stays on the opening row; pending choices ignore left/right
    }
    if (confirm_ != Confirm::none)
    {
        if (input.is_pressed(Action::confirm) && confirm_ == Confirm::quality)
        {
            discord::Request r;
            r.kind = discord::Request::Kind::set_pref;
            r.content = "golive_quality";
            r.value = quality_;
            requests.push_back(r);
            confirm_ = Confirm::none;
            feedback.play(hui::audio::Cue::select);
        }
        else if (input.is_pressed(Action::confirm) && confirm_ == Confirm::overlay_reload)
        {
            discord::Request r;
            r.kind = discord::Request::Kind::overlay_reload;
            requests.push_back(r);
            confirm_ = Confirm::none;
            feedback.play(hui::audio::Cue::select);
        }
        else if (input.is_pressed(Action::confirm))
        {
            discord::Request r;
            r.kind = confirm_ == Confirm::quit      ? discord::Request::Kind::quit
                     : confirm_ == Confirm::restore ? discord::Request::Kind::update_restore
                                                    : discord::Request::Kind::sign_out;
            requests.push_back(r);
            feedback.play(hui::audio::Cue::select);
            open();
        }
        else if (input.is_pressed(Action::back))
        {
            confirm_ = Confirm::none;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
    auto first_row = [&]() {
        for (int i = 0; i < static_cast<int>(rows.size()); ++i)
            if (focusable(rows[i]))
                return i;
        return -1;
    };
    if (!in_rows_)
    {
        if (input.is_pressed(Action::back))
        {
            feedback.play(hui::audio::Cue::back);
            return false;
        }
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int next = section_ + (input.nav == Direction::down ? 1 : -1);
            if (next >= 0 && next < kSectionCount)
            {
                section_ = next;
                feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(section_));
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
            return true;
        }
        if (input.nav == Direction::right || input.is_pressed(Action::confirm))
        {
            if (section_ == kAppearance)
            {
                if (!s.prefs.has_theme) // an older core, kept for a call: it could not save the choice
                {
                    feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
                    return true;
                }
                themes_.open(s.prefs.theme);
                feedback.play(hui::audio::Cue::open);
                return true;
            }
            const int r = first_row();
            if (r >= 0)
            {
                in_rows_ = true;
                row_ = r;
                feedback.play(hui::audio::Cue::focus);
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        return true;
    }

    if (!wanted_.empty())
    {
        for (int i = 0; i < static_cast<int>(rows.size()); ++i)
            if (rows[i].help_id && wanted_ == rows[i].help_id && focusable(rows[i]))
                row_ = i;
        wanted_.clear();
    }
    if (row_ < 0 || row_ >= static_cast<int>(rows.size()) || !focusable(rows[row_]))
        row_ = first_row();
    if (row_ < 0) return true;
    const Row &row = rows[row_];
    const std::string key = row.help_id ? row.help_id : ""; // the key, or a name for a row without one
    const bool swapped = section_ == shown_section_ && row_ == shown_row_ && key != shown_key_;
    shown_section_ = section_;
    shown_row_ = row_;
    shown_key_ = key;
    if (swapped && (input.is_pressed(Action::confirm) || input.nav == Direction::left || input.nav == Direction::right))
        return true; // meant for the row that was here
    const bool is_slider = row.kind == Kind::slider || row.kind == Kind::choice;
    if (input.is_pressed(Action::back) || (input.nav == Direction::left && !is_slider))
    {
        feedback.play(hui::audio::Cue::back);
        if (linked_ && input.is_pressed(Action::back))
            return false;
        in_rows_ = linked_ = false;
        return true;
    }
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int dir = input.nav == Direction::down ? 1 : -1;
        int next = row_ + dir;
        while (next >= 0 && next < static_cast<int>(rows.size()) && !focusable(rows[next]))
            next += dir;
        if (next >= 0 && next < static_cast<int>(rows.size()))
        {
            row_ = next;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        return true;
    }
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        if (!is_slider) return true;
        const int top = row.kind == Kind::choice ? row.count - 1 : 10;
        const int next = std::clamp(row.level + (input.nav == Direction::right ? 1 : -1), 0, top);
        if (next == row.level)
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        else
        {
            if (row.act == Act::ui_volume || row.act == Act::sfx_volume)
            {
                (row.act == Act::ui_volume ? app.ui_volume : app.sfx_volume) = next;
                changed = true;
            }
            else
                set_pref(row.key, next);
            feedback.play(hui::audio::Cue::slider);
        }
        return true;
    }
    if (input.is_pressed(Action::confirm))
    {
        switch (row.act)
        {
        case Act::motion:
            app.reduced_motion = !app.reduced_motion;
            changed = true;
            feedback.play(hui::audio::Cue::toggle);
            break;
        case Act::swap:
            app.swap_confirm = !app.swap_confirm;
            changed = true;
            feedback.play(hui::audio::Cue::toggle);
            break;
        case Act::pref:
            if (row.kind == Kind::toggle)
            {
                set_pref(row.key, row.on ? 0 : 1);
                feedback.play(hui::audio::Cue::toggle);
            }
            else if (row.kind == Kind::choice && row.count > 0)
            {
                dropdown_.begin(row.key, row.count, row.level);
                feedback.play(hui::audio::Cue::modal_open);
            }
            break;
        case Act::news: pages_ = Pages::news; break;
        case Act::notes: pages_ = Pages::notes; break;
        case Act::start: pages_ = Pages::start; break;
        case Act::system_check:
            system_check_ = true;
            feedback.play(hui::audio::Cue::select);
            break;
        case Act::update:
            if (row.value == T("Open"))
                update_dialog_ = true;
            else
            {
                discord::Request r;
                r.kind = discord::Request::Kind::update_check;
                r.on = true; // from Settings: the core does not throttle
                requests.push_back(r);
            }
            feedback.play(hui::audio::Cue::select);
            break;
        case Act::bt_power: {
            discord::Request r;
            r.kind = discord::Request::Kind::bt;
            r.content = "power";
            r.on = !row.on;
            requests.push_back(r);
            feedback.play(hui::audio::Cue::toggle);
            break;
        }
        case Act::overlay_reload:
            confirm_ = Confirm::overlay_reload;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::usb_devices: {
            usb_open_ = true;
            usb_at_ = 0;
            usb_has_focus_ = false;
            usb_focus_vid_ = usb_focus_pid_ = 0;
            const auto choices = usb_choices(s);
            if (!choices.empty())
            {
                for (int i = 0; const auto &d : choices)
                {
                    if (d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid) usb_at_ = i;
                    ++i;
                }
                usb_has_focus_ = true;
                usb_focus_vid_ = choices[usb_at_].vid;
                usb_focus_pid_ = choices[usb_at_].pid;
            }
            feedback.play(hui::audio::Cue::modal_open);
            break;
        }
        case Act::bt_devices:
            bt_open_ = true;
            bt_at_ = 0;
            bt_has_focus_ = !s.bt.devices.empty();
            bt_focus_addr_ = bt_has_focus_ ? s.bt.devices[0].addr : std::string();
            bt_connecting_addr_.clear();
            bt_connect_deadline_ = 0.0f;
            bt_connect_seen_ = s.bt_connect.seq;
            bt_connect_voice_seq_ = 0;
            bt_connect_awaiting_poll_ = false;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::restore:
            confirm_ = Confirm::restore;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::sign_out:
        case Act::quit:
            confirm_ = row.act == Act::quit ? Confirm::quit : Confirm::sign_out;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::setup:
            setup_ = true;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::pair:
            if (discord::setup_lock(s.voice))
            {
                feedback.play(hui::audio::Cue::error);
                break;
            }
            feedback.play(hui::audio::Cue::modal_open);
            pair_ = Pair::users;
            user_at_ = 0; // start on the Go Live user, else the managed dummy, else the one on screen
            for (int i = 0; i < static_cast<int>(s.voice.rp_users.size()); ++i)
                if (s.voice.rp_users[i].id == s.voice.rp_use)
                {
                    user_at_ = i;
                    break;
                }
                else if (s.voice.rp_use.empty() && s.voice.rp_users[i].dummy)
                    user_at_ = i;
                else if (s.voice.rp_use.empty() && !s.voice.rp_dummy.exists && s.voice.rp_users[i].on_screen)
                    user_at_ = i;
            break;
        default:
            break;
        }
    }
    return true;
}

void SettingsScreen::draw(const discord::Snapshot &s, const hui::Settings &app, DrawList &list) const
{
    if (themes_.is_open())
    {
        themes_.draw(list, ink_, s.prefs.theme);
        return;
    }
    paint_page(list);
    ui::text(list, ink_.fonts.display, T("Settings"), kMargin, kTitleBaseline, kTitleSize, kText);

    const auto geometry = settings_layout(in_rows_);
    ui::Canvas canvas{list, ink_.fonts};
    sections_scroll_.begin(canvas);
    for (int i = 0; i < kSectionCount; ++i)
    {
        const Rect r = section_rect(i, in_rows_);
        const bool chosen = i == section_;
        card(list, r, kCardRadius);
        const float icon_x = r.x + (in_rows_ ? r.w * 0.5f : 56.0f);
        list.circle(icon_x, r.cy(), 34.0f, chosen ? kAccent.with_alpha(0.22f) : kRaisedHigh);
        section_icon(list, i, icon_x, r.cy(), chosen ? kAccentInk : kText);
        if (!in_rows_) {
            ui::text(list, ink_.fonts.semibold, T(kSections[i].name), r.x + 112.0f, r.cy() + 11.0f, 30.0f, kText);
            chevron(list, r.x + r.w - 34.0f, r.cy(), chosen ? kAccentInk : kDim);
        }
        if (chosen)
            focus_outline(list, r, kCardRadius, in_rows_ ? 0.35f : 1.0f);
    }
    sections_scroll_.end(canvas);
    sections_scroll_.draw(canvas);

    const Rect panel{geometry.panel_x, kPanelY, geometry.panel_width, kPanelH};
    lift(list, panel, 28.0f);
    list.bordered_rect(panel, 28.0f, kPanelGround, 1.0f, kLine);
    ui::text(list, ink_.fonts.display, T(kSections[section_].name), panel.x + 40.0f, kPanelY + 76.0f, 50.0f, kText);
    ui::text(list, ink_.fonts.regular, T(kSections[section_].about), panel.x + 42.0f, kPanelY + 122.0f, 26.0f, kDim);

    if (section_ == kAppearance)
        ThemePicker::draw_glance(list, panel, s.prefs.theme);
    const std::vector<Row> rows = rows_for(section_, s, app, version_);
    rows_scroll_.begin(canvas);
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
    {
        const Row &row = rows[i];
        const Rect r = row_rect(i, in_rows_);
        const float right = r.x + r.w - 32.0f, cy = r.cy();
        list.push_opacity(row.soon ? 0.4f : 1.0f);
        // Controls are cards; facts are text on the panel, with a rule under them.
        if (row.act != Act::none || row.soon)
            card(list, r, kCardRadius);
        else
            list.rounded_rect({r.x + 28.0f, r.y + r.h + kRowGap * 0.5f - 1.0f, r.w - 56.0f, 1.0f}, 0.0f, kLine);
        ui::text(list, ink_.fonts.semibold, row.title, r.x + 28.0f, cy + 10.0f, 28.0f, kText);
        switch (row.kind)
        {
        case Kind::value: {
            const bool opens = row.act != Act::none;
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, row.value, 26.0f, r.w * 0.38f),
                     opens ? right - 32.0f : right, cy + 9.0f, 26.0f, kText, gfx::Align::right);
            if (opens)
                chevron(list, right - 6.0f, cy, kDim);
            break;
        }
        case Kind::choice: {
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, row.value, 26.0f, 352.0f),
                     right - 36.0f, cy + 9.0f, 26.0f, kText, gfx::Align::right);
            list.line(right - 20.0f, cy - 5.0f, right - 10.0f, cy + 5.0f, 3.0f, kDim);
            list.line(right - 10.0f, cy + 5.0f, right, cy - 5.0f, 3.0f, kDim);
            break;
        }
        case Kind::toggle:
            toggle(list, right, cy, row.on);
            break;
        case Kind::slider:
            slider(list, ink_, right, cy, row.level, row.percent);
            break;
        case Kind::button: {
            const float w = ink_.fonts.semibold.measure(row.value, 26.0f) + 72.0f;
            const Rect b{right - w, cy - 28.0f, w, 56.0f};
            list.rounded_rect(b, 28.0f, kAccent);
            ui::text(list, ink_.fonts.semibold, row.value, b.cx(), cy + 9.0f, 26.0f, kOnAccent, gfx::Align::center);
            break;
        }
        case Kind::info:
            break;
        }
        list.pop_opacity();
        if (in_rows_ && i == row_)
            focus_outline(list, r, kCardRadius, 1.0f);
    }
    rows_scroll_.end(canvas);
    rows_scroll_.draw(canvas);

    // Outside the row viewport's clip, inside the panel: never cover the help pane or icon rail.
    if (dropdown_.open && in_rows_ && row_ >= 0 && row_ < static_cast<int>(rows.size()) &&
        rows[row_].kind == Kind::choice && dropdown_.matches(rows[row_].key, rows[row_].count))
    {
        const Row &row = rows[row_];
        const int option = std::clamp(dropdown_.option, 0, row.count - 1);
        const auto drop = dropdown_layout(rows_scroll_.to_screen(row_rect(row_, true)), row.count, option);
        list.shadow({drop.rect.x, drop.rect.y + 6.0f, drop.rect.w, drop.rect.h}, 16.0f, 24.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(drop.rect, 16.0f, kRaisedHigh);
        for (int i = drop.first; i < drop.first + drop.visible; ++i)
        {
            const Rect r{drop.rect.x + kDropPadding, drop.rect.y + kDropPadding + (i - drop.first) * kOptionH,
                         drop.rect.w - 2 * kDropPadding, kOptionH};
            if (i == option)
                list.rounded_rect(r, 10.0f, kAccent);
            const Color color = i == option ? kOnAccent : kText;
            if (i == row.level)
            {
                list.line(r.x + 13, r.cy(), r.x + 19, r.cy() + 6, 3.0f, color);
                list.line(r.x + 19, r.cy() + 6, r.x + 30, r.cy() - 7, 3.0f, color);
            }
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, T(row.options[i]), 25.0f, r.w - 64.0f),
                     r.x + 44.0f, r.cy() + 9.0f, 25.0f, color);
        }
        if (drop.visible < row.count)
        {
            const float track = drop.rect.h - 2 * kDropPadding;
            const float thumb = track * drop.visible / row.count;
            const float y = drop.rect.y + kDropPadding + (track - thumb) * drop.first / (row.count - drop.visible);
            list.rounded_rect({drop.rect.x + drop.rect.w - 5.0f, y, 3.0f, thumb}, 1.5f, kDim);
        }
    }

    if (in_rows_ && !rows.empty()) {
        const Row &row = rows[std::clamp(row_, 0, static_cast<int>(rows.size()) - 1)];
        const SettingHelp *help = setting_help_entry(row.help_id);
        const float x = panel.x + panel.w + 48.0f;
        const float width = 1920.0f - kMargin - x;
        float y = kPanelY + 64.0f;
        if (row.act == Act::pair)
        {
            const auto *lock = discord::setup_lock(s.voice);
            help_paragraph(list, ink_.fonts.regular, T(lock ? lock : TN("Select a user to manage or remove a pairing.")),
                           x, y, 25.0f, width, kDim);
        }
        if (help)
            y = help_paragraph(list, ink_.fonts.semibold, T(help->title), x, y, 32.0f, width, kText) + 18.0f;
        if (!row.desc.empty())
            y = help_paragraph(list, ink_.fonts.regular, row.desc, x, y, 25.0f, width, kAccentInk) + 18.0f;
        if (row.meter) {
            mic_meter(list, x, y, width,
                      discord::mic_display_level(s.voice.mic_level, row.level), s.voice.muted);
            y += 44.0f;
        }
        if (help && setting_help_text(row.help_id))
            help_paragraph(list, ink_.fonts.regular, T(help->text), x, y, 25.0f, width, kDim);
    }

    const bool on_slider = in_rows_ && row_ < static_cast<int>(rows.size()) &&
                           (rows[row_].kind == Kind::slider || rows[row_].kind == Kind::choice);
    const ui::Hint hints[] = {{ui::Button::dpad, !dropdown_.open && on_slider ? T("Adjust") : T("Move")},
                              {ui::Button::cross, T("Select")},
                              {ui::Button::circle, dropdown_.open ? T("Close") : T("Back")}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 3, 1920.0f - kMargin, true, layout);

    if (pair_ != Pair::none)
        draw_pair(s, list, app.reduced_motion ? 0.0f : time_);
    if (bt_open_)
        draw_bt(s, list, app.reduced_motion ? 0.0f : time_);
    if (usb_open_)
        draw_usb(s, list);
    if (confirm_ == Confirm::sign_out)
        confirm_card(list, ink_, T("Sign out?"),
                     T("Discord ends this console's session and the app forgets it. A call or Go Live stops. To "
                       "come back, scan the QR code again."),
                     T("Sign out"));
    else if (confirm_ == Confirm::quit)
        confirm_card(list, ink_, T("Quit Dcord?"), T(kQuitText), T("Quit"));
    else if (confirm_ == Confirm::overlay_reload)
        confirm_card(list, ink_, T("Reload the home screen?"),
                     T("The PS5 home screen restarts to load the overlay. Open games and apps keep running; "
                       "reopen them from the home screen."),
                     T("Reload"));
    else if (confirm_ == Confirm::restore)
        confirm_card(list, ink_, T("Roll back the update?"),
                     Tf("The app closes, a call or Go Live ends, and {0} comes back. Open Dcord again to use it. "
                        "Check for updates offers this version again.",
                        {s.update.previous}),
                     T("Roll back"));
    else if (confirm_ == Confirm::quality)
        confirm_card(list, ink_, Tf("Use {0}?", {T(kQualities[std::clamp(quality_, 0, 3)])}),
                     T("Discord allows this only with Nitro or in a boosted server. Without them it may lag or fail "
                       "for viewers, and Discord could act on your account. 720p · 30 fps is recommended."),
                     T("Use it"));
}

void SettingsScreen::update_usb(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                                 std::vector<discord::Request> &requests)
{
    const auto devices = usb_choices(s);
    const int n = static_cast<int>(devices.size());
    const int focused_idx = find_usb_focus(devices);
    if (focused_idx >= 0)
        usb_at_ = focused_idx;
    if (input.is_pressed(Action::back))
    {
        usb_open_ = false;
        usb_has_focus_ = false;
        usb_focus_vid_ = usb_focus_pid_ = 0;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
    {
        if (focused_idx >= 0)
            usb_at_ = (focused_idx + (input.nav == Direction::down ? 1 : n - 1)) % n;
        else if (input.nav == Direction::down)
            usb_at_ = (usb_has_focus_ && usb_at_ >= 0 && usb_at_ < n) ? usb_at_ : 0;
        else
            usb_at_ = (usb_has_focus_ && usb_at_ > 0) ? std::min(usb_at_ - 1, n - 1) : n - 1;
        usb_has_focus_ = true;
        usb_focus_vid_ = devices[usb_at_].vid;
        usb_focus_pid_ = devices[usb_at_].pid;
        feedback.play(hui::audio::Cue::focus);
    }
    else if (input.is_pressed(Action::confirm) && focused_idx >= 0)
    {
        const auto &d = devices[focused_idx];
        for (const auto &[key, value] : {std::pair{"usb_headset_vid", d.vid}, std::pair{"usb_headset_pid", d.pid}})
        {
            discord::Request r;
            r.kind = discord::Request::Kind::set_pref;
            r.content = key;
            r.value = value;
            requests.push_back(r);
        }
        usb_open_ = false;
        usb_has_focus_ = false;
        usb_focus_vid_ = usb_focus_pid_ = 0;
        feedback.play(hui::audio::Cue::select);
    }
}

void SettingsScreen::draw_usb(const discord::Snapshot &s, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.78f));
    const Rect card{410.0f, 150.0f, 1100.0f, 780.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const float left = card.x + 56.0f;
    ui::text(list, ink_.fonts.display, T("USB headset device"), left, card.y + 92.0f, 50.0f, kText);
    ui::text(list, ink_.fonts.regular, T("Select the USB headset Dcord takes over."),
             left, card.y + 146.0f, 25.0f, kDim);
    const auto devices = usb_choices(s);
    const int n = static_cast<int>(devices.size());
    const int focused_idx = find_usb_focus(devices);
    const int anchor = focused_idx >= 0 ? focused_idx : (n > 0 ? std::clamp(usb_at_, 0, n - 1) : 0);
    const int first = anchor / 5 * 5;
    if (n == 0)
        ui::text(list, ink_.fonts.regular, T("Connect a USB headset, microphone or DAC."), left, card.y + 230.0f, 26.0f, kDim);
    for (int i = first; i < n && i < first + 5; ++i)
    {
        const auto &d = devices[i];
        const Rect r{left, card.y + 180.0f + (i - first) * 100.0f, card.w - 112.0f, 88.0f};
        list.rounded_rect(r, kCardRadius, kRaisedHigh);
        const bool saved = d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid;
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, usb_device_label(d), 28.0f, r.w - 180.0f),
                 r.x + 28.0f, r.y + 38.0f, 28.0f, kText);
        const std::string status = !d.reason.empty() ? d.reason : d.active ? T("In use")
                                   : d.play && d.record ? T("Speaker and microphone") : d.record ? T("Microphone") : T("Speaker");
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status, 22.0f, r.w - 56.0f),
                 r.x + 28.0f, r.y + 68.0f, 22.0f, kDim);
        if (saved)
            ui::text(list, ink_.fonts.regular, T("Saved"), r.x + r.w - 28.0f, r.cy() + 9.0f, 24.0f, kOnline, gfx::Align::right);
        if (focused_idx >= 0 && i == focused_idx) focus_outline(list, r, kCardRadius, 1.0f);
    }
    if (n > 5)
        ui::text(list, ink_.fonts.regular, std::to_string(anchor + 1) + " / " + std::to_string(n),
                 left, card.y + 700.0f, 22.0f, kDim);
    std::vector<ui::Hint> hints;
    if (n > 0)
        hints.push_back({ui::Button::dpad, T("Move")});
    if (focused_idx >= 0)
        hints.push_back({ui::Button::cross, T("Use")});
    hints.push_back({ui::Button::circle, T("Close")});
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints.data(), static_cast<int>(hints.size()),
                   card.x + card.w - 48.0f, true, layout);
}

void SettingsScreen::draw_bt(const discord::Snapshot &s, DrawList &list, float animation_time) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.78f));
    const Rect card{410.0f, 150.0f, 1100.0f, 780.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const discord::Bluetooth &b = s.bt;
    const float left = card.x + 58.0f, width = card.w - 116.0f;
    ui::text(list, ink_.fonts.display, T("Headsets"), card.x + 56.0f, card.y + 92.0f, 50.0f, kText);
    const bool pending_awaiting = bt_pending_awaiting(b);
    const bool failed = !pending_awaiting && b.state == "idle" && !b.message.empty() &&
                        std::isupper(static_cast<unsigned char>(b.message[0]));
    const bool linking = b.state == "connecting" || pending_awaiting;
    const bool busy = b.state == "scanning" || linking;
    const std::string status = b.state == "scanning" ? T("Searching for 30 seconds…")
                               : linking             ? T("Connecting…")
                               : failed              ? T(b.message)
                               : !b.name.empty()     ? T("Disconnect this one to use another.")
                                                     : T("Select one to connect it.");
    if (busy)
        spinner(list, left + 14.0f, card.y + 137.0f, 12.0f, animation_time);
    const float status_indent = busy ? 42.0f : 0.0f;
    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status, 25.0f, width - status_indent),
             left + status_indent, card.y + 146.0f, 25.0f,
             failed ? kDndInk : kDim);
    const int n = std::min(5, static_cast<int>(b.devices.size()));
    const int focused_idx = find_bt_focus(b, n);
    if (n == 0)
        ui::text(list, ink_.fonts.regular, T("None yet."), left, card.y + 230.0f, 26.0f, kDim);
    for (int i = 0; i < n; ++i)
    {
        const discord::Bluetooth::Device &d = b.devices[i];
        const bool connecting = bt_row_connecting(b, d, bt_connecting_addr_, pending_awaiting);
        const bool connected = !linking && d.addr == b.addr;
        const Rect r{card.x + 56.0f, card.y + 180.0f + i * 84.0f, card.w - 112.0f, 72.0f};
        list.rounded_rect(r, kCardRadius, kRaisedHigh);
        const char *state = connecting ? (d.paired ? T("Connecting…") : T("Pairing…"))
                            : connected ? T("Connected") : d.paired ? T("Paired") : T("New");
        const float state_right = r.x + r.w - (connecting ? 68.0f : 28.0f);
        ui::text(list, ink_.fonts.semibold,
                 fit(ink_.fonts.semibold, d.name.empty() ? d.addr : d.name, 28.0f,
                     state_right - ink_.fonts.regular.measure(state, 24.0f) - 24.0f - (r.x + 28.0f)),
                 r.x + 28.0f, r.cy() + 10.0f, 28.0f, kText);
        if (connecting)
            spinner(list, r.x + r.w - 40.0f, r.cy(), 12.0f, animation_time);
        ui::text(list, ink_.fonts.regular, state, state_right, r.cy() + 9.0f, 24.0f, connected ? kOnline : kDim, gfx::Align::right);
        if (focused_idx >= 0 && i == focused_idx)
            focus_outline(list, r, kCardRadius, 1.0f);
    }
    const bool on_connected = !linking && focused_idx >= 0 && b.devices[focused_idx].addr == b.addr;
    std::vector<ui::Hint> hints;
    if (focused_idx >= 0 && (on_connected || (!busy && b.addr.empty())))
        hints.push_back({ui::Button::cross, on_connected ? T("Disconnect") : T("Connect")});
    if (!busy && b.addr.empty())
        hints.push_back({ui::Button::square, T("Search")});
    if (focused_idx >= 0 && !busy && !on_connected && b.devices[focused_idx].paired)
        hints.push_back({ui::Button::triangle, T("Forget")});
    hints.push_back({ui::Button::circle, T("Close")});
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints.data(), static_cast<int>(hints.size()),
                   card.x + card.w - 48.0f, true, layout);
}

void SettingsScreen::draw_pair(const discord::Snapshot &s, DrawList &list, float animation_time) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kScrim.with_alpha(0.78f));
    const Rect card{410.0f, 150.0f, 1100.0f, 780.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const discord::Voice &v = s.voice;
    const bool fresh = sent_time_ < 1.5f;
    const bool done = !fresh && v.pair_state == "paired";
    std::string who;
    for (const discord::RemotePlayUser &u : v.rp_users)
        if (u.id == target_)
            who = u.name;
    const std::string title = pair_ == Pair::users || who.empty() ? T("Go Live pairing") : Tf("Go Live as {0}", {who});
    const float title_size = fit_size(ink_.fonts.display, title, 50.0f, card.w - 112.0f);
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, title, title_size, card.w - 112.0f), card.x + 56.0f,
             card.y + 92.0f, title_size, kText);
    const float left = card.x + 58.0f, width = card.w - 116.0f;

    std::vector<ui::Hint> hints;
    if (pair_ == Pair::users)
    {
        const char *about = T("Each console user pairs once. Go Live runs as the one marked.");
        ui::text(list, ink_.fonts.regular, about, left, card.y + 146.0f,
                 fit_size(ink_.fonts.regular, about, 25.0f, width), kDim);
        const int n = static_cast<int>(v.rp_users.size());
        constexpr int kVisible = 4;
        const int focused = n > 0 ? std::clamp(user_at_, 0, n - 1) : 0;
        const int first = n <= kVisible ? 0 : std::clamp(focused - kVisible + 1, 0, n - kVisible);
        if (n == 0)
            ui::text(list, ink_.fonts.regular, T("Reading the console's users…"), left, card.y + 230.0f, 26.0f, kDim);
        for (int i = first; i < n && i < first + kVisible; ++i)
        {
            const discord::RemotePlayUser &u = v.rp_users[i];
            const Rect r{card.x + 56.0f, card.y + 180.0f + (i - first) * 104.0f, card.w - 112.0f, 90.0f};
            list.push_opacity(u.paired || (u.account && u.on_screen) ? 1.0f : 0.45f);
            list.rounded_rect(r, kCardRadius, kRaisedHigh);
            const float line_w = r.w - (u.id == v.rp_use ? 268.0f : 56.0f); // up to the tag, if it has one
            const std::string name = u.name + (u.dummy ? std::string("  · ") + T("Go Live dummy") : "") +
                                     (u.on_screen ? std::string("  · ") + T("on screen") : "");
            const float name_size = fit_size(ink_.fonts.semibold, name, 28.0f, line_w);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, name, name_size, line_w), r.x + 28.0f, r.y + 40.0f,
                     name_size, kText);
            const std::string line =
                !u.account ? (u.dummy ? T("Not activated.")
                                      : T("No PSN account: Remote Play cannot pair this user."))
                : !u.paired && u.on_screen ? T("Not paired. Select to pair.")
                : !u.paired && u.dummy     ? T("Not paired.")
                : !u.paired                ? T("Not paired. To pair, switch to this user on the PS5.")
                : u.dummy                  ? T("Paired · Remote Play fallback, your controller stays yours")
                : u.on_screen              ? T("Paired · controller on USB, with voice")
                                           : T("Paired · your controller stays yours, no voice in games");
            const float line_size = fit_size(ink_.fonts.regular, line, 22.0f, line_w);
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, line_size, line_w), r.x + 28.0f,
                     r.y + 72.0f, line_size, kDim);
            if (u.id == v.rp_use)
            {
                const Rect tag{r.x + r.w - 220.0f, r.cy() - 22.0f, 196.0f, 44.0f};
                list.rounded_rect(tag, 22.0f, kAccent);
                ui::text(list, ink_.fonts.semibold, T("Go Live"), tag.cx(), tag.cy() + 8.0f,
                         fit_size(ink_.fonts.semibold, T("Go Live"), 22.0f, tag.w - 32.0f), kOnAccent,
                         gfx::Align::center);
            }
            list.pop_opacity();
            if (i == focused)
                focus_outline(list, r, kCardRadius, 1.0f);
        }
        if (n > kVisible)
            ui::text(list, ink_.fonts.regular, std::to_string(focused + 1) + " / " + std::to_string(n),
                     left, card.y + card.h - 36.0f, 22.0f, kDim);
        ui::paragraph(list, ink_.fonts.regular,
                      T("Removing a pairing "
                      "here leaves the PS5's own list of linked devices as it is."),
                      left, card.y + 600.0f, 22.0f, width, 30.0f, kFaint, 3, gfx::Align::left);
        hints = {{ui::Button::cross, T("Select")}, {ui::Button::circle, T("Close")}};
    }
    else if (pair_ == Pair::menu)
    {
        const std::vector<Option> o = options_for(v, target_);
        for (int i = 0; i < static_cast<int>(o.size()); ++i)
        {
            const Rect b{card.x + 56.0f, card.y + 170.0f + i * 96.0f, card.w - 112.0f, 80.0f};
            list.rounded_rect(b, kCardRadius, kRaisedHigh);
            ui::text(list, ink_.fonts.semibold, o[i].label, b.x + 28.0f, b.cy() + 10.0f, 28.0f,
                     o[i].act == Do::remove ? kDndInk : kText);
            if (i == menu_at_)
                focus_outline(list, b, kCardRadius, 1.0f);
        }
        hints = {{ui::Button::cross, T("Select")}, {ui::Button::circle, T("Back")}};
    }
    else if (pair_ == Pair::wait)
    {
        std::string status = T("Pairing with the console…");
        Color tone = kDim;
        if (done)
            status = T("Paired."), tone = kOnline;
        else if (!fresh && v.pair_state == "error")
            status = v.pair_error.empty() ? T("Pairing failed.") : v.pair_error, tone = kDndInk;
        const bool pairing = !done && (fresh || v.pair_state != "error");
        if (pairing)
            spinner(list, left + 14.0f, card.y + 170.0f, 12.0f, animation_time);
        const float indent = pairing ? 42.0f : 0.0f;
        ui::paragraph(list, ink_.fonts.regular, status, left + indent, card.y + 180.0f, 28.0f, width - indent, 38.0f, tone, 4,
                      gfx::Align::left);
        ui::paragraph(list, ink_.fonts.regular,
                      T("The app asks the PS5 for a pairing code itself; nothing to type."), left, card.y + 340.0f, 24.0f,
                      width, 32.0f, kFaint, 2, gfx::Align::left);
        if (done)
            hints = {{ui::Button::cross, T("Done")}};
        else if (!fresh && v.pair_state == "error")
            hints = {{ui::Button::cross, T("Try again")}, {ui::Button::square, T("Enter a PIN")}, {ui::Button::circle, T("Back")}};
        else
            hints = {{ui::Button::circle, T("Back")}};
    }
    else
    {
        pin_.draw(ink_, list, card, pin_sent_);
        std::string status;
        Color tone = kDim;
        if (pin_sent_)
        {
            if (done)
                status = T("Paired."), tone = kOnline;
            else if (!fresh && v.pair_state == "error")
                status = v.pair_error.empty() ? T("Pairing failed.") : v.pair_error, tone = kDndInk;
            else
                status = T("Pairing with the console…");
        }
        const bool pairing = pin_sent_ && !done && (fresh || v.pair_state != "error");
        if (pairing)
            spinner(list, left + 14.0f, card.y + 410.0f, 12.0f, animation_time);
        const float indent = pairing ? 42.0f : 0.0f;
        if (!status.empty())
            ui::paragraph(list, ink_.fonts.regular, status, left + indent, card.y + 420.0f, 26.0f, width - indent, 34.0f, tone, 2,
                          gfx::Align::left);
        hints = {{ui::Button::cross, done ? T("Done") : T("Pair")}, {ui::Button::circle, T("Back")}};
    }
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints.data(), static_cast<int>(hints.size()),
                   card.x + card.w - 48.0f, true, layout);
}

} // namespace screens
