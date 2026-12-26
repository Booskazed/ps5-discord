// SPDX-License-Identifier: AGPL-3.0-or-later
// The app's own playback of a call (app/src/audio/mixer.cpp): the core sends sound without a
// pause for the whole call. Delay from a stall or a faster clock goes away in the pauses of the
// speech, and no word is cut for it.
#undef NDEBUG
#include "audio/mixer.hpp"
#include "audio/stream_ring.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace hui::audio;

struct call
{
    Mixer mixer;
    StreamRing ring;
    double due = 0;                 // frames the core has made by now, by its own clock
    long made = 0, said = 0, heard = 0;
    std::size_t most = 0;           // most frames waiting

    call() { mixer.attach_voice(&ring); }
    // Plays seconds of the call; speech or silence. fast: how much faster the core's clock is.
    void run(double seconds, bool speech, double fast = 0, bool stuck = false)
    {
        const std::vector<float> piece(960 * 2, speech ? 0.5f : 0.0f);
        std::int16_t out[256 * 2];
        for (long grains = static_cast<long>(seconds * 48000 / 256); grains > 0; --grains)
        {
            due += 256 * (1 + fast);
            for (; !stuck && made + 960 <= due; made += 960)
            {
                assert(ring.write(piece.data(), 960) == 960);
                said += speech ? 960 : 0;
            }
            most = ring.available() > most ? ring.available() : most;
            mixer.render(out, 256);
            for (int i = 0; i < 256; ++i)
                heard += out[2 * i] != 0;
        }
    }
};

int main()
{
    // An hour of short sentences, the core's clock 200 ppm faster: not one word is cut.
    call hour;
    hour.run(5, false);
    for (int i = 0; i < 360; ++i)
    {
        hour.run(8, true, 200e-6);
        hour.run(2, false, 200e-6);
    }
    assert(hour.said == hour.heard && hour.mixer.voice_underruns() == 0);
    assert(hour.most <= Mixer::kVoiceKeep + 2 * 960);

    // A stall of 100 ms, everything arrives afterwards: the extra delay is gone after a pause.
    call stall;
    stall.run(5, true);
    stall.run(0.1, true, 0, true);
    stall.run(5, true);
    assert(stall.ring.available() > Mixer::kVoiceKeep); // still there while the voice goes on
    stall.run(2, false);
    assert(stall.ring.available() <= Mixer::kVoiceKeep + 960);
    assert(stall.ring.available() >= Mixer::kVoiceKeep - 960 - 256); // and no more than that is left out
    assert(stall.said == stall.heard);

    std::printf("PASS: app voice buffer: an hour of drift (at most %zu ms waiting) and a stall, no word cut\n",
                hour.most / 48);
}
