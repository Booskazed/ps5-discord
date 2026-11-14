// ps5-discord - Settings (framework frame 11).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Left: the sections as cards. Right: the chosen section's rows, each a title, a line
// of description and a control (a value, a choice, a toggle, a slider or a button).
// Only controls are cards and focusable; facts (who is signed in, the version) are
// plain text. D-pad up/down moves, right (or Cross) enters the rows, left or Circle
// leaves them; on a slider or a choice left/right change it. Circle on the sections
// leaves the screen.

#include "screens/settings.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

#include "core/save_file.hpp"
#include "core/version.hpp"
#include "screens/style.hpp"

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
    sign_out,
    quit,
    update, // Check for updates, or open the update dialog
    restore, // the previous version back (asks first)
    pref, // a console-side setting (Row::key, discord::Prefs)
    bt_power,
    bt_devices, // the headset dialog
    usb_devices, // the Manual USB device picker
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
    bool meter = false; // the mic level in place of the description, while in a call
    const char *key = nullptr;             // Act::pref: the setting
    const char *const *options = nullptr;  // a choice's values, level indexes them
    int count = 0;
};

// Prefs::golive_quality. Remote Play streams 1080p at most; Discord wants H.264.
constexpr const char *kQualities[] = {"720p · 30 fps", "720p · 60 fps", "1080p · 30 fps", "1080p · 60 fps"};
// Prefs::golive_method: how Go Live gets the picture.
constexpr const char *kCaptureMethods[] = {"Hardware encoder", "Remote Play (legacy)"};
// Prefs::golive_bitrate: 0 follows the quality (the core's broadcast.c recommended_mbps), level n
// is n + 1 Mbit/s. Custom stops at what the stream tells Discord it may send: 10 Mbit/s at 720p,
// 20 at 1080p (src/stream.c max_bitrate).
constexpr const char *kBitrates[] = {"Recommended", "2 Mbit/s",  "3 Mbit/s",  "4 Mbit/s",  "5 Mbit/s",
                                     "6 Mbit/s",    "7 Mbit/s",  "8 Mbit/s",  "9 Mbit/s",  "10 Mbit/s",
                                     "11 Mbit/s",   "12 Mbit/s", "13 Mbit/s", "14 Mbit/s", "15 Mbit/s",
                                     "16 Mbit/s",   "17 Mbit/s", "18 Mbit/s", "19 Mbit/s", "20 Mbit/s"};
constexpr int kRecommendedMbps[] = {4, 6, 6, 8}; // per golive_quality, as the core's broadcast.c

Row bitrate_row(int quality, int level)
{
    const int q = std::clamp(quality, 0, 3);
    const int count = q >= 2 ? 20 : 10; // up to 20 or 10 Mbit/s
    Row r{Kind::choice, "Bitrate", "", "", 0};
    r.level = std::clamp(level, 0, count - 1);
    r.value = kBitrates[r.level];
    const std::string rec = std::to_string(kRecommendedMbps[q]) + " Mbit/s";
    r.desc = r.level ? "Recommended for this quality: " + rec + ". Lower it if viewers stutter."
                     : rec + " for this quality. Lower it if viewers stutter.";
    r.act = Act::pref;
    r.key = "golive_bitrate";
    r.options = kBitrates;
    r.count = count;
    return r;
}
// Prefs::notify_server and quiet_hours (the core's notify.c has the same hours).
constexpr const char *kServerMessages[] = {"Off", "As in Discord", "Every message"};
// Prefs::bt_handsfree: the headset in calls (overlay/src/app/discord_app.inc says the same).
constexpr const char *kCallModes[] = {"High quality", "Low latency"};
// Integer route and USB mode preferences.
constexpr const char *kAudioRoutes[] = {"Automatic", "Console", "USB controller", "Bluetooth headset", "USB audio"};
constexpr const char *kUsbModes[] = {"Automatic", "Always", "Manual", "Off"};
constexpr const char *kUsbHelp[] = {"Uses devices the PS5 can't.", "Takes PS5-supported devices during calls. Experimental.",
                                    "Uses saved device; takes PS5-supported devices during calls. Experimental.", "USB audio is off; devices stay listed."};
// Prefs::call_game_audio: game sound on external headsets during calls.
constexpr const char *kCallGameAudio[] = {"Off", "Lowered", "Full"};
// Prefs::overlay_glance.
constexpr const char *kGlance[] = {"Off", "While someone talks", "Always"};
constexpr const char *kCorners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
constexpr const char *kHold[] = {"0.3 s", "0.4 s", "0.5 s", "0.6 s", "0.7 s", "0.8 s", "0.9 s",
                                 "1.0 s", "1.1 s", "1.2 s", "1.3 s", "1.4 s", "1.5 s"};
constexpr const char *kQuiet[] = {"Off", "22:00 – 07:00", "23:00 – 08:00", "00:00 – 08:00", "21:00 – 06:00"};

template <int N>
Row choice_row(const char *title, const char *desc, const char *key, const char *const (&options)[N], int level)
{
    Row r{Kind::choice, title, desc, options[std::clamp(level, 0, N - 1)], std::clamp(level, 0, N - 1)};
    r.act = Act::pref;
    r.key = key;
    r.options = options;
    r.count = N;
    return r;
}

const char *audio_route_name(const std::string &effective)
{
    if (effective == "controller" || effective == "remote_play") return "USB controller";
    if (effective == "bluetooth") return "Bluetooth headset";
    if (effective == "usb_headset") return "USB audio";
    return "Console";
}

std::string audio_route_description(const discord::AudioRoute &route)
{
    const std::string used = audio_route_name(route.effective);
    if (route.fallback && route.choice > 0 && route.choice < 5)
        return std::string(kAudioRoutes[route.choice]) + " not connected, using " + used;
    return "Using " + used;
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
        devices.push_back({s.prefs.usb_headset_vid, s.prefs.usb_headset_pid, "", false, false, false, false, "Not connected"});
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
    {"Account", "Who is signed in on this console."},
    {"Voice & audio", "Your microphone and the call's sound."},
    {"Go Live", "Streaming your game to the call."},
    {"Headset", "A Bluetooth headset for the game and calls."},
    {"Overlay", "Your call over your games, without leaving them."},
    {"Notifications", "What shows a banner while you are elsewhere."},
    {"Appearance", "How the app sounds and moves."},
    {"Privacy", "What is kept on the console and who can see it."},
    {"About", "This build and where it comes from."},
};
constexpr int kSectionCount = sizeof kSections / sizeof *kSections;

std::string day_text(std::int64_t unix_s, int utc_offset_minutes);

