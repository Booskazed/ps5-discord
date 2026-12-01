// ps5-discord - The world behind every screen.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/ambient.hpp"

#include <algorithm>
#include <cmath>

#include "core/tween.hpp"

namespace screens
{

namespace
{

namespace gfx = hui::gfx;

Color hex(std::uint32_t v)
{
    return Color::rgb(v);
}

// One per scene, in file order (the art loader keeps that order).
const SceneColors kColors[] = {
    // 00 a cosy living room at dusk, a warm lamp
    {{hex(0xff8a4d), hex(0x8f5cff), hex(0xff4f8a)}, {hex(0xffb3a0), hex(0xc9a2ff), hex(0xff9cc8)}},
    // 01 a gaming desk in blue and purple neon
    {{hex(0x7b4dff), hex(0xff4fa3), hex(0x2b3cff)}, {hex(0xb49cff), hex(0xff8fcf), hex(0x7d9bff)}},
    // 02 a night campsite, string lights and a fire
    {{hex(0xff7a3d), hex(0x7b4dff), hex(0xff4f7a)}, {hex(0xffb08a), hex(0xb49cff), hex(0xff9cc8)}},
    // 03 a mountain lake at sunset
    {{hex(0xff7a3d), hex(0xb04dff), hex(0xff3d6e)}, {hex(0xff9fc4), hex(0xc08bff), hex(0xffb3c7)}},
    // 04 a city skyline over water at night
    {{hex(0x3d6bff), hex(0xb04dff), hex(0xff4fa3)}, {hex(0x8ea2ff), hex(0xc08bff), hex(0xff9ccf)}},
    // 05 a forest cabin with lit windows
    {{hex(0xffa04d), hex(0x4d5cff), hex(0x9a4dff)}, {hex(0xffc4a0), hex(0x9fb0ff), hex(0xc9a2ff)}},
    // 06 a moonlit temple among cherry blossoms
    {{hex(0xff6fb5), hex(0x6b4dff), hex(0x4d8aff)}, {hex(0xffa8d6), hex(0xb49cff), hex(0x8fb4ff)}},
    // 07 a desert under the stars
    {{hex(0x4d5cff), hex(0xff8a3d), hex(0x8a3dff)}, {hex(0x8ea2ff), hex(0xc58bff), hex(0xff9ccf)}},
};
constexpr int kColorCount = sizeof kColors / sizeof kColors[0];

// The aurora: three big soft lights, each drifting to its own end and back.
struct Light
{
    Rect at;        // where it starts
    float dx, dy;   // how far it drifts
    float scale;    // how much it grows (or shrinks) on the way
    float period;   // seconds one way
};
const Light kLights[] = {
    {{-260.0f, -300.0f, 1000.0f, 760.0f}, 320.0f, 180.0f, 1.15f, 24.0f},
    {{1260.0f, 120.0f, 900.0f, 700.0f}, -360.0f, 120.0f, 0.9f, 30.0f},
    {{420.0f, 860.0f, 1100.0f, 600.0f}, -220.0f, -160.0f, 1.2f, 27.0f},
};

// 0 -> 1 -> 0 over 2 * period, eased at both ends.
float there_and_back(float time, float period)
{
    float p = std::fmod(time / period, 2.0f);
    if (p > 1.0f)
        p = 2.0f - p;
    return 0.5f - 0.5f * std::cos(p * 3.14159265f);
}

void cover(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float brightness, float alpha)
{
    if (ink.art.scenes.empty() || alpha <= 0.001f)
        return;
    const int n = static_cast<int>(ink.art.scenes.size());
    const std::uint32_t tex = ink.art.scenes[static_cast<std::size_t>(((art % n) + n) % n)];
    if (tex == 0)
        return;
    // Crop the 16:9 scene to r's shape, centred.
    const float aspect = r.w / r.h;
    constexpr float kArt = 16.0f / 9.0f;
    Rect uv = gfx::kFullUv;
    if (aspect > kArt)
    {
        uv.h = kArt / aspect;
        uv.y = (1.0f - uv.h) * 0.5f;
    }
    else
    {
        uv.w = aspect / kArt;
        uv.x = (1.0f - uv.w) * 0.5f;
    }
    list.image(tex, r, uv, Color{brightness, brightness, brightness, alpha});
}

} // namespace

const SceneColors &scene_colors(discord::ArtIndex art)
{
    return kColors[((art % kColorCount) + kColorCount) % kColorCount];
}

void Ambient::show(discord::ArtIndex art)
{
    if (art == art_)
        return;
    const SceneColors &c = scene_colors(art);
    for (int i = 0; i < 3; ++i)
    {
        tint_to_[i] = c.tint[i];
        ring_to_[i] = c.ring[i];
    }
    if (art_ < 0) // the first scene appears at once
    {
        for (int i = 0; i < 3; ++i)
        {
            tint_[i] = c.tint[i];
            ring_[i] = c.ring[i];
        }
        art_ = art;
        fade_ = 1.0f;
        return;
    }
    previous_ = art_;
    art_ = art;
    fade_ = 0.0f;
}

void Ambient::update(float dt, bool motion)
{
    if (motion)
        time_ += dt;
    fade_ = std::min(1.0f, fade_ + dt / 1.2f);
    // The lights take 1.6 s to change colour and the ring 1.4 s, like the prototype.
    const float k_tint = 1.0f - std::exp(-dt * 2.6f);
    const float k_ring = 1.0f - std::exp(-dt * 3.0f);
    for (int i = 0; i < 3; ++i)
    {
        tint_[i] = gfx::mix(tint_[i], tint_to_[i], k_tint);
        ring_[i] = gfx::mix(ring_[i], ring_to_[i], k_ring);
    }
    call_ += ((in_call_ ? 1.0f : 0.0f) - call_) * (1.0f - std::exp(-dt * 4.0f));
}

void Ambient::draw_scene(DrawList &list, const Ink &ink) const
{
    list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0x0f1015));
    if (art_ >= 0)
    {
        // The scene runs 90 px past every edge, a little enlarged; in a call it slowly zooms
        // in and drifts (26 s each way) and goes darker.
        const float drift = call_ * there_and_back(time_, 26.0f);
        const float brightness = 0.55f + (0.42f - 0.55f) * call_;
        list.push_transform(1.08f + 0.12f * drift, 960.0f, 540.0f, -34.0f * drift, -20.0f * drift);
        const Rect full{-90.0f, -90.0f, 2100.0f, 1260.0f};
        const float in = hui::tween::smoothstep(fade_);
        if (previous_ >= 0 && fade_ < 1.0f)
            cover(list, ink, previous_, full, brightness, 1.0f - in);
        cover(list, ink, art_, full, brightness, in);
        list.pop_transform();
    }
    // The aurora over it: soft lights in the scene's tints.
    for (int i = 0; i < 3; ++i)
    {
        const Light &l = kLights[i];
        const float p = there_and_back(time_, l.period);
        const float s = 1.0f + (l.scale - 1.0f) * p;
        const float w = l.at.w * s, h = l.at.h * s;
        const float cx = l.at.cx() + l.dx * p, cy = l.at.cy() + l.dy * p;
        list.shadow({cx - w * 0.5f, cy - h * 0.5f, w, h}, h * 0.5f, 210.0f, tint_[i].with_alpha(0.42f));
    }
}

void Ambient::draw_backdrop(DrawList &list) const
{
    // The blurred copy of the scene and light, then a vignette: the corners and the bottom
    // go darker, the middle and top stay open.
    if (look().glass != 0)
        list.glass(look().glass, {0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0xffffff));
    const Color dark = Color::rgb(0x08090d);
    list.gradient_rect({0.0f, 380.0f, 1920.0f, 700.0f}, 0.0f, dark.with_alpha(0.0f), dark.with_alpha(0.42f));
    list.gradient_rect_h({0.0f, 0.0f, 520.0f, 1080.0f}, 0.0f, dark.with_alpha(0.2f), dark.with_alpha(0.0f));
    list.gradient_rect_h({1400.0f, 0.0f, 520.0f, 1080.0f}, 0.0f, dark.with_alpha(0.0f), dark.with_alpha(0.2f));
}

} // namespace screens
