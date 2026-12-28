// ps5-discord - A watched stream's or camera's picture: from the core, through the console's decoder, into a texture.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>

namespace hui::ps5
{

// Everything on the main thread, with the display open; a thread of its own reads the core's link (src/watch.h).
class StreamPlayer
{
  public:
    explicit StreamPlayer(int link); // which of the core's links: 0 the stream's, 1 and 2 the cameras'
    ~StreamPlayer();
    // Once a frame. wanted: somebody watches. Nothing is loaded before the first time. in_background: another program
    // has the screen; what arrives meanwhile is thrown away.
    void update(bool wanted, bool in_background);
    std::uint32_t texture() const; // the picture, its first row first; 0: none now
    float aspect() const;
    // Why this stream cannot be shown, an English sentence for T(); nullptr while all is well.
    const char *problem() const;
    void stop(); // the app ends

  private:
    struct State;
    std::unique_ptr<State> s_;
};

} // namespace hui::ps5
