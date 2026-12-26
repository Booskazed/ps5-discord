// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "core/i18n.hpp"
#include "discord/model.hpp"

namespace discord
{
inline bool audio_overlay_needed(const Snapshot &s)
{
    if (!s.prefs_loaded) return false;
    auto needed = [&](int choice, const AudioRoute &route) {
        return choice == 1 || choice == 2 ||
               (choice == 0 && route.effective == "app" &&
                s.bt.state != "connecting" && s.bt.state != "scanning");
    };
    return needed(s.prefs.speaker, s.voice.speaker) || needed(s.prefs.microphone, s.voice.microphone);
}

// Raw problems are stable identities for Shell's per-row settle timers.
inline std::string audio_overlay_problem(const Snapshot &s)
{
    if (!audio_overlay_needed(s)) return {};
    // "off" is the user's own choice and no problem.
    if (s.overlay_state == "stopped")
        return TN("Call audio in games needs the overlay. Load it in Settings > Overlay and menus.");
    if ((s.overlay_state == "running" || s.overlay_state == "outdated") && !s.overlay_relay)
        return TN("Call audio in games is unavailable. Reload the overlay in Settings.");
    return {};
}

inline bool audio_headset_needed(const Snapshot &s)
{
    return s.prefs_loaded &&
           (s.prefs.speaker == 3 || s.prefs.speaker == 4 ||
            s.prefs.microphone == 3 || s.prefs.microphone == 4);
}

inline std::string audio_headset_problem(const Snapshot &s)
{
    if (!audio_headset_needed(s)) return {};
    // Output first, then input: mixed missing devices always pick the same first problem.
    for (bool input : {false, true})
    {
        const int choice = input ? s.prefs.microphone : s.prefs.speaker;
        const auto &route = input ? s.voice.microphone : s.voice.speaker;
        if (!route.fallback) continue;
        if (choice == 4)
        {
            const int vid = input ? s.prefs.usb_in_vid : s.prefs.usb_out_vid;
            const int pid = input ? s.prefs.usb_in_pid : s.prefs.usb_out_pid;
            bool present = false;
            for (const auto &device : s.voice.usb_devices) // 0:0: the core picks one that fits
                present |= (!vid && !pid && (input ? device.record : device.play)) || (device.vid == vid && device.pid == pid);
            if (!present)
                return TN("Your USB audio device is not connected. Reconnect it or choose another device.");
            continue; // A plugged device can still be held by PS5 outside calls.
        }
        if (choice != 3 || s.bt.state == "connecting" || s.bt.state == "scanning") continue;
        if (!s.bt.name.empty())
        {
            if (input) return TN("Your headset's microphone is unavailable. Choose another input.");
            continue;
        }
        return TN("Your Bluetooth headset is not connected. Connect it or choose another device.");
    }
    return {};
}

inline std::vector<HealthCheck> audio_health(const Snapshot &s, bool overlay_settled, bool headset_settled)
{
    std::vector<HealthCheck> rows;
    if (s.audio_output_startup != AudioOutputStartup::unknown)
    {
        const bool failed = s.audio_output_startup == AudioOutputStartup::failed;
        rows.push_back({"sound", failed ? HealthStatus::warn : HealthStatus::ok,
                        failed ? TN("Sound in Dcord is unavailable. Restart Dcord.") : "", failed ? "restart" : ""});
    }
    if (audio_overlay_needed(s))
    {
        const auto problem = audio_overlay_problem(s);
        if (!problem.empty())
        {
            if (overlay_settled)
                rows.push_back({"overlay", HealthStatus::warn, problem, ""});
        }
        else if ((s.overlay_state == "running" || s.overlay_state == "outdated") && s.overlay_relay)
            rows.push_back({"overlay", HealthStatus::ok, "", ""});
    }
    if (audio_headset_needed(s))
    {
        const auto problem = audio_headset_problem(s);
        if (!problem.empty())
        {
            if (headset_settled) rows.push_back({"headset", HealthStatus::warn, problem, ""});
        }
        else
        {
            const bool pending = ((s.prefs.speaker == 3 || s.prefs.speaker == 4) && s.voice.speaker.fallback) ||
                                 ((s.prefs.microphone == 3 || s.prefs.microphone == 4) && s.voice.microphone.fallback);
            if (!pending) rows.push_back({"headset", HealthStatus::ok, "", ""});
        }
    }
    return rows;
}
} // namespace discord
