// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/call_mix.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
static int mode = 1;
extern "C" int prefs_get(const char *) { return mode; }
int main()
{
    CallMix mix;
    float game[192 * 2];
    int16_t call[192 * 2]{};
    mode = 2;
    std::fill_n(game, 384, .25f);
    mix.process(game, call, 192);
    assert(fabsf(game[0] - .25f) < .001f);
    mode = 0;
    mix.reset();
    std::fill_n(game, 384, .25f);
    mix.process(game, call, 192);
    assert(game[0] == 0 && game[383] == 0);
    mode = 1;
    mix.reset();
    std::fill_n(call, 384, 1000);
    for (int i = 0; i < 100; i++) {
        std::fill_n(game, 384, .25f);
        mix.process(game, call, 192);
    }
    assert(fabsf(game[383] - (.25f * .17782794f + 1000.f / 32768)) < .001f);
    std::fill_n(call, 384, 0);
    for (int i = 0; i < 700; i++) {
        std::fill_n(game, 384, .25f);
        mix.process(game, call, 192);
    }
    assert(game[383] > .24f);
    // A game capture stall still plays the call, including mode Off.
    mode = 0; mix.reset();
    std::fill_n(game, 384, 0);
    std::fill_n(call, 384, 16384);
    mix.process(game, call, 192);
    assert(game[0] == .5f);
    // Full-scale sum preserves linked stereo and limits peaks with headroom.
    mode = 2; mix.reset();
    std::fill_n(game, 384, 1);
    std::fill_n(call, 384, 32767);
    mix.process(game, call, 192);
    for (float sample : game) assert(sample <= AUDIO_CEILING + .00001f);
    puts("PASS: shared CallMix modes, duck/hold/release, call during game stall, limiter");
}
