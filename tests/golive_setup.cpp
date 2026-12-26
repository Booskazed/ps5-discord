// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/settings.hpp"
#include "screens/golive_setup.hpp"

#include <cassert>

using Page = discord::SetupPage;
using Kind = discord::Request::Kind;

static void pages()
{
    discord::Snapshot s;
    auto &v = s.voice;
    auto &d = v.rp_dummy;
    const auto expect = [&](Page page) { assert(discord::setup_page(s) == page); };
    s.activation = discord::Activation::restore_failed;
    expect(Page::checking);
    d.loaded = true;
    expect(Page::restore_failed);
    s.activation = discord::Activation::running;
    expect(Page::activating);
    s.activation = discord::Activation::failed;
    expect(Page::failed);
    s.activation = discord::Activation::error;
    expect(Page::failed);
    s.activation = discord::Activation::idle;
    expect(Page::create);
    v.rp_users.resize(1);
    for (const auto *name : {"dcord-live-dummy", "dcord-live-dummy2", "dcordlivedummy", "Dcord.live.dummy"})
    {
        v.rp_users[0].name = name;
        expect(Page::create);
    }
    v.rp_users.resize(2);
    for (const auto *name : {"DCORD-LIVE-DUMMY", "dcord live dummy", "dcord_live_dummy", "Dcord_Live Dummy"})
    {
        v.rp_users[1].name = name;
        expect(Page::wrong_name);
        assert(discord::similar_user(v) == name);
    }
    d.exists = true;
    d.id = "00000001";
    d.paired = true;
    v.rp_use = d.id;
    d.remote_play = "off";
    expect(Page::activate);
    d.in_front = true;
    expect(Page::return_to_activate);
    d.restart_needed = true;
    expect(Page::return_to_activate);
    d.activated = true;
    expect(Page::restart);
    d.restart_needed = false;
    expect(Page::remote_play);
    d.remote_play = "";
    expect(Page::remote_play);
    d.remote_play = "on";
    expect(Page::switch_back);
    d.in_front = false;
    expect(Page::ready);
    v.rp_use = "other";
    expect(Page::switch_user);
    d.paired = false;
    v.pair_state = "error";
    expect(Page::switch_user);
    d.in_front = true;
    expect(Page::pair_failed);
    v.pair_state = "need_pin";
    expect(Page::pair_failed);
    v.pair_state = "pairing";
    expect(Page::pairing);
    v.pair_state = "idle";
    expect(Page::pair);
    d.paired = true;
    v.rp_use = d.id;
    expect(Page::switch_back);
    d.in_front = false;
    expect(Page::ready);
}

static void input()
{
    hui::ui::Fonts fonts;
    hui::app::ArtSet art;
    screens::Ink ink{fonts, art};
    screens::GoLiveSetup guide(ink);
    hui::ui::Feedback feedback;
    std::vector<discord::Request> requests;
    discord::Snapshot s;
    auto &d = s.voice.rp_dummy;
    d.loaded = true;
    guide.enter(s);
    hui::InputFrame cross, right, pin;
    cross.pressed = hui::action_bit(hui::Action::confirm);
    right.nav = hui::Direction::right;
    pin = cross;
    pin.typed = "12345678";
    const auto press = [&](const hui::InputFrame &input) { return guide.update(s, input, feedback, requests); };
    press(cross); // create has no action
    d.exists = true;
    d.id = "00000001";
    press(cross); // create -> activate, must not open confirmation
    press(right);
    press(cross);
    assert(requests.empty());
    press(cross); // Cancel focused
    assert(requests.empty());
    press(cross);
    press(right);
    s.voice.state = discord::VoiceState::connected;
    press(cross); // call takes precedence even mid-confirmation
    press(cross);
    press(right);
    press(cross);
    assert(requests.empty());
    s.voice.state = discord::VoiceState::idle;
    press({});
    press(cross);
    press(right);
    press(cross);
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_activate);
    requests.clear();
    d.activated = d.restart_needed = true;
    d.remote_play = "off";
    press(cross);
    assert(guide.waiting_restart() && requests.empty());
    d.restart_needed = false;
    hui::InputFrame back;
    back.pressed = hui::action_bit(hui::Action::back);
    assert(press(back) == screens::GoLiveSetup::Action::back && requests.empty());
    guide.enter(s);
    s.voice.state = discord::VoiceState::connected;
    press({});
    assert(requests.empty());
    s.voice.state = discord::VoiceState::idle;
    press({});
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_enable);
    requests.clear();
    press({}); // stale poll
    s.remoteplay_enabling = true;
    press({});
    s.remoteplay_enabling = false;
    ++s.voice_seq; // still off after the attempt
    press({});
    s.voice.broadcast = "live";
    press({});
    s.voice.broadcast = "off";
    press({});
    assert(requests.empty());
    assert(press(back) == screens::GoLiveSetup::Action::back);
    guide.enter(s);
    press({});
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_enable);
    requests.clear();
    d.remote_play = "on";
    press({}); // switch users
    d.in_front = true;
    d.remote_play = "";
    press(cross);
    press(cross);
    assert(requests.empty());
    d.remote_play = "off";
    press({});
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_enable);
    requests.clear();
    d.remote_play = "on";
    press(cross); // remote play -> pair
    assert(requests.empty());
    s.voice.broadcast = "starting";
    press(cross);
    press(cross);
    s.voice.broadcast = "live";
    press(cross);
    assert(requests.empty());
    s.voice.broadcast = "off";
    press(cross); // unlock
    assert(requests.empty());
    press(cross);
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_pair &&
           requests.back().user_id == d.id && requests.back().content.empty());
    requests.clear();
    press(cross); // stale pre-pair poll
    ++s.voice_seq;
    s.voice.pair_state = "error";
    press(cross);
    assert(requests.empty());
    press(right);
    press(cross);
    s.voice.state = discord::VoiceState::connected;
    press(pin);
    press(pin);
    assert(requests.empty());
    s.voice.state = discord::VoiceState::idle;
    press({});
    press(right);
    press(cross);
    press(pin);
    assert(requests.size() == 1 && requests.back().kind == Kind::remoteplay_pair &&
           requests.back().user_id == d.id && requests.back().content == "12345678");
}

int main()
{
    pages();
    input();
    hui::Settings original, read;
    const auto legacy = hui::encode_settings(original);
    original.golive_restart = true;
    assert(hui::decode_settings(hui::encode_settings(original), &read) && read.golive_restart);
    assert(hui::decode_settings(legacy, &read) && !read.golive_restart);
}
