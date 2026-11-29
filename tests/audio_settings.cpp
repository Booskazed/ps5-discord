#include <cstring>
// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the shipped row/picker builders without a renderer or PS5 SDK.
#include "../app/src/screens/settings.cpp"
#include "../app/src/discord/audio_devices.hpp"
#include <cassert>
#include <cstdio>

int main()
{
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
                assert(row.title == "Open with" && row.level == mode);
                assert(row.value == (mode ? "Custom buttons" : "Hold Options"));
                if (mode) assert(row.desc == "Set the buttons in the overlay: open it, then Settings, Set custom buttons.");
            }
            if (row.key && !std::strcmp(row.key, "overlay_hold")) {
                found_hold = true;assert(row.title == "Hold time");
            }
        }
        assert(found_open && found_hold);
    }
    s.prefs.golive_method = 1;
    for (const auto &row : screens::rows_for(2, s, app, "test"))
        assert((!row.key || std::strcmp(row.key, "golive_method")) && row.title != "Pairing");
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
    auto rows = screens::rows_for(1, s, app, "test");
    assert(rows[0].title == "USB headset");
    for (const auto &row : rows) assert(row.title != "Speaker" && row.title != "Microphone");
    for (int mode = 0; mode < 4; mode++) {
        s.prefs.set("usb_headset", mode);
        rows = screens::rows_for(1, s, app, "test");
        assert(rows[0].level == mode && rows[0].value == screens::kUsbModes[mode]);
        assert(rows.size() == (mode == 2 ? 8u : 7u));
        assert(rows.back().title == "Mute TV with a headset");
        for (const auto &row : rows) assert(!row.key || std::strcmp(row.key, "controller_audio"));
        if (mode == 2) assert(rows[1].title == "USB device" && rows[1].value == "None");
    }
    s.prefs.set("usb_headset", 2);
    s.prefs.set("usb_headset_vid", 0x1234);
    s.prefs.set("usb_headset_pid", 0x5678);
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[1].value == "USB audio 1234:5678" && rows[1].desc == "Not connected");
    auto choices = screens::usb_choices(s);
    assert(choices.size() == 1 && choices[0].vid == 0x1234 && choices[0].pid == 0x5678);
    s.voice.usb_devices.push_back({0x1234, 0x5678, "Desk headset", true, true, true, false,
                                 "PS5 is using it; taken during calls"});
    choices = screens::usb_choices(s);
    assert(choices.size() == 1); // Connected saved device appears once, even when PS5-owned.
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[1].value == "Desk headset" && rows[1].desc == "PS5 is using it; taken during calls");
    s.voice.usb_devices[0].reason = "Replug to use again";
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[1].desc == "Replug to use again");
    s.voice.usb_devices[0].ps5 = false;
    s.voice.usb_devices[0].active = true;
    s.voice.usb_devices[0].reason.clear();
    rows = screens::rows_for(1, s, app, "test");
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
    puts("Audio settings: route choices/fallbacks, dynamic call devices, USB direction fallback, four USB modes, Manual saved/disconnected/PS5-owned devices passed");
}
