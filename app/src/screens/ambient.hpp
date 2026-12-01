// ps5-discord - The world behind every screen: the room you look at (or talk in), its
// scene blurred across the whole screen, slow aurora light in its colours, and the
// pastels the focus ring takes from it.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A frame draws it in two parts around the glass capture (app/concept.hpp): the sharp
// scene and the light go in frame.scene, where the capture blurs them; the blurred copy
// and a vignette open frame.overlay, under the screen itself. Glass panels drawn later in
// the overlay sample the same blurred copy.

#pragma once

#include "screens/draw.hpp"

namespace screens
{

// The colours that go with a placeholder scene (assets/art/scene-NN.jpg): three deep
// tints for the aurora and three pastels for the focus ring.
struct SceneColors
{
    Color tint[3];
    Color ring[3];
};
const SceneColors &scene_colors(discord::ArtIndex art);

class Ambient
{
  public:
    // Fades to that scene and its colours (1.2 s), unless it is already the one shown.
    void show(discord::ArtIndex art);
    // The call's version: darker, and the scene slowly zooms and drifts.
    void set_call(bool in_call)
    {
        in_call_ = in_call;
    }
    void update(float dt, bool motion);

    void draw_scene(DrawList &scene, const Ink &ink) const;
    void draw_backdrop(DrawList &overlay) const;

    const Color *ring() const
    {
        return ring_;
    }

  private:
    discord::ArtIndex art_ = -1;
    discord::ArtIndex previous_ = -1;
    float fade_ = 1.0f; // progress of the fade from previous_ to art_
    float time_ = 0.0f;
    float call_ = 0.0f; // eased toward in_call_
    bool in_call_ = false;
    Color tint_[3] = {};
    Color ring_[3] = {};
    Color tint_to_[3] = {};
    Color ring_to_[3] = {};
};

} // namespace screens
