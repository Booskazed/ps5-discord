// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise call popup navigation and the preference requests it emits.
#include "../app/src/screens/voice.cpp"
#include <cassert>
#include <cstdio>

int main()
{
    hui::ui::Fonts fonts;
    hui::app::ArtSet art;
    screens::Ink ink{fonts, art};
    screens::VoiceRoom room(ink);
    discord::Snapshot s;
    s.voice.state = discord::VoiceState::connected;
    s.voice.controller_available = true;
    s.voice.usb_devices = {{1, 2, "USB mic", false, true, false, false, ""},
                           {3, 4, "USB DAC", true, false, false, false, ""}};
    hui::ui::Feedback feedback;
    std::vector<discord::Request> requests;
    auto press = [&](hui::Action action) {
        hui::InputFrame input;
        input.pressed = hui::action_bit(action);
        return room.update(s, input, 0.0f, feedback, requests);
    };
    auto move = [&](hui::Direction direction) {
        hui::InputFrame input;
        input.nav = direction;
        assert(room.update(s, input, 0.0f, feedback, requests));
    };
    room.open("call");
    move(hui::Direction::right); move(hui::Direction::right);
    assert(press(hui::Action::confirm)); // Audio panel, then Input device.
    assert(press(hui::Action::confirm));
    move(hui::Direction::down); move(hui::Direction::down);
    assert(press(hui::Action::confirm));
    assert(requests.size() == 3);
    assert(requests[0].kind == discord::Request::Kind::set_pref && requests[0].content == "usb_in_vid" && requests[0].value == 1);
    assert(requests[1].content == "usb_in_pid" && requests[1].value == 2);
    assert(requests[2].content == "microphone" && requests[2].value == 4);
    for (const auto& request : requests) s.prefs.set(request.content, request.value);
    requests.clear();
    move(hui::Direction::down); // Output device: Default, TV, controller, DAC.
    assert(press(hui::Action::confirm));
    move(hui::Direction::down); move(hui::Direction::down); move(hui::Direction::down);
    assert(press(hui::Action::confirm));
    assert(requests.size() == 3 && requests[0].content == "usb_out_vid" && requests[0].value == 3);
    assert(requests[1].content == "usb_out_pid" && requests[1].value == 4);
    assert(requests[2].content == "speaker" && requests[2].value == 4);
    for (const auto& request : requests) s.prefs.set(request.content, request.value);
    assert(s.prefs.usb_in_vid == 1 && s.prefs.usb_in_pid == 2);
    requests.clear();
    assert(press(hui::Action::confirm)); // Reopen Output; device disappears while focused.
    move(hui::Direction::down); move(hui::Direction::down); move(hui::Direction::down);
    s.voice.controller_available = false;
    s.voice.usb_devices.clear();
    assert(press(hui::Action::confirm)); // Clamped to TV, no stale USB identity.
    assert(requests.size() == 1 && requests[0].content == "speaker" && requests[0].value == 1);
    assert(press(hui::Action::back)); // Close panel, keep call screen.
    assert(!press(hui::Action::back)); // Leave screen; call continues.
    room.open("call"); // Reopening resets popup and control focus.
    requests.clear();
    assert(press(hui::Action::confirm));
    assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::voice_set);
    puts("Call audio: panel/list back, input/output requests, USB ordering, hot unplug and reopen passed");
}