// Pairing is only needed by the legacy Remote Play method.
Row go_live_pair(const discord::Voice &v, const discord::Snapshot &s)
{
    Row pair;
    pair.title = "Pairing";
    pair.act = Act::pair;
    pair.kind = Kind::value;
    const discord::RemotePlayUser *used = nullptr;
    for (const discord::RemotePlayUser &u : v.rp_users)
        if (u.id == v.rp_use)
            used = &u;
    if (used)
    {
        pair.value = "Go Live as " + used->name;
        pair.desc = "Paired with " + (used->console.empty() ? std::string("this console") : used->console) +
                    (used->since > 0 ? " since " + day_text(used->since, s.utc_offset_minutes) : std::string()) +
                    ". Select to manage.";
    }
    else
    {
        pair.value = "Not paired";
        pair.desc = "Remote Play needs a console user paired once.";
    }
    return pair;
}

std::vector<Row> rows_for(int section, const discord::Snapshot &s, const hui::Settings &app, const std::string &version)
{
    const discord::Voice &v = s.voice;
    switch (section)
    {
    case 0:
        return {
            {Kind::value, "Signed in as", "Your Discord account on this console.", s.me.name},
            {Kind::button, "Sign out",
             s.sign_out_error.empty() ? "Ends this session with Discord and forgets it here." : s.sign_out_error,
             "Sign out", 0, false, false, Act::sign_out},
            {Kind::button, "Quit Discord", "Stops calls and alerts. Closing with the PS button keeps them on.", "Quit",
             0, false, false, Act::quit},
        };
    case 1: {
        Row mic{Kind::slider, "Mic gain", "How loud you are in calls. Join one to see your level here.", "",
                s.prefs.mic_gain, false, false, Act::pref};
        mic.key = "mic_gain";
        mic.percent = 20;
        mic.meter = v.active();
        Row sensitivity{Kind::slider, "Voice sensitivity", "Higher picks up quieter speech and more background noise.", "",
                        s.prefs.mic_sensitivity, false, false, Act::pref};
        sensitivity.key = "mic_sensitivity";
        Row heard{Kind::slider, "Call volume",
                  "How loud the others sound to you.", "",
                  s.prefs.call_volume, false, false, Act::pref};
        heard.key = "call_volume";
        heard.percent = 20;
        Row headphones{Kind::slider, "Headphone volume",
                       "Bluetooth, USB and controller headphones. Console sound uses the PS5 volume.", "",
                       s.prefs.headset_volume, false, false, Act::pref};
        headphones.key = "headset_volume";
        const char *controller_help = "Use its mic and speaker in calls. USB cable required.";
        if (v.effective_owner == "remote_play")
            controller_help = "Remote Play is using the controller.";
        else if (v.controller == "remote_play")
            controller_help = "Controller audio is reserved for Remote Play.";
        else if (v.controller == "stopping")
            controller_help = "Releasing controller. Press PS when it stops.";
        else if (v.effective_owner == "controller")
            controller_help = "Using controller mic and speaker. Press PS after release.";
        else if (v.effective_owner == "usb_headset")
            controller_help = "Call audio is on your USB headset or DAC.";
        else if (v.effective_owner == "bluetooth")
            controller_help = "Call audio is on your Bluetooth headset.";
        else if (s.prefs.controller_audio)
        {
            if (v.controller == "starting")
                controller_help = "Connecting USB controller audio...";
            else if (v.controller == "missing")
                controller_help = "Connect your controller with a USB data cable.";
            else if (v.controller == "error")
                controller_help = "Could not start. Reconnect USB, then try again.";
            else
                controller_help = "Starts automatically in calls. USB cable required.";
        }
        std::vector<Row> rows = {
            choice_row("Speaker", audio_route_description(v.speaker).c_str(), "speaker", kAudioRoutes, s.prefs.speaker),
            choice_row("Microphone", audio_route_description(v.microphone).c_str(), "microphone", kAudioRoutes, s.prefs.microphone),
            choice_row("USB headset", kUsbHelp[std::clamp(s.prefs.usb_headset, 0, 3)], "usb_headset", kUsbModes, s.prefs.usb_headset),
        };
        if (s.prefs.usb_headset == 2)
        {
            Row device{Kind::value, "USB device", "Select a connected USB audio device.", "None", 0, false, false, Act::usb_devices};
            for (const auto &d : usb_choices(s))
                if (d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid)
                {
                    device.value = usb_device_label(d);
                    device.desc = d.reason.empty() ? (d.active ? "In use" : "Saved USB device") : d.reason;
                    break;
                }
            rows.push_back(device);
        }
        rows.insert(rows.end(), {mic, sensitivity, heard, headphones,
                    choice_row("Game audio in calls", "USB and Bluetooth headsets. Lowered turns the game down while people talk.",
                               "call_game_audio", kCallGameAudio, s.prefs.call_game_audio),
                    toggle_row("Controller audio", controller_help, "controller_audio", s.prefs.controller_audio)});
        return rows;
    }
    case 2: {
        std::vector<Row> rows = {
            choice_row("Quality", "From the next Go Live on. Above 720p · 30 fps may need Nitro.",
                       "golive_quality", kQualities, s.prefs.golive_quality),
            bitrate_row(s.prefs.golive_quality, s.prefs.golive_bitrate),
            choice_row("Capture method", s.prefs.golive_method == 1
                           ? "Remote Play needs a USB controller and pairing."
                           : "Leaves the controller alone. No USB or pairing needed.",
                       "golive_method", kCaptureMethods, s.prefs.golive_method),
        };
        if (s.prefs.golive_method == 1)
            rows.push_back(go_live_pair(v, s));
        return rows;
    }
    case 3: {
        const discord::Bluetooth &b = s.bt;
        if (b.state.empty() || b.state == "unavailable")
            return {{Kind::info, "Bluetooth", "Not in this build.", ""}};
        Row power{Kind::toggle, "Bluetooth",
                  !b.enabled                    ? "Uses a USB Bluetooth adapter, not the PS5's own."
                  : b.on                        ? b.adapter
                  : std::isupper(static_cast<unsigned char>(b.message[0])) ? b.message
                                                : "Starting the adapter…",
                  "", 0, b.enabled, false, Act::bt_power};
        if (!b.on)
            return {power};
        Row headset{Kind::value, "Headset", "", "None", 0, false, false, Act::bt_devices};
        if (!b.name.empty())
        {
            headset.value = b.name;
            headset.desc = b.mic == "failed"       ? "Its mic did not start, so calls use hands-free"
                           : b.route == "airpods"  ? "Sound and mic in high quality"
                           : b.route == "a2dp"     ? "Calls switch it to hands-free"
                                                   : "Hands-free for this call";
            if (b.delay_ms > 0 && b.route != "hands-free")
                headset.desc += " · " + std::to_string(b.delay_ms) + " ms delay";
        }
        else if (b.state == "connecting")
            headset.value = "Connecting…", headset.desc = "A paired headset is coming on.";
        else
            headset.desc = "Select to connect or pair one.";
        if (!b.airpods) // other headsets are always hands-free in calls
            return {power, headset};
        return {power, headset,
                choice_row("Call mode", "Low latency uses hands-free: less delay, phone-quality sound.",
                           "bt_handsfree", kCallModes, s.prefs.bt_handsfree ? 1 : 0)};
    }
    case 4: {
        const std::string &st = s.overlay_state;
        if (st.empty())
            return {{Kind::info, "In-game overlay", "Not in this build.", ""}};
        Row on = toggle_row("In-game overlay",
                            !s.prefs.overlay      ? "Shows the call over your games."
                            : st == "running"     ? "Ready in your games."
                            : st == "outdated"    ? "An update is ready. Reload it below."
                            : st == "starting"    ? "Loading…"
                            : st == "reloading"   ? "Reloading the home screen…"
                                                  : "Not loaded. Reload it below.",
                            "overlay", s.prefs.overlay);
        if (!s.prefs.overlay)
            return {on};
        Row reload{Kind::button, "Reload overlay",
                   st == "reloading" ? "About half a minute." : "Reloads the PS5 home screen once. Your game keeps running.",
                   "Reload", 0, false, false, Act::overlay_reload}; // the core refuses one while reloading
        return {
            on,
            choice_row("Talking card", "Who is talking, while the panel is closed.", "overlay_glance", kGlance,
                       s.prefs.overlay_glance),
            choice_row("Pill corner", "Live status, while the panel is closed.", "overlay_pill_corner", kCorners,
                       s.prefs.overlay_pill_corner),
            choice_row("Card corner", "Where the talking card sits.", "overlay_card_corner", kCorners,
                       s.prefs.overlay_card_corner),
            choice_row("Hold Options", "Opens the panel; most games pause first. L3+R3 works too.", "overlay_hold",
                       kHold, s.prefs.overlay_hold),
            toggle_row("Load at start", "If it isn't loaded when Discord starts, the home screen reloads after a notice.",
                       "overlay_autoload", s.prefs.overlay_autoload),
            reload,
        };
    }
    case 5:
        return {
            toggle_row("Direct messages and mentions", "DMs and @mentions. Chats muted in Discord stay quiet.", "notify_dm", s.prefs.notify_dm),
            choice_row("Server messages", "As in Discord follows each server's notification setting.",
                       "notify_server", kServerMessages, s.prefs.notify_server),
            toggle_row("PS5 alerts while playing", "When a game covers the app, the PS5 shows who wrote.",
                       "notify_system", s.prefs.notify_system),
            toggle_row("Alerts during Go Live", "Off keeps your messages off your stream.", "notify_live",
                       s.prefs.notify_live),
            choice_row("Quiet hours", "No sounds and no PS5 alerts; banners in the app still show.", "quiet_hours",
                       kQuiet, s.prefs.quiet_hours),
        };
    case 6:
        return {
            {Kind::slider, "Interface sounds", "Moving around, selecting and going back.", "", app.ui_volume, false, false,
             Act::ui_volume},
            {Kind::slider, "Sound effects", "Calls, banners and other cues.", "", app.sfx_volume, false, false,
             Act::sfx_volume},
            {Kind::toggle, "Reduced motion", "Fewer and shorter animations.", "", 0, app.reduced_motion, false,
             Act::motion},
            {Kind::toggle, "Swap Cross and Circle", "Circle selects, Cross goes back.", "", 0, app.swap_confirm, false,
             Act::swap},
        };
    case 7:
        return {
            toggle_row("Show what I'm playing", "Your PS5 game on Discord. Covers: prosperopatches.com",
                       "share_game", s.prefs.share_game),
            {Kind::info, "Kept on this console",
             "Your sign-in is encrypted to this console, and nothing on your network can reach the app.", ""},
        };
    default: {
        const discord::Update &u = s.update;
        // An older core has no update object: no row.
        std::vector<Row> rows{{Kind::value, "Version", "", version.empty() ? "development" : version}};
        if (!u.state.empty())
        {
            const bool open = u.state == "available" || u.state == "ready" || u.state == "downloading" ||
                              u.state == "unpacking";
            std::string desc = u.state == "checking"      ? "Checking..."
                               : u.state == "available"   ? "Version " + u.version + " available"
                               : u.state == "downloading" ? "Downloading " + std::to_string(u.total > 0 ? u.done * 100 / u.total : 0) + "%"
                               : u.state == "unpacking"   ? "Unpacking..."
                               : u.state == "ready"       ? "Ready: restart to finish"
                               : u.state == "applying"    ? "Restarting..."
                               : u.state == "restoring"   ? "Rolling back..."
                               : u.state == "failed"      ? (u.error.empty() ? "The last update failed" : u.error)
                               : !u.error.empty()         ? u.error
                               : !u.check_error.empty()   ? u.check_error
                                                          : "Up to date";
            rows.push_back({Kind::button, "Updates", desc, open ? "Open" : "Check", 0, false, false, Act::update});
            if (!u.previous.empty() && u.state == "none")
                rows.push_back({Kind::button, "Previous version", "Roll back to " + u.previous, "Roll back", 0, false,
                                false, Act::restore});
        }
        rows.insert(rows.end(), {
            {Kind::value, "License", "", "AGPL-3.0"},
            {Kind::value, "Source", "", "github.com/abhi245y/ps5-discord"},
            {Kind::value, "Emoji", "", "Twemoji, CC-BY 4.0"},
        });
        return rows;
    }
    }
}

