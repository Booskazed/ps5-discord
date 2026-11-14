// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the shipped row/picker builders without a renderer or PS5 SDK.
#include "../app/src/screens/settings.cpp"
#include <cassert>
#include <cstdio>

int main()
{
    discord::Snapshot s;
    hui::Settings app;
    s.prefs.speaker = 3;
    s.prefs.microphone = 1;
    s.voice.speaker = {3, "bluetooth", false};
    s.voice.microphone = {1, "app", false};
    auto rows = screens::rows_for(1, s, app, "test");
    assert(rows[0].title == "Speaker" && rows[0].value == "Bluetooth headset");
    assert(rows[0].desc == "Using Bluetooth headset");
    assert(rows[1].title == "Microphone" && rows[1].value == "Console");
    assert(rows[1].desc == "Using Console");
    assert(rows[0].count == 5 && rows[1].count == 5 && rows[2].count == 4);
    s.voice.speaker = {3, "app", true};
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[0].desc == "Bluetooth headset not connected, using Console");
    for (int mode = 0; mode < 4; mode++) {
        s.prefs.set("usb_headset", mode);
        rows = screens::rows_for(1, s, app, "test");
        assert(rows[2].level == mode && rows[2].value == screens::kUsbModes[mode]);
        assert(rows.size() == (mode == 2 ? 10u : 9u));
        assert(rows.back().title == "Controller audio");
        if (mode == 2) assert(rows[3].title == "USB device" && rows[3].value == "None");
    }
    s.prefs.set("usb_headset", 2);
    s.prefs.set("usb_headset_vid", 0x1234);
    s.prefs.set("usb_headset_pid", 0x5678);
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[3].value == "USB audio 1234:5678" && rows[3].desc == "Not connected");
    auto choices = screens::usb_choices(s);
    assert(choices.size() == 1 && choices[0].vid == 0x1234 && choices[0].pid == 0x5678);
    s.voice.usb_devices.push_back({0x1234, 0x5678, "Desk headset", true, true, true, false,
                                 "PS5 is using it; taken during calls"});
    choices = screens::usb_choices(s);
    assert(choices.size() == 1); // Connected saved device appears once, even when PS5-owned.
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[3].value == "Desk headset" && rows[3].desc == "PS5 is using it; taken during calls");
    s.voice.usb_devices[0].reason = "Replug to use again";
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[3].desc == "Replug to use again");
    s.voice.usb_devices[0].ps5 = false;
    s.voice.usb_devices[0].active = true;
    s.voice.usb_devices[0].reason.clear();
    rows = screens::rows_for(1, s, app, "test");
    assert(rows[3].desc == "In use");
    s.prefs.set("speaker", 4);
    s.prefs.set("microphone", 3);
    assert(s.prefs.speaker == 4 && s.prefs.microphone == 3);
    assert(screens::audio_route_description({2, "remote_play", false}) == "Using USB controller");
    puts("Audio settings: route choices/fallbacks, four USB modes, Manual saved/disconnected/PS5-owned devices passed");
}
