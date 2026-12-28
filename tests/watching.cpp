// The pictures on the call screen, from what the core says and the players have (app/src/discord/watching.hpp).
#include "discord/watching.hpp"
#include <cassert>
#include <cstdio>

using namespace discord;
using State = WatchPicture::State;

int main()
{
    Watching w;
    Snapshot s;
    WatchFeed feeds[2];
    std::vector<Request> out;
    const auto step = [&](float dt = 0.016f) { w.step(s, feeds, dt, out); };
    s.voice.state = VoiceState::connected;
    step();
    assert(s.watching.empty() && s.watch_limit == 1 && s.watch_each == 1 && !w.wanted(false) && !w.wanted(true));
    s.voice.cameras = true;

    // A camera, then a stream beside it: in the order they came.
    s.voice.watch_camera = {"starting", "7", ""};
    step();
    assert(s.watch_limit == 2 && s.watching.size() == 1 && s.watching[0].camera && s.watching[0].state == State::opening && w.wanted(true) && !w.wanted(false));
    feeds[1].texture = 5;
    s.voice.watch_camera.state = "live";
    step();
    assert(s.watching[0].state == State::playing && s.watching[0].texture == 5 && !s.watching[0].heard);
    s.voice.watch = {"starting", "8", ""};
    step();
    assert(s.watching.size() == 2 && s.watching[0].camera && s.watching[1].user_id == "8" && s.watching[1].heard && !s.watching[1].texture);
    feeds[0].texture = 4;
    step();
    assert(s.watching[1].texture == 4);

    // They turn the camera off: no picture from that frame on, a word for three seconds, the stream untouched.
    s.voice.watch_camera.state = "off";
    step();
    assert(s.watching.size() == 2 && s.watching[0].state == State::ended && !s.watching[0].texture && s.watching[0].error.empty() && !w.wanted(true) && s.watching[1].texture == 4);
    step(3.1f);
    assert(s.watching.size() == 1 && s.watching[0].user_id == "8");
    feeds[1].texture = 0;
    step(); // on again there: nothing opens by itself, the core stays "off"
    assert(s.watching.size() == 1);

    // The user closes the stream; the core says "live" a little longer.
    w.closed(false);
    step();
    assert(s.watching.empty() && !w.wanted(false));
    s.voice.watch = {"off", "", ""};
    step();
    // Another one at once: the old picture is still in the player and must not be shown under the new name.
    s.voice.watch = {"starting", "9", ""};
    step();
    assert(s.watching.size() == 1 && s.watching[0].user_id == "9" && !s.watching[0].texture);
    feeds[0].texture = 0;
    step();
    feeds[0].texture = 6;
    step();
    assert(s.watching[0].texture == 6 && out.empty());

    // The console cannot show it: closed in the core once, the reason stays for ten seconds.
    feeds[0].problem = "It failed.";
    step();
    assert(out.size() == 1 && out[0].kind == Request::Kind::watch_close && out[0].content == "stream" && s.watching[0].error == "It failed." && !s.watching[0].texture && !w.wanted(false));
    feeds[0].problem = nullptr;
    step();
    s.voice.watch = {"off", "", ""};
    step(5.0f);
    assert(out.size() == 1 && s.watching.size() == 1 && s.watching[0].error == "It failed.");
    step(6.0f);
    assert(s.watching.empty());
    // The core's own reason; and the same person again.
    s.voice.watch = {"live", "9", ""};
    step();
    s.voice.watch = {"error", "9", "Lost Discord's stream server."};
    step();
    assert(s.watching[0].state == State::ended && s.watching[0].error == "Lost Discord's stream server.");
    s.voice.watch = {"starting", "9", ""};
    step();
    assert(s.watching[0].state == State::opening && s.watching[0].error.empty());
    // The call only connects again and the core kept the stream: closed there too, and it does not come back.
    out.clear();
    s.voice.state = VoiceState::connecting;
    step();
    assert(s.watching.empty() && !w.wanted(false) && !w.wanted(true) && out.size() == 1 && out[0].kind == Request::Kind::watch_close && out[0].content == "stream");
    s.voice.state = VoiceState::connected;
    step(2.0f);
    assert(s.watching.empty() && out.size() == 1);
    step(2.0f); // the close got lost: asked again, still no picture
    assert(s.watching.empty() && out.size() == 2);
    w.opened(false, "8"); // somebody else: this one stays away
    step();
    assert(s.watching.empty());
    w.opened(false, "9"); // by hand it comes back
    step();
    assert(s.watching.size() == 1 && out.size() == 2);
    // It fails here and the close gets lost: asked again, and it does not start by itself; by hand it does, the reason gone.
    feeds[0].texture = 0;
    step();
    feeds[0].problem = "It failed.";
    step();
    feeds[0].problem = nullptr;
    out.clear();
    step(3.1f);
    assert(out.size() == 1 && out[0].user_id == "9" && s.watching[0].error == "It failed.");
    step(8.0f);
    assert(s.watching.empty() && !w.wanted(false));
    w.opened(false, "9");
    step();
    assert(s.watching.size() == 1 && s.watching[0].state == State::opening);
    // Opened in the core and never seen here before the call connects again: closed all the same.
    s.voice.watch = {"off", "", ""};
    step(20.0f);
    step(20.0f);
    out.clear();
    s.voice.state = VoiceState::connecting;
    s.voice.watch_camera = {"starting", "7", ""};
    step();
    s.voice.state = VoiceState::connected;
    step();
    assert(s.watching.empty() && out.size() == 1 && out[0].content == "camera" && out[0].user_id == "7");
    std::puts("watching: ok");
}