// "Oct 28, 2026" for a unix time in the console's time zone.
std::string day_text(std::int64_t unix_s, int utc_offset_minutes)
{
    static const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::time_t t = static_cast<std::time_t>(unix_s + static_cast<std::int64_t>(utc_offset_minutes) * 60);
    std::tm tm{};
    gmtime_r(&t, &tm);
    return std::string(kMonths[tm.tm_mon % 12]) + " " + std::to_string(tm.tm_mday) + ", " +
           std::to_string(tm.tm_year + 1900);
}

bool focusable(const Row &r)
{
    return !r.soon && r.act != Act::none;
}

// ---- drawing pieces ------------------------------------------------------------

constexpr float kSecX = kMargin, kSecY = 140.0f, kSecW = 500.0f, kSecH = 84.0f, kSecGap = 12.0f; // nine fit above 994
constexpr float kPanelX = 620.0f, kPanelY = 124.0f, kPanelW = 1920.0f - kMargin - kPanelX, kPanelH = 870.0f;
constexpr float kRowX = kPanelX + 32.0f, kRowW = kPanelW - 64.0f, kRowY = 282.0f, kRowH = 96.0f, kRowGap = 12.0f;
constexpr float kScrollMargin = 12.0f;

// Content coordinates include room for the focus outline at both ends.
Rect section_rect(int index)
{
    return {kScrollMargin, kScrollMargin + index * (kSecH + kSecGap), kSecW, kSecH};
}

