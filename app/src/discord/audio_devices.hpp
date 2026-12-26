// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdio>
#include "discord/model.hpp"
#include "core/i18n.hpp"

namespace discord
{
struct AudioDeviceChoice
{
    int choice = 0, vid = 0, pid = 0;
    std::string name;
};

// The device the core is using now; empty when its name is not known.
inline std::string audio_device_active(const Snapshot &s, bool input)
{
    const std::string &effective = (input ? s.voice.microphone : s.voice.speaker).effective;
    if (effective == "app" || effective == "controller" || effective == "remote_play") return T("TV / Controller");
    if (effective == "bluetooth") return s.bt.name;
    if (effective == "usb_headset")
        for (const auto &d : s.voice.usb_devices)
            if (input ? d.active_in : d.active_out)
            {
                char name[32];
                std::snprintf(name, sizeof name, "USB audio %04x:%04x", d.vid, d.pid);
                return d.name.empty() ? name : d.name;
            }
    return {};
}

inline std::vector<AudioDeviceChoice> audio_devices(const Snapshot &s, bool input)
{
    std::vector<AudioDeviceChoice> out = {{0, 0, 0, T("Automatic")}};
    out.push_back({1, 0, 0, T("TV / Controller")});
    if (!s.bt.name.empty() && (!input || (s.bt.mic != "failed" && s.bt.mic != "console")))
        out.push_back({3, 0, 0, s.bt.name});
    // parked: restore availability here with core cv_usb_audio_enabled() to show USB controller.
    if (false)
        out.push_back({2, 0, 0, T("USB controller")});
    for (const auto &d : s.voice.usb_devices)
        if ((input ? d.record : d.play) && s.prefs.usb_headset != 3 &&
            (!d.ps5 || s.prefs.usb_headset == 1 || s.prefs.usb_headset == 2))
        {
            char name[32];
            std::snprintf(name, sizeof name, "USB audio %04x:%04x", d.vid, d.pid);
            out.push_back({4, d.vid, d.pid, d.name.empty() ? name : d.name});
        }
    const std::string active = audio_device_active(s, input);
    if (!active.empty() && (input ? s.prefs.microphone : s.prefs.speaker) == 0) // only while Automatic is the choice
    {
        // Match the overlay's 40-byte name buffer, without splitting UTF-8 or losing ')'.
        std::size_t bytes = std::min(active.size(), std::size_t{27});
        while (bytes < active.size() && bytes && (static_cast<unsigned char>(active[bytes]) & 0xc0) == 0x80)
            --bytes;
        out[0].name += " (" + active.substr(0, bytes) + ")";
    }
    return out;
}

inline int audio_device_selected(const Snapshot &s, bool input, const std::vector<AudioDeviceChoice> &devices)
{
    int choice = input ? s.prefs.microphone : s.prefs.speaker;
    if (choice == 2) choice = 1; // parked: saved USB controller follows TV / Controller.
    for (std::size_t i = 0; i < devices.size(); ++i)
        if (devices[i].choice == choice && (choice != 4 ||
            (devices[i].vid == (input ? s.prefs.usb_in_vid : s.prefs.usb_out_vid) &&
             devices[i].pid == (input ? s.prefs.usb_in_pid : s.prefs.usb_out_pid))))
            return static_cast<int>(i);
    return 0;
}

// What a closed Input / Output row says: the device in use, not the saved choice, when
// the core had to use another one (overlay not loaded, headset unplugged).
inline std::string audio_device_shown(const Snapshot &s, bool input)
{
    if ((input ? s.voice.microphone : s.voice.speaker).fallback)
        if (std::string active = audio_device_active(s, input); !active.empty())
            return active;
    const auto options = audio_devices(s, input);
    std::string shown = options[audio_device_selected(s, input, options)].name;
    // "Automatic (DAC)" closed shows the device itself; the open list keeps the full label.
    const std::string automatic = std::string(T("Automatic")) + " (";
    if (shown.size() > automatic.size() + 1 && shown.rfind(automatic, 0) == 0 && shown.back() == ')')
        shown = shown.substr(automatic.size(), shown.size() - automatic.size() - 1);
    return shown;
}
} // namespace discord
