// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise call popup navigation and the preference requests it emits.
#include "../app/src/screens/voice.cpp"
#include <cstring>
#include <cassert>
#include <cstdio>

static int save_errors, refused;
namespace hui::ui
{
const Theme &default_theme()
{
    static const Theme theme{};
    return theme;
}
void ToastStack::update(float, Feedback &) {}
void ToastStack::clear(bool) {}
int ToastStack::push(StatusKind kind, std::string title, std::string, float)
{
    if (title == "This person's camera is off.")
        return ++refused;
    assert(kind == StatusKind::danger && title == "Couldn't save audio settings");
    return ++save_errors;
}
}

namespace discord
{
const User *find_user(const Snapshot &, const std::string &) { return nullptr; } // Someone
}

namespace screens
{
namespace style
{
hui::ui::Theme widget_theme() { return hui::ui::default_theme(); }
} // namespace style
struct WatchStageTestAccess
{
    static const std::string &at(const WatchStage &s) { return s.at_; }
    static std::size_t page(const WatchStage &s) { return s.page_; }
};
struct VoiceRoomTestAccess
{
    using Row = VoiceRoom::PersonRow;
    static void watch(VoiceRoom &room, const discord::Snapshot &s, const std::string &user, bool camera, std::vector<discord::Request> &out) { room.stage_.watch(s, user, camera, out); }
    static const auto &person(const VoiceRoom &room) { return room.person_; }
    static const WatchStage &stage(const VoiceRoom &room) { return room.stage_; }
    static int control(const VoiceRoom &room) { return room.focus_; }
    static auto audio(const VoiceRoom &room, const discord::Snapshot &s) { return room.playback(s, room.person_.id); }
    static bool pairing(const VoiceRoom &room) { return room.need_pair_; }
    static bool replug(const VoiceRoom &room) { return room.need_replug_; }
    static bool waiting(const VoiceRoom &room) { return room.relay_wait_; }
    static bool pending(const VoiceRoom &room) { return room.relay_pending_; }
    static bool prompt(const VoiceRoom &room) { return room.relay_prompt_; }
    static bool uncertain(const VoiceRoom &room) { return room.relay_uncertain_ && room.relay_notice_ > 0.0f; }
    static bool notice(const VoiceRoom &room) { return room.relay_notice_ > 0.0f; }
    static bool reset(const VoiceRoom &room)
    {
        return !room.relay_prompt_ && !room.relay_input_ && !room.relay_wait_ && !room.relay_pending_ &&
               !room.relay_uncertain_ && !room.relay_error_ && !room.relay_seen_ && !room.relay_reply_ &&
               room.relay_notice_ == 0.0f && room.relay_wait_left_ == 0.0f;
    }
};
}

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
    using Relay = screens::VoiceRoomTestAccess;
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
    move(hui::Direction::down); // Output device: Automatic, TV, DAC (USB controller parked).
    assert(press(hui::Action::confirm));
    move(hui::Direction::down); move(hui::Direction::down);
    assert(press(hui::Action::confirm));
    assert(requests.size() == 3 && requests[0].content == "usb_out_vid" && requests[0].value == 3);
    assert(requests[1].content == "usb_out_pid" && requests[1].value == 4);
    assert(requests[2].content == "speaker" && requests[2].value == 4);
    for (const auto& request : requests) s.prefs.set(request.content, request.value);
    assert(s.prefs.usb_in_vid == 1 && s.prefs.usb_in_pid == 2);
    requests.clear();
    assert(press(hui::Action::confirm)); // Reopen Output; device disappears while focused.
    s.voice.controller_available = false;
    s.voice.usb_devices.clear();
    s.prefs.overlay = true;
    assert(press(hui::Action::confirm)); // Removed DAC cannot save a stale USB identity.
    assert(requests.empty());
    move(hui::Direction::up); // Repair focus to TV after removal.
    assert(press(hui::Action::confirm));
    assert(requests.size() == 1 && requests[0].content == "speaker" && requests[0].value == 1);
    assert(press(hui::Action::back)); // Close panel, keep call screen.
    assert(!press(hui::Action::back)); // Leave screen; call continues.
    room.open("call"); // Reopening resets popup and control focus.
    requests.clear();
    assert(press(hui::Action::confirm));
    assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::voice_set);
    for (bool user_mute : {false, true}) {
        for (bool system_mute : {false, true}) {
            s.voice.muted = user_mute;
            s.voice.system_mute = system_mute;
            for (auto action : {hui::Action::confirm, hui::Action::west}) {
                requests.clear();
                assert(press(action));
                assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::voice_set);
                assert(requests[0].mute == !(user_mute || system_mute) && requests[0].content == "mute");
            }
            requests.clear();
            assert(press(hui::Action::north) && requests.size() == 1);
            assert(requests[0].content == "deaf" && requests[0].deaf);
        }
    }
    s.voice.muted = s.voice.system_mute = false;
    for (bool input_device : {false, true}) {
        auto open_list = [&] {
            room.open("call");
            move(hui::Direction::right); move(hui::Direction::right);
            press(hui::Action::confirm);
            if (!input_device) move(hui::Direction::down);
            press(hui::Action::confirm);
        };
        s.prefs.overlay = false;
        s.prefs.speaker = s.prefs.microphone = 0;
        requests.clear();
        open_list();
        press(hui::Action::confirm); // Automatic saves without a dialog.
        assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::set_pref);
        assert(requests[0].value == 0);
        requests.clear();
        open_list(); move(hui::Direction::down);
        press(hui::Action::confirm); // TV opens the dialog; no preference request.
        assert(requests.empty());
        press(hui::Action::back); // Ignore.
        assert(requests.empty() && s.prefs.speaker == 0 && s.prefs.microphone == 0);
        assert(press(hui::Action::back)); // Audio panel remains open.
        assert(!press(hui::Action::back));
        open_list(); move(hui::Direction::down);
        press(hui::Action::confirm); press(hui::Action::confirm);
        assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::relay_pick);
        assert(requests[0].content == (input_device ? "input" : "output"));
        assert(s.prefs.speaker == 0 && s.prefs.microphone == 0);
        requests.clear();
        // Newer results for the other direction cannot admit this request.
        hui::InputFrame timeout_input;
        s.overlay_pick = {s.overlay_pick.seq + 1, input_device ? "output" : "input", "pending"};
        room.update(s, timeout_input, 0.0f, feedback, requests);
        assert(Relay::waiting(room) && !Relay::pending(room));
        s.overlay_pick.result = "failed";
        room.update(s, timeout_input, 0.0f, feedback, requests);
        assert(Relay::waiting(room) && !Relay::notice(room));
        // Missing admission releases the local wait and reports uncertainty.
        room.update(s, timeout_input, 30.0f, feedback, requests);
        assert(!Relay::waiting(room) && Relay::uncertain(room));
        room.open("call");
        assert(Relay::reset(room));
        open_list(); move(hui::Direction::down);
        press(hui::Action::confirm); press(hui::Action::confirm);
        assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::relay_pick);
        requests.clear();
        s.overlay_pick = {s.overlay_pick.seq + 1, input_device ? "input" : "output", "pending"};
        // Admission at the watchdog boundary wins; core owns the remaining wait.
        room.update(s, timeout_input, 30.0f, feedback, requests);
        assert(!Relay::waiting(room) && Relay::pending(room) && !Relay::uncertain(room));
        room.update(s, timeout_input, 31.0f, feedback, requests);
        assert(Relay::pending(room) && !Relay::notice(room));
        {
            // Back in the call while the core still loads: a fresh screen has no local
            // pick, but the core's pending pick keeps the source locked.
            screens::VoiceRoom again(ink);
            auto act = [&](hui::Action action, hui::Direction nav) {
                hui::InputFrame in;
                if (nav != hui::Direction::none) in.nav = nav;
                else in.pressed = hui::action_bit(action);
                again.update(s, in, 0.0f, feedback, requests);
            };
            const auto none = hui::Direction::none;
            again.open("call");
            act({}, hui::Direction::right); act({}, hui::Direction::right);
            act(hui::Action::confirm, none);
            if (!input_device) act({}, hui::Direction::down);
            act(hui::Action::confirm, none);
            act({}, hui::Direction::down);
            act(hui::Action::confirm, none); act(hui::Action::confirm, none);
            assert(requests.empty() && !Relay::prompt(again));
        }
        s.prefs.overlay = true;
        press(hui::Action::confirm); // Reopen the list without reopening the room.
        move(hui::Direction::down); press(hui::Action::confirm);
        assert(requests.empty()); // No source edits while core holds the pick.
        s.overlay_pick.result = "failed";
        hui::InputFrame idle;
        room.update(s, idle, 0.1f, feedback, requests);
        assert(!Relay::pending(room) && Relay::notice(room) && !Relay::uncertain(room));
        assert(s.prefs.speaker == 0 && s.prefs.microphone == 0);
        press(hui::Action::confirm);
        assert(requests.size() == 1 && requests[0].kind == discord::Request::Kind::set_pref);
        assert(requests[0].content == (input_device ? "microphone" : "speaker") && requests[0].value == 1);

        for (int reset = 0; reset < 5; ++reset) {
            s.prefs.overlay = false;
            s.prefs.speaker = s.prefs.microphone = 0;
            s.overlay_pick = {100, "output", "failed"};
            requests.clear();
            open_list(); move(hui::Direction::down);
            press(hui::Action::confirm); press(hui::Action::confirm);
            assert(Relay::waiting(room));
            // A restarted core can admit with a lower sequence.
            s.overlay_pick = {1, input_device ? "input" : "output", "pending"};
            room.update(s, idle, 0.0f, feedback, requests);
            assert(Relay::pending(room) && !Relay::waiting(room));
            if (reset == 0) s.overlay_pick = {};
            if (reset == 1) s.overlay_pick.seq = 2;
            if (reset == 2) s.overlay_pick.result.clear();
            if (reset == 3) s.voice.state = discord::VoiceState::idle;
            if (reset == 4) {
                room.open("call");
                assert(Relay::reset(room));
            }
            room.update(s, idle, 0.0f, feedback, requests);
            // A newer pick, or a reopened screen, follows what the core still holds.
            const bool follows = reset == 1 || reset == 4;
            assert(Relay::pending(room) == follows && !Relay::waiting(room) && !Relay::notice(room));
            if (follows) {
                s.overlay_pick.result = "failed";
                room.update(s, idle, 0.0f, feedback, requests);
                assert(!Relay::pending(room) && Relay::notice(room) && !Relay::uncertain(room));
            }
            s.voice.state = discord::VoiceState::connected;
        }
        // The core still holds a pick for the other direction: an open question keeps its
        // own direction, and the unconfirmed message stays up before that pick is followed.
        s.prefs.overlay = false;
        s.overlay_pick = {};
        requests.clear();
        open_list(); move(hui::Direction::down); press(hui::Action::confirm);
        assert(Relay::prompt(room));
        s.overlay_pick = {7, input_device ? "output" : "input", "pending"};
        room.update(s, idle, 0.0f, feedback, requests);
        assert(Relay::prompt(room) && !Relay::pending(room));
        press(hui::Action::confirm);
        assert(requests.size() == 1 && requests[0].content == (input_device ? "input" : "output"));
        room.update(s, idle, 30.0f, feedback, requests);
        assert(Relay::uncertain(room) && Relay::notice(room) && !Relay::pending(room));
        room.update(s, idle, 5.0f, feedback, requests);
        assert(Relay::pending(room) && !Relay::uncertain(room) && !Relay::notice(room));
        requests.clear();
        s.overlay_pick = {}; // the core finished with the last pick
        room.open("call");
        assert(!Relay::pending(room) && !Relay::waiting(room) && !Relay::uncertain(room));
    }

    // Setup is offered before starting, including encoder fallback to an unready backend.
    {
        auto share = [&] {
            room.open("call");
            move(hui::Direction::right); move(hui::Direction::right); move(hui::Direction::right);
            requests.clear();
        };
        for (int method : {0, 1})
        {
            s.prefs.golive_method = method;
            s.voice.encoder = method == 0 ? "failed" : "ok";
            s.voice.encoder_failed = method == 0;
            s.voice.backend = "wireless";
            s.voice.broadcast = "off";
            s.voice.paired = true; // legacy pairing does not make the dummy backend ready
            share();
            press(hui::Action::confirm);
            assert(Relay::pairing(room) && requests.empty());
            if (method == 0)
            {
                s.voice.encoder = "testing";
                room.update(s, {}, 0.0f, feedback, requests);
                assert(Relay::pairing(room) && requests.empty());
                share(); press(hui::Action::confirm); // opening mid-retest keeps setup
                assert(Relay::pairing(room) && requests.empty());
            }
            press(hui::Action::back);
            assert(!Relay::pairing(room) && requests.empty() && !room.take_setup());
            press(hui::Action::confirm);
            press(hui::Action::confirm);
            assert(!Relay::pairing(room) && requests.empty() && room.take_setup());
            assert(!room.take_setup());
            press(hui::Action::confirm);
            press(hui::Action::north);
            assert(!Relay::pairing(room) && requests.size() == 1);
            assert(requests[0].kind == discord::Request::Kind::voice_broadcast && requests[0].on);

            for (const char *why : {"ready", "ends", "starting", "live"})
            {
                share();
                press(hui::Action::confirm);
                assert(Relay::pairing(room));
                if (!strcmp(why, "ends")) s.voice.state = discord::VoiceState::idle;
                else if (!strcmp(why, "ready"))
                {
                    s.voice.rp_dummy = {true, true, true, true, false, "00000200"};
                    s.voice.rp_dummy.remote_play = "on";
                    s.voice.rp_use = "00000200";
                }
                else s.voice.broadcast = why; // started from the overlay
                hui::InputFrame idle;
                room.update(s, idle, 0.0f, feedback, requests);
                assert(!Relay::pairing(room) && requests.empty());
                s.voice.state = discord::VoiceState::connected;
                s.voice.broadcast = "off";
                s.voice.rp_dummy = {};
                s.voice.rp_use.clear();
            }
            for (const char *state : {"starting", "live"})
            {
                s.voice.broadcast = state;
                share(); press(hui::Action::confirm);
                assert(!Relay::pairing(room) && requests.size() == 1 && !requests[0].on);
            }
            s.voice.broadcast = "off";
        }
        s.prefs.golive_method = 0;
        for (const char *encoder : {"", "testing", "ok"})
        {
            s.voice.encoder = encoder;
            s.voice.encoder_failed = false;
            share(); press(hui::Action::confirm);
            assert(!Relay::pairing(room) && requests.size() == 1 && requests[0].on);
        }
        // A ready dummy avoids both cards; the old non-dummy replug question still works.
        s.prefs.golive_method = 1;
        s.voice.backend = "remote_play";
        s.voice.rp_dummy = {true, true, true, true, false, "00000200"};
        s.voice.rp_dummy.remote_play = "on";
        s.voice.rp_use = "00000200";
        s.voice.replug = "replug";
        share(); press(hui::Action::confirm);
        assert(!Relay::pairing(room) && !Relay::replug(room) && requests.size() == 1 && requests[0].on);
        s.prefs.golive_method = 0; // with Remote Play chosen, an unpaired dummy asks for setup first
        s.voice.rp_dummy = {};
        s.voice.rp_use.clear();
        for (const char *replug : {"replug", "unknown"})
        {
            s.voice.replug = replug;
            share(); press(hui::Action::confirm);
            assert(Relay::replug(room) && !Relay::pairing(room) && requests.empty());
            press(hui::Action::back);
            assert(!Relay::replug(room) && requests.empty());
            press(hui::Action::confirm); press(hui::Action::confirm);
            assert(!Relay::replug(room) && requests.size() == 1 && requests[0].on);
        }
        s.prefs.golive_method = 0;
        s.voice.encoder.clear();
        s.voice.backend.clear();
        s.voice.replug.clear();
        requests.clear();
    }

    // R10-7: audio picker tracks focus by stable device identity across hotplug;
    // when the focused device disappears, Confirm does nothing until navigation.
    {
        s.prefs.overlay = true;
        s.prefs.speaker = s.prefs.microphone = 0;
        s.overlay_pick = {};
        s.bt.name.clear();
        s.voice.usb_devices = {{1, 2, "USB DAC A", true, false, false, false, ""},
                               {3, 4, "USB DAC B", true, false, false, false, ""}};
        room.open("call");
        move(hui::Direction::right); move(hui::Direction::right);
        assert(press(hui::Action::confirm)); // Audio panel
        move(hui::Direction::down);          // Output device row
        assert(press(hui::Action::confirm)); // Output list: [Automatic, TV, DAC A, DAC B]
        move(hui::Direction::down);          // TV
        move(hui::Direction::down);          // DAC A
        move(hui::Direction::down);          // DAC B (index 3)

        // Hotplug removes DAC A above focused DAC B: focus follows DAC B to index 2.
        s.voice.usb_devices.erase(s.voice.usb_devices.begin());
        requests.clear();
        assert(press(hui::Action::confirm));
        assert(requests.size() == 3);
        assert(requests[0].content == "usb_out_vid" && requests[0].value == 3);
        assert(requests[1].content == "usb_out_pid" && requests[1].value == 4);
        assert(requests[2].content == "speaker" && requests[2].value == 4);

        // Hotplug inserts Bluetooth headset above focused USB device: focus stays on USB device.
        s.prefs.speaker = 0;
        s.voice.usb_devices = {{3, 4, "USB DAC B", true, false, false, false, ""}};
        assert(press(hui::Action::confirm)); // Reopen Output list: [Automatic, TV, DAC B]
        move(hui::Direction::down);          // TV
        move(hui::Direction::down);          // DAC B (index 2)
        s.bt.name = "AirPods";               // List becomes [Automatic, TV, AirPods, DAC B]
        requests.clear();
        assert(press(hui::Action::confirm));
        assert(requests.size() == 3);
        assert(requests[0].content == "usb_out_vid" && requests[0].value == 3);
        assert(requests[1].content == "usb_out_pid" && requests[1].value == 4);
        assert(requests[2].content == "speaker" && requests[2].value == 4);

        // Focused USB device disappears: Confirm must do nothing on every frame until user navigates.
        s.prefs.speaker = 0;
        s.bt.name.clear();
        s.voice.usb_devices = {{3, 4, "USB DAC B", true, false, false, false, ""}};
        assert(press(hui::Action::confirm)); // Reopen Output list: [Automatic, TV, DAC B]
        move(hui::Direction::down);          // TV
        move(hui::Direction::down);          // DAC B
        s.voice.usb_devices.clear();         // DAC B disappears; list is now [Automatic, TV]
        requests.clear();
        assert(press(hui::Action::confirm)); // First Confirm: ignored, list stays open
        assert(requests.empty());
        assert(press(hui::Action::confirm)); // Second Confirm without navigation: still ignored
        assert(requests.empty());
        move(hui::Direction::up);            // Navigate onto TV (previous live item)
        assert(press(hui::Action::confirm)); // Now Confirm selects TV
        assert(requests.size() == 1 && requests[0].content == "speaker" && requests[0].value == 1);

        // Focused Bluetooth device disappears: Confirm ignored until navigation.
        s.prefs.speaker = 0;
        s.bt.name = "AirPods";
        assert(press(hui::Action::confirm)); // Reopen Output list: [Automatic, TV, AirPods]
        move(hui::Direction::down);          // TV
        move(hui::Direction::down);          // AirPods
        s.bt.name.clear();                   // AirPods disconnects
        requests.clear();
        assert(press(hui::Action::confirm));
        assert(requests.empty());
        assert(press(hui::Action::confirm));
        assert(requests.empty());
        move(hui::Direction::down);          // Navigate wraps to Automatic
        assert(press(hui::Action::confirm));
        assert(requests.size() == 1 && requests[0].content == "speaker" && requests[0].value == 0);
    }
    {
        using hui::Action;
        using hui::Direction;
        s = {};
        s.me.id = "1";
        s.voice.state = discord::VoiceState::connected;
        s.voice.channel_id = "call";
        s.calls = {{"call", "99", {"99"}}};
        auto &seats = s.seats["call"];
        seats = {{"1"}};
        room.open("call");
        requests.clear();
        using Look = screens::WatchStageTestAccess;
        const auto &stage = Relay::stage(room);
        const auto &person = Relay::person(room);
        move(Direction::up); // only self and a ringing invitee
        assert(!stage.active() && Relay::control(room) == 0);
        for (int i = 2; i <= 19; ++i) seats.push_back({std::to_string(i)});
        move(Direction::right);
        move(Direction::up);
        assert(stage.active() && Look::at(stage) == "8"); // bottom row of the page, nearest Deafen
        move(Direction::down);
        assert(!stage.active() && Relay::control(room) == 1 && requests.empty());
        move(Direction::up);
        assert(Look::at(stage) == "8");
        assert(press(Action::page_next) && Look::page(stage) == 1 && Look::at(stage) == "17");
        assert(press(Action::page_next) && Look::page(stage) == 2 && Look::at(stage) == "19"); // beside who still rings
        assert(press(Action::west) && requests.back().kind == discord::Request::Kind::voice_set);
        requests.clear();
        s.people["19"] = {80, false};
        assert(press(Action::confirm) && person.at == 0);
        assert(press(Action::west) && press(Action::north) && press(Action::confirm) && requests.empty());
        move(Direction::left);
        assert(requests.back().kind == discord::Request::Kind::voice_person);
        assert(requests.back().user_id == "19" && requests.back().value == 70);
        ++s.voice_seq; // an earlier GET still has 80
        std::swap(seats.front(), seats.back());
        move(Direction::left);
        assert(Look::page(stage) == 0 && Look::at(stage) == "19" && requests.back().user_id == "19" && requests.back().value == 60);
        s.person_reply = requests.front().person_seq;
        s.people["19"].volume = 70;
        move(Direction::down);
        move(Direction::right);
        assert(requests.size() == 2 && Relay::audio(room, s).volume == 60);
        assert(press(Action::confirm) && requests.back().mute && requests.back().value == 60);
        move(Direction::up);
        for (int i = 0; i < 7; ++i) move(Direction::left);
        assert(requests.size() == 9 && requests.back().value == 0 && requests.back().mute);
        move(Direction::down);
        assert(press(Action::confirm) && !requests.back().mute && requests.back().value == 0);
        s.person_failed = s.person_reply = requests.back().person_seq;
        s.person_failed_id = "19";
        assert(press(Action::back) && stage.active() && person.at == -1);
        assert(save_errors == 1 && Relay::audio(room, s).volume == 70 && !Relay::audio(room, s).muted);
        assert(press(Action::back) && !stage.active() && Relay::control(room) == 1);
        move(Direction::up);
        assert(press(Action::confirm) && person.id == "19");
        requests.clear();
        s.people["19"] = {190, true};
        move(Direction::right);
        move(Direction::right);
        assert(requests.size() == 1 && requests.back().value == 200 && requests.back().mute);
        s.person_failed = s.person_reply = requests.back().person_seq;
        requests.clear();
        seats.erase(seats.begin());
        move(Direction::right); // input for 19 cannot edit its replacement
        assert(stage.active() && Look::at(stage) == "2" && person.at == -1 && requests.empty() && save_errors == 1);
        s.calls.clear();
        seats = {{"2"}, {"1"}, {"3"}};
        move(Direction::right);
        assert(Look::at(stage) == "3"); // skip self
        move(Direction::down);
        assert(!stage.active());
        move(Direction::up);
        assert(Look::at(stage) == "3"); // the tile that had the focus
        move(Direction::up);
        assert(Look::at(stage) == "2");
        assert(press(Action::confirm));
        seats = {{"1"}};
        assert(press(Action::confirm) && !stage.active() && person.at == -1 && requests.empty());
        seats.push_back({"2"});
        move(Direction::up);
        assert(press(Action::confirm) && person.at == 0);
        s.voice.channel_id = "other";
        s.seats["other"] = {{"2"}};
        move(Direction::right);
        assert(!stage.active() && person.at == -1 && requests.empty());
        move(Direction::up);
        assert(press(Action::confirm) && person.at == 0);
        s.voice = {};
        move(Direction::left);
        assert(!stage.active() && person.at == -1 && requests.empty());
    }
    // A person's stream and camera: rows of their panel (what the pictures do then is watch_stage's test).
    {
        using hui::Action; using hui::Direction;
        using Kind = discord::Request::Kind;
        using Row = Relay::Row;
        const auto &face = Relay::person(room);
        s = {};
        s.me.id = "1";
        s.voice.state = discord::VoiceState::connected;
        s.voice.channel_id = "call";
        auto &seats = s.seats["call"];
        seats = {{"1"}, {"2"}, {"3"}};
        seats[2].streaming = seats[2].camera = true;
        const auto person = [&] {
            requests.clear();
            room.open("call");
            move(Direction::up);
            assert(screens::WatchStageTestAccess::at(Relay::stage(room)) == "3" && press(Action::menu)); // Options: their panel
        };
        person();
        assert(face.row == Row::volume && face.at == 0); // this core shows nothing: volume and mute only
        s.watch_limit = 1, s.watch_each[0] = 1, s.watch_each[1] = 2;
        person();
        assert(face.row == Row::watch);
        move(Direction::down);
        assert(face.row == Row::volume); // streams, but no cameras
        s.voice.cameras = true, s.watch_limit = 3;
        person();
        move(Direction::down);
        assert(face.row == Row::camera && press(Action::confirm) && requests.size() == 1 && requests[0].kind == Kind::watch_open &&
               requests[0].content == "camera" && requests[0].user_id == "3" && face.at == -1);
        person();
        assert(press(Action::confirm) && requests.size() == 1 && requests[0].content == "stream");
        // It ends under the focus: the press does nothing.
        person();
        seats[2].streaming = false;
        assert(press(Action::confirm) && face.row == Row::volume && requests.empty());
        seats[2].streaming = true;
        person();
        seats[2].streaming = false;
        move(Direction::right);
        assert(face.row == Row::volume && requests.empty()); // nor does Left or Right change the volume
        // Another stream takes the place of the one there is; a second camera has a place of its own.
        s.watching = {{"2"}};
        Relay::watch(room, s, "3", false, requests);
        assert(requests.size() == 2 && requests[0].kind == Kind::watch_close && requests[0].user_id == "2" && requests[0].content == "stream" &&
               requests[1].kind == Kind::watch_open && requests[1].user_id == "3");
        requests.clear();
        s.watching = {{"2", true}};
        seats[1].camera = true;
        Relay::watch(room, s, "3", true, requests);
        assert(requests.size() == 1 && requests[0].kind == Kind::watch_open && requests[0].user_id == "3");
        requests.clear();
        Relay::watch(room, s, "3", false, requests); // a stream has a place of its own
        assert(requests.size() == 1 && requests[0].kind == Kind::watch_open && requests[0].content == "stream");
        s.watching.clear();
        // Refused: said once.
        const int told = refused;
        s.watch_refusals = 1, s.watch_refused = "This person's camera is off.";
        move(Direction::none); move(Direction::none);
        assert(refused == told + 1);
    }
    puts("Call audio: person playback, panel/list back, input/output requests, USB ordering, hot unplug, identity focus, reopen, relay dialog/ignore/directions/pending guard passed");
}