Rect row_rect(int index)
{
    return {kScrollMargin, kScrollMargin + index * (kRowH + kRowGap), kRowW, kRowH};
}

void section_icon(DrawList &list, int section, float cx, float cy, Color c)
{
    switch (section)
    {
    case 0: // a person
        list.circle(cx, cy - 9.0f, 9.0f, c);
        list.rounded_rect({cx - 15.0f, cy + 4.0f, 30.0f, 16.0f}, 8.0f, c);
        break;
    case 1:
        speaking_bars(list, cx, cy, 28.0f, c);
        break;
    case 2: // a screen, live
        list.rounded_rect({cx - 18.0f, cy - 13.0f, 36.0f, 24.0f}, 5.0f, c);
        list.rounded_rect({cx - 14.0f, cy - 9.0f, 28.0f, 16.0f}, 3.0f, Color::rgb(0x2a2e36));
        list.circle(cx, cy - 1.0f, 4.0f, c);
        list.rounded_rect({cx - 9.0f, cy + 14.0f, 18.0f, 4.0f}, 2.0f, c);
        break;
    case 3:
        headphones(list, cx, cy, c);
        break;
    case 4: // two layers: the overlay over the game
        list.rounded_rect({cx - 16.0f, cy - 6.0f, 26.0f, 20.0f}, 5.0f, c);
        list.rounded_rect({cx - 8.0f, cy - 16.0f, 26.0f, 20.0f}, 5.0f, Color::rgb(0x2a2e36));
        list.rounded_rect({cx - 6.0f, cy - 14.0f, 22.0f, 16.0f}, 4.0f, c);
        break;
    case 5: // a bell
        list.rounded_rect({cx - 12.0f, cy - 14.0f, 24.0f, 24.0f}, 10.0f, c);
        list.rounded_rect({cx - 16.0f, cy + 6.0f, 32.0f, 6.0f}, 3.0f, c);
        list.circle(cx, cy + 16.0f, 4.0f, c);
        break;
    case 6: // a brush
        list.line(cx + 12.0f, cy - 14.0f, cx - 4.0f, cy + 4.0f, 6.0f, c);
        list.circle(cx - 8.0f, cy + 9.0f, 7.0f, c);
        break;
    case 7: // a shield
        list.rounded_rect({cx - 13.0f, cy - 15.0f, 26.0f, 22.0f}, 5.0f, c);
        list.line(cx - 13.0f, cy + 4.0f, cx, cy + 17.0f, 6.0f, c);
        list.line(cx + 13.0f, cy + 4.0f, cx, cy + 17.0f, 6.0f, c);
        break;
    default: // i
        list.circle(cx, cy - 11.0f, 3.5f, c);
        list.rounded_rect({cx - 3.0f, cy - 3.0f, 6.0f, 19.0f}, 3.0f, c);
        break;
    }
}

void chevron(DrawList &list, float x, float cy, Color c)
{
    list.line(x - 6.0f, cy - 10.0f, x + 4.0f, cy, 3.0f, c);
    list.line(x + 4.0f, cy, x - 6.0f, cy + 10.0f, 3.0f, c);
}

void toggle(DrawList &list, float right, float cy, bool on)
{
    const Rect r{right - 76.0f, cy - 20.0f, 76.0f, 40.0f};
    list.rounded_rect(r, 20.0f, on ? kCoral : kRaisedHigh);
    list.circle(on ? r.x + r.w - 20.0f : r.x + 20.0f, cy, 15.0f, Color::rgb(0xffffff));
}

void slider(DrawList &list, const Ink &ink, float right, float cy, int level, int percent)
{
    const float w = 320.0f, x = right - 110.0f - w, t = static_cast<float>(level) / 10.0f;
    list.rounded_rect({x, cy - 4.0f, w, 8.0f}, 4.0f, kRaisedHigh);
    list.rounded_rect({x, cy - 4.0f, std::max(8.0f, w * t), 8.0f}, 4.0f, kCoral);
    list.circle(x + w * t, cy, 13.0f, Color::rgb(0xffffff));
    list.circle(x + w * t, cy, 7.0f, kCoral);
    ui::text(list, ink.fonts.regular, std::to_string(level * percent) + "%", right, cy + 9.0f, 25.0f, kText,
             gfx::Align::right);
}

} // namespace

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
        scroll->style.theme.text_muted = kDim;
        scroll->style.theme.focus = kCoral;
        scroll->style.theme.omega = 16.0f;
    }
}

void SettingsScreen::open()
{
    section_ = 0;
    row_ = 0;
    in_rows_ = false;
    confirm_ = Confirm::none;
    pair_ = Pair::none;
    bt_open_ = false;
    usb_open_ = false;
    sections_scroll_.scroll_to(0.0f, 0.0f, true);
    rows_scroll_.scroll_to(0.0f, 0.0f, true);
}

void SettingsScreen::start_pin()
{
    pair_ = Pair::pin;
    pin_sent_ = false;
    std::fill(std::begin(pin_), std::end(pin_), -1);
    pin_at_ = 0;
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
                return {{"Pair", Do::pair}};
            std::vector<Option> o;
            if (v.rp_use != u.id)
                o.push_back({"Use for Go Live", Do::use});
            if (u.on_screen) // the console pairs only the user signed in on screen
                o.push_back({"Pair again", Do::pair});
            o.push_back({"Remove pairing", Do::remove});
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
    auto send = [&](discord::Request::Kind kind, const std::string &pin = {}) {
        discord::Request r;
        r.kind = kind;
        r.user_id = target_;
        r.content = pin;
        requests.push_back(r);
        sent_time_ = 0.0f;
    };
    const bool fresh = sent_time_ < 1.5f;
    const std::string &st = v.pair_state;
    const bool done = !fresh && st == "paired";
    if (pair_ == Pair::users)
    {
        const int n = static_cast<int>(v.rp_users.size());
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
            if (!u.account || (!u.paired && !u.on_screen))
                feedback.play(hui::audio::Cue::error); // needs a PSN account, and to be the user on screen
            else if (!u.paired)
            {
                pair_ = Pair::wait; // the core gets the PIN itself; the boxes only if it cannot
                send(discord::Request::Kind::remoteplay_pair);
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
    if (input.is_pressed(Action::back) || (done && input.is_pressed(Action::confirm)))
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
                send(discord::Request::Kind::remoteplay_pair);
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
            send(discord::Request::Kind::remoteplay_pair);
        else if (!fresh && st == "error" && input.is_pressed(Action::west))
            start_pin();
        return;
    }
    // The PIN boxes.
    if (pin_sent_ && (fresh || st == "pairing"))
        return; // waiting for the console
    for (char c : input.typed) // a hardware keyboard types the digits straight in
    {
        if (c >= '0' && c <= '9')
        {
            pin_[pin_at_] = c - '0';
            pin_at_ = std::min(7, pin_at_ + 1);
        }
        else if (c == '\b')
        {
            if (pin_[pin_at_] < 0 && pin_at_ > 0)
                --pin_at_;
            pin_[pin_at_] = -1;
        }
    }
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int step = input.nav == Direction::up ? 1 : 9;
        pin_[pin_at_] = pin_[pin_at_] < 0 ? 0 : (pin_[pin_at_] + step) % 10;
        feedback.play(hui::audio::Cue::slider);
    }
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int next = pin_at_ + (input.nav == Direction::right ? 1 : -1);
        if (next >= 0 && next < 8)
        {
            pin_at_ = next;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    if (input.is_pressed(Action::confirm))
    {
        std::string pin;
        for (int d : pin_)
            if (d >= 0)
                pin += static_cast<char>('0' + d);
        if (pin.size() == 8)
        {
            send(discord::Request::Kind::remoteplay_pair, pin);
            pin_sent_ = true;
            feedback.play(hui::audio::Cue::select);
        }
        else
            feedback.play(hui::audio::Cue::error);
    }
}

// The headset dialog. One headset at a time: while one is connected, the others wait.
void SettingsScreen::update_bt(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                               std::vector<discord::Request> &requests)
{
    const discord::Bluetooth &b = s.bt;
    const int n = std::min(5, static_cast<int>(b.devices.size()));
    const bool busy = b.state == "scanning" || b.state == "connecting";
    auto send = [&](const char *what, const std::string &addr = {}) {
        discord::Request r;
        r.kind = discord::Request::Kind::bt;
        r.content = what;
        r.user_id = addr;
        requests.push_back(r);
    };
    bt_at_ = std::clamp(bt_at_, 0, std::max(0, n - 1));
    const discord::Bluetooth::Device *d = bt_at_ < n ? &b.devices[bt_at_] : nullptr;
    const bool this_one = d && d->addr == b.addr;
    if (input.is_pressed(Action::back) || !b.on)
    {
        bt_open_ = false;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
    {
        bt_at_ = (bt_at_ + (input.nav == Direction::down ? 1 : n - 1)) % n;
        feedback.play(hui::audio::Cue::focus);
    }
    else if (input.is_pressed(Action::confirm) && d)
    {
        if (this_one)
            send("disconnect"), feedback.play(hui::audio::Cue::toggle);
        else if (busy || !b.addr.empty())
            feedback.play(hui::audio::Cue::error);
        else
            send("connect", d->addr), feedback.play(hui::audio::Cue::select);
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
    sent_time_ += dt;
    const int previous_section = section_;
    const bool stay = handle_input(s, input, feedback, requests, app, changed);

    const std::vector<Row> rows = rows_for(section_, s, app, version_);
    sections_scroll_.set_content_size(sections_scroll_.bounds().w,
                                      kSectionCount * (kSecH + kSecGap) - kSecGap + 2.0f * kScrollMargin);
    const float rows_height = rows.empty() ? 0.0f
        : static_cast<float>(rows.size()) * (kRowH + kRowGap) - kRowGap + 2.0f * kScrollMargin;
    rows_scroll_.set_content_size(rows_scroll_.bounds().w, rows_height);
    if (section_ != previous_section || rows_scroll_.max_y() == 0.0f)
        rows_scroll_.scroll_to(0.0f, 0.0f, true);
    sections_scroll_.style.reduced_motion = app.reduced_motion;
    rows_scroll_.style.reduced_motion = app.reduced_motion;
    sections_scroll_.reveal(section_rect(section_), app.reduced_motion);
    if (in_rows_ && row_ >= 0 && row_ < static_cast<int>(rows.size()))
        rows_scroll_.reveal(row_rect(row_), app.reduced_motion);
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
    const std::vector<Row> rows = rows_for(section_, s, app, version_);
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
        }
        if (input.nav == Direction::right || input.is_pressed(Action::confirm))
        {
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

    if (row_ >= static_cast<int>(rows.size()) || !focusable(rows[row_]))
        row_ = std::max(0, first_row());
    const Row &row = rows[row_];
    const bool is_slider = row.kind == Kind::slider || row.kind == Kind::choice;
    if (input.is_pressed(Action::back) || (input.nav == Direction::left && !is_slider))
    {
        in_rows_ = false;
        feedback.play(hui::audio::Cue::back);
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
    }
    if (is_slider && (input.nav == Direction::left || input.nav == Direction::right))
    {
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
            else if (row.kind == Kind::choice) // Cross steps through them too
            {
                set_pref(row.key, (row.level + 1) % row.count);
                feedback.play(hui::audio::Cue::slider);
            }
            break;
        case Act::update:
            if (row.value == "Open")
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
        case Act::usb_devices:
            usb_open_ = true;
            usb_at_ = 0;
            for (int i = 0; const auto &d : usb_choices(s))
            {
                if (d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid) usb_at_ = i;
                ++i;
            }
            feedback.play(hui::audio::Cue::modal_open);
            break;
        case Act::bt_devices:
            bt_open_ = true;
            bt_at_ = 0;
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
        case Act::pair:
            feedback.play(hui::audio::Cue::modal_open);
            pair_ = Pair::users;
            user_at_ = 0; // start on the Go Live user, else the one on screen
            for (int i = 0; i < static_cast<int>(s.voice.rp_users.size()); ++i)
                if (s.voice.rp_users[i].id == s.voice.rp_use ||
                    (s.voice.rp_use.empty() && s.voice.rp_users[i].on_screen))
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
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kGround);
    ui::text(list, ink_.fonts.display, "Settings", kMargin, kTitleBaseline, kTitleSize, kText);

    ui::Canvas canvas{list, ink_.fonts};
    sections_scroll_.begin(canvas);
    for (int i = 0; i < kSectionCount; ++i)
    {
        const Rect r = section_rect(i);
        const bool chosen = i == section_;
        list.rounded_rect(r, kCardRadius, kRaised);
        list.circle(r.x + 56.0f, r.cy(), 34.0f, chosen ? Color::rgb(0xff7a59, 0.22f) : kRaisedHigh);
        section_icon(list, i, r.x + 56.0f, r.cy(), chosen ? kCoral : kText);
        ui::text(list, ink_.fonts.semibold, kSections[i].name, r.x + 112.0f, r.cy() + 11.0f, 30.0f, kText);
        chevron(list, r.x + r.w - 34.0f, r.cy(), chosen ? kCoral : kDim);
        if (chosen)
            focus_outline(list, r, kCardRadius, in_rows_ ? 0.35f : 1.0f);
    }
    sections_scroll_.end(canvas);
    sections_scroll_.draw(canvas);

    const Rect panel{kPanelX, kPanelY, kPanelW, kPanelH};
    list.bordered_rect(panel, 28.0f, Color::rgb(0x1b1e24), 1.0f, kLine);
    ui::text(list, ink_.fonts.display, kSections[section_].name, kPanelX + 40.0f, kPanelY + 76.0f, 50.0f, kText);
    ui::text(list, ink_.fonts.regular, kSections[section_].about, kPanelX + 42.0f, kPanelY + 122.0f, 26.0f, kDim);

    const std::vector<Row> rows = rows_for(section_, s, app, version_);
    rows_scroll_.begin(canvas);
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
    {
        const Row &row = rows[i];
        const Rect r = row_rect(i);
        const float right = r.x + r.w - 32.0f, cy = r.cy();
        list.push_opacity(row.soon ? 0.4f : 1.0f);
        // Controls are cards; facts are text on the panel, with a rule under them.
        if (focusable(row) || row.soon)
            list.rounded_rect(r, kCardRadius, kRaised);
        else
            list.rounded_rect({r.x + 28.0f, r.y + r.h + kRowGap * 0.5f - 1.0f, r.w - 56.0f, 1.0f}, 0.0f, kLine);
        const std::string desc = row.soon ? "Coming in a later build." : row.desc;
        const bool alone = desc.empty() && !row.meter; // no line under it: the title sits centred
        ui::text(list, ink_.fonts.semibold, row.title, r.x + 28.0f, alone ? cy + 10.0f : r.y + 42.0f, 28.0f, kText);
        // The description gets the row's width, less the control at the right.
        const float control = row.kind == Kind::info     ? 0.0f
                              : row.kind == Kind::button ? 260.0f
                              : row.kind == Kind::toggle ? 120.0f
                              : row.kind == Kind::value || row.kind == Kind::choice ? r.w * 0.36f
                                                                                     : 480.0f;
        if (row.meter)
            mic_meter(list, r.x + 28.0f, r.y + 67.0f, 280.0f, // as the call hears it: after the volume
                      std::min(1.0f, s.voice.mic_level * static_cast<float>(row.level) / 5.0f), s.voice.muted);
        else
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, desc, 22.0f, r.w - 56.0f - control),
                     r.x + 28.0f, r.y + 74.0f, 22.0f, kDim);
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
        case Kind::choice: { // ‹ value ›, each arrow faint at its end
            const float w = 300.0f;
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, row.value, 26.0f, w - 48.0f),
                     right - w * 0.5f, cy + 9.0f, 26.0f, kText,
                     gfx::Align::center);
            chevron(list, right - 6.0f, cy, row.level < row.count - 1 ? kDim : kLine);
            list.line(right - w + 6.0f, cy - 10.0f, right - w - 4.0f, cy, 3.0f, row.level > 0 ? kDim : kLine);
            list.line(right - w - 4.0f, cy, right - w + 6.0f, cy + 10.0f, 3.0f, row.level > 0 ? kDim : kLine);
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
            list.rounded_rect(b, 28.0f, kCoral);
            ui::text(list, ink_.fonts.semibold, row.value, b.cx(), cy + 9.0f, 26.0f, kOnCoral, gfx::Align::center);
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

    const bool on_slider = in_rows_ && row_ < static_cast<int>(rows.size()) &&
                           (rows[row_].kind == Kind::slider || rows[row_].kind == Kind::choice);
    const ui::Hint hints[] = {{ui::Button::dpad, on_slider ? "Adjust" : "Move"},
                              {ui::Button::cross, "Select"},
                              {ui::Button::circle, "Back"}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 3, 1920.0f - kMargin, true, layout);

    if (pair_ != Pair::none)
        draw_pair(s, list);
    if (bt_open_)
        draw_bt(s, list);
    if (usb_open_)
        draw_usb(s, list);
    if (confirm_ == Confirm::sign_out)
        confirm_card(list, ink_, "Sign out?",
                     "Discord ends this console's session and the app forgets it. A call or Go Live stops. To "
                     "come back, scan the QR code again.",
                     "Sign out");
    else if (confirm_ == Confirm::quit)
        confirm_card(list, ink_, "Quit Discord?", kQuitText, "Quit");
    else if (confirm_ == Confirm::overlay_reload)
        confirm_card(list, ink_, "Reload the home screen?",
                     "The PS5 home screen restarts to load the overlay. Open games and apps keep running; "
                     "reopen them from the home screen.",
                     "Reload");
    else if (confirm_ == Confirm::restore)
        confirm_card(list, ink_, "Roll back the update?",
                     "The app closes, a call or Go Live ends, and " + s.update.previous +
                         " comes back. Open Discord again to use it. Check for updates offers this version again.",
                     "Roll back");
    else if (confirm_ == Confirm::quality)
        confirm_card(list, ink_, std::string("Use ") + kQualities[std::clamp(quality_, 0, 3)] + "?",
                     "Discord allows this only with Nitro or in a boosted server. Without them it may lag or fail "
                     "for viewers, and Discord could act on your account. 720p · 30 fps is recommended.",
                     "Use it");
}

void SettingsScreen::update_usb(const discord::Snapshot &s, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                                 std::vector<discord::Request> &requests)
{
    const auto devices = usb_choices(s);
    const int n = static_cast<int>(devices.size());
    usb_at_ = std::clamp(usb_at_, 0, std::max(0, n - 1));
    if (input.is_pressed(Action::back))
    {
        usb_open_ = false;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if ((input.nav == Direction::up || input.nav == Direction::down) && n > 0)
    {
        usb_at_ = (usb_at_ + (input.nav == Direction::down ? 1 : n - 1)) % n;
        feedback.play(hui::audio::Cue::focus);
    }
    else if (input.is_pressed(Action::confirm) && n > 0)
    {
        const auto &d = devices[usb_at_];
        for (const auto &[key, value] : {std::pair{"usb_headset_vid", d.vid}, std::pair{"usb_headset_pid", d.pid}})
        {
            discord::Request r;
            r.kind = discord::Request::Kind::set_pref;
            r.content = key;
            r.value = value;
            requests.push_back(r);
        }
        usb_open_ = false;
        feedback.play(hui::audio::Cue::select);
    }
}

void SettingsScreen::draw_usb(const discord::Snapshot &s, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.78f));
    const Rect card{410.0f, 150.0f, 1100.0f, 780.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const float left = card.x + 56.0f;
    ui::text(list, ink_.fonts.display, "USB device", left, card.y + 92.0f, 50.0f, kText);
    ui::text(list, ink_.fonts.regular, "Manual takes PS5-supported devices during calls. Experimental.",
             left, card.y + 146.0f, 25.0f, kDim);
    const auto devices = usb_choices(s);
    const int n = static_cast<int>(devices.size()), at = std::clamp(usb_at_, 0, std::max(0, n - 1));
    const int first = at / 5 * 5;
    if (n == 0)
        ui::text(list, ink_.fonts.regular, "Connect a USB headset, microphone or DAC.", left, card.y + 230.0f, 26.0f, kDim);
    for (int i = first; i < n && i < first + 5; ++i)
    {
        const auto &d = devices[i];
        const Rect r{left, card.y + 180.0f + (i - first) * 94.0f, card.w - 112.0f, 82.0f};
        list.rounded_rect(r, kCardRadius, kRaisedHigh);
        const bool saved = d.vid == s.prefs.usb_headset_vid && d.pid == s.prefs.usb_headset_pid;
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, usb_device_label(d), 28.0f, r.w - 180.0f),
                 r.x + 28.0f, r.y + 32.0f, 28.0f, kText);
        const std::string status = !d.reason.empty() ? d.reason : d.active ? "In use"
                                   : d.play && d.record ? "Speaker and microphone" : d.record ? "Microphone" : "Speaker";
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status, 22.0f, r.w - 56.0f),
                 r.x + 28.0f, r.y + 62.0f, 22.0f, kDim);
        if (saved)
            ui::text(list, ink_.fonts.regular, "Saved", r.x + r.w - 28.0f, r.y + 32.0f, 24.0f, kOnline, gfx::Align::right);
        if (i == at) focus_outline(list, r, kCardRadius, 1.0f);
    }
    if (n > 5)
        ui::text(list, ink_.fonts.regular, std::to_string(at + 1) + " / " + std::to_string(n),
                 left, card.y + 680.0f, 22.0f, kDim);
    const ui::Hint hints[] = {{ui::Button::dpad, "Move"}, {ui::Button::cross, "Use"}, {ui::Button::circle, "Close"}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 3, card.x + card.w - 48.0f, true, layout);
}

void SettingsScreen::draw_bt(const discord::Snapshot &s, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.78f));
    const Rect card{410.0f, 150.0f, 1100.0f, 780.0f};
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const discord::Bluetooth &b = s.bt;
    const float left = card.x + 58.0f, width = card.w - 116.0f;
    ui::text(list, ink_.fonts.display, "Headsets", card.x + 56.0f, card.y + 92.0f, 50.0f, kText);
    const bool failed = b.state == "idle" && std::isupper(static_cast<unsigned char>(b.message[0]));
    const std::string status = b.state == "scanning"     ? "Searching for 30 seconds…"
                               : b.state == "connecting" ? "Connecting…"
                               : failed                  ? b.message
                               : !b.name.empty()         ? "Disconnect this one to use another."
                                                         : "Select one to connect it.";
    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status, 25.0f, width), left, card.y + 146.0f, 25.0f,
             failed ? kDnd : kDim);
    const int n = std::min(5, static_cast<int>(b.devices.size()));
    if (n == 0)
        ui::text(list, ink_.fonts.regular, "None yet.", left, card.y + 230.0f, 26.0f, kDim);
    for (int i = 0; i < n; ++i)
    {
        const discord::Bluetooth::Device &d = b.devices[i];
        const bool connected = d.addr == b.addr;
        const Rect r{card.x + 56.0f, card.y + 180.0f + i * 84.0f, card.w - 112.0f, 72.0f};
        list.rounded_rect(r, kCardRadius, kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, d.name.empty() ? d.addr : d.name, 28.0f, r.w - 300.0f),
                 r.x + 28.0f, r.cy() + 10.0f, 28.0f, kText);
        ui::text(list, ink_.fonts.regular, connected ? "Connected" : d.paired ? "Paired" : "New", r.x + r.w - 28.0f,
                 r.cy() + 9.0f, 24.0f, connected ? kOnline : kDim, gfx::Align::right);
        if (i == bt_at_)
            focus_outline(list, r, kCardRadius, 1.0f);
    }
    ui::paragraph(list, ink_.fonts.regular,
                  "To add one, put it in pairing mode (AirPods: in the open case, hold the button on the back), "
                  "then search. Keep it close to the adapter.",
                  left, card.y + 620.0f, 22.0f, width, 30.0f, kFaint, 2, gfx::Align::left);
    const bool busy = b.state == "scanning" || b.state == "connecting";
    const bool on_connected = bt_at_ < n && b.devices[bt_at_].addr == b.addr;
    std::vector<ui::Hint> hints;
    if (n > 0 && (on_connected || (!busy && b.name.empty())))
        hints.push_back({ui::Button::cross, on_connected ? "Disconnect" : "Connect"});
    if (!busy && b.name.empty())
        hints.push_back({ui::Button::square, "Search"});
    if (n > 0 && !busy && !on_connected && b.devices[bt_at_].paired)
        hints.push_back({ui::Button::triangle, "Forget"});
    hints.push_back({ui::Button::circle, "Close"});
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints.data(), static_cast<int>(hints.size()),
                   card.x + card.w - 48.0f, true, layout);
}

void SettingsScreen::draw_pair(const discord::Snapshot &s, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.78f));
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
    ui::text(list, ink_.fonts.display, pair_ == Pair::users || who.empty() ? "Go Live pairing" : "Go Live as " + who,
             card.x + 56.0f, card.y + 92.0f, 50.0f, kText);
    const float left = card.x + 58.0f, width = card.w - 116.0f;

    std::vector<ui::Hint> hints;
    if (pair_ == Pair::users)
    {
        ui::text(list, ink_.fonts.regular, "Each console user pairs once. Go Live runs as the one marked.", left,
                 card.y + 146.0f, 25.0f, kDim);
        const int n = static_cast<int>(v.rp_users.size());
        if (n == 0)
            ui::text(list, ink_.fonts.regular, "Reading the console's users…", left, card.y + 230.0f, 26.0f, kDim);
        for (int i = 0; i < n && i < 4; ++i)
        {
            const discord::RemotePlayUser &u = v.rp_users[i];
            const Rect r{card.x + 56.0f, card.y + 180.0f + i * 104.0f, card.w - 112.0f, 90.0f};
            list.push_opacity(u.account && (u.paired || u.on_screen) ? 1.0f : 0.45f);
            list.rounded_rect(r, kCardRadius, kRaisedHigh);
            ui::text(list, ink_.fonts.semibold, u.name + (u.on_screen ? "  · on screen" : ""), r.x + 28.0f,
                     r.y + 40.0f, 28.0f, kText);
            const std::string line = !u.account  ? "No PSN account: Remote Play cannot pair this user."
                                     : !u.paired && u.on_screen ? "Not paired. Select to pair."
                                     : !u.paired ? "Not paired. To pair, switch to this user on the PS5."
                                     : u.on_screen ? "Paired · controller on USB, with voice"
                                                   : "Paired · your controller stays yours, no voice in games";
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 22.0f, r.w - 300.0f), r.x + 28.0f,
                     r.y + 72.0f, 22.0f, kDim);
            if (u.id == v.rp_use)
            {
                const Rect tag{r.x + r.w - 220.0f, r.cy() - 22.0f, 196.0f, 44.0f};
                list.rounded_rect(tag, 22.0f, kCoral);
                ui::text(list, ink_.fonts.semibold, "Go Live", tag.cx(), tag.cy() + 8.0f, 22.0f, kOnCoral,
                         gfx::Align::center);
            }
            list.pop_opacity();
            if (i == user_at_)
                focus_outline(list, r, kCardRadius, 1.0f);
        }
        ui::paragraph(list, ink_.fonts.regular,
                      "Only the user on screen can pair: for another, switch to them on the PS5 and open the app "
                      "there. Turn Remote Play on first (PS5 Settings › System › Remote Play). Removing a pairing "
                      "here leaves the PS5's own list of linked devices as it is.",
                      left, card.y + 600.0f, 22.0f, width, 30.0f, kFaint, 3, gfx::Align::left);
        hints = {{ui::Button::cross, "Select"}, {ui::Button::circle, "Close"}};
    }
    else if (pair_ == Pair::menu)
    {
        const std::vector<Option> o = options_for(v, target_);
        for (int i = 0; i < static_cast<int>(o.size()); ++i)
        {
            const Rect b{card.x + 56.0f, card.y + 170.0f + i * 96.0f, card.w - 112.0f, 80.0f};
            list.rounded_rect(b, kCardRadius, kRaisedHigh);
            ui::text(list, ink_.fonts.semibold, o[i].label, b.x + 28.0f, b.cy() + 10.0f, 28.0f,
                     o[i].act == Do::remove ? kDnd : kText);
            if (i == menu_at_)
                focus_outline(list, b, kCardRadius, 1.0f);
        }
        hints = {{ui::Button::cross, "Select"}, {ui::Button::circle, "Back"}};
    }
    else if (pair_ == Pair::wait)
    {
        std::string status = "Pairing with the console…";
        Color tone = kDim;
        if (done)
            status = "Paired.", tone = kOnline;
        else if (!fresh && v.pair_state == "error")
            status = v.pair_error.empty() ? "Pairing failed." : v.pair_error, tone = kDnd;
        ui::paragraph(list, ink_.fonts.regular, status, left, card.y + 180.0f, 28.0f, width, 38.0f, tone, 4,
                      gfx::Align::left);
        ui::paragraph(list, ink_.fonts.regular,
                      "The app asks the PS5 for a pairing code itself; nothing to type.", left, card.y + 340.0f, 24.0f,
                      width, 32.0f, kFaint, 2, gfx::Align::left);
        if (done)
            hints = {{ui::Button::cross, "Done"}};
        else if (!fresh && v.pair_state == "error")
            hints = {{ui::Button::cross, "Try again"}, {ui::Button::square, "Enter a PIN"}, {ui::Button::circle, "Back"}};
        else
            hints = {{ui::Button::circle, "Back"}};
    }
    else
    {
        ui::text(list, ink_.fonts.regular, "On the PS5: Settings  ›  System  ›  Remote Play  ›  Link Device.", left,
                 card.y + 150.0f, 26.0f, kDim);
        ui::text(list, ink_.fonts.regular, "Enter the 8-digit number it shows. Up and down change a digit.", left,
                 card.y + 190.0f, 26.0f, kDim);
        constexpr float kBox = 84.0f, kGap = 20.0f;
        const float x0 = card.cx() - (8 * kBox + 7 * kGap + 24.0f) * 0.5f;
        for (int i = 0; i < 8; ++i)
        {
            const float x = x0 + i * (kBox + kGap) + (i >= 4 ? 24.0f : 0.0f);
            const Rect b{x, card.y + 250.0f, kBox, 108.0f};
            list.rounded_rect(b, 16.0f, kRaisedHigh);
            if (pin_[i] >= 0)
                ui::text(list, ink_.fonts.display, std::string(1, static_cast<char>('0' + pin_[i])), b.cx(),
                         b.y + 76.0f, 56.0f, kText, gfx::Align::center);
            if (i == pin_at_ && !pin_sent_)
                focus_outline(list, b, 16.0f, 1.0f);
        }
        std::string status;
        Color tone = kDim;
        if (pin_sent_)
        {
            if (done)
                status = "Paired.", tone = kOnline;
            else if (!fresh && v.pair_state == "error")
                status = v.pair_error.empty() ? "Pairing failed." : v.pair_error, tone = kDnd;
            else
                status = "Pairing with the console…";
        }
        if (!status.empty())
            ui::paragraph(list, ink_.fonts.regular, status, left, card.y + 420.0f, 26.0f, width, 34.0f, tone, 2,
                          gfx::Align::left);
        hints = {{ui::Button::cross, done ? "Done" : "Pair"}, {ui::Button::circle, "Back"}};
    }
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints.data(), static_cast<int>(hints.size()),
                   card.x + card.w - 48.0f, true, layout);
}

} // namespace screens
