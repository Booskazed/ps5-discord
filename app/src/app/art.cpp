// ps5-discord - Loads the placeholder art and puts it into textures.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/art.hpp"

#include <atomic>
#include <cstdio>
#include <pthread.h>
#include <utility>

#include "core/save_file.hpp"
#include "discord/pictures.hpp"
#include "third_party/stb/stb_image.h"
#include "webp/decode.h"

namespace hui::app
{

namespace
{

struct Pixels
{
    int w = 0, h = 0; // 0: there is none
    std::vector<std::uint8_t> rgba;
};

Pixels read_image(const std::string &path)
{
    std::string data;
    if (!save::read_file(path, &data, 16u << 20)) // the emoji atlas is past the 4 MB default
        return {};
    Pixels out;
    if (data.compare(0, 4, "RIFF") == 0)
    {
        std::uint8_t *px = WebPDecodeRGBA(reinterpret_cast<const std::uint8_t *>(data.data()), data.size(), &out.w, &out.h);
        if (!px)
            return {};
        out.rgba.assign(px, px + static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h) * 4);
        WebPFree(px);
        return out;
    }
    int n = 0;
    std::uint8_t *px = stbi_load_from_memory(reinterpret_cast<const std::uint8_t *>(data.data()),
                                             static_cast<int>(data.size()), &out.w, &out.h, &n, 4);
    if (!px)
        return {};
    out.rgba.assign(px, px + static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h) * 4);
    stbi_image_free(px);
    return out;
}

Pixels halved(const Pixels &p)
{
    Pixels out{p.w / 2, p.h / 2, {}};
    out.rgba.resize(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h) * 4);
    const std::size_t row = static_cast<std::size_t>(p.w) * 4;
    for (std::size_t y = 0, to = 0; y < static_cast<std::size_t>(out.h); ++y)
        for (std::size_t x = 0; x < static_cast<std::size_t>(out.w) * 4; ++x, ++to)
        {
            const std::size_t at = y * 2 * row + x / 4 * 8 + x % 4;
            out.rgba[to] = static_cast<std::uint8_t>((p.rgba[at] + p.rgba[at + 4] + p.rgba[at + row] + p.rgba[at + row + 4] + 2) / 4);
        }
    return out;
}

} // namespace

using discord::kAvatarArt;
using discord::kSceneArt;

ArtSet load_art(gfx::Renderer &renderer, const std::string &dir)
{
    ArtSet art;
    art.avatars.resize(kAvatarArt);
    art.scenes.resize(kSceneArt);
    const Pixels emoji = read_image(dir + "/emoji.png");
    if (emoji.w > 0)
        art.emoji = renderer.batch().create_texture(emoji.w, emoji.h, emoji.rgba.data());
    art.emoji_w = emoji.w, art.emoji_h = emoji.h;
    return art;
}

// One picture on its way, read on a thread of its own.
struct Stock::Job
{
    const theme_data *theme = nullptr;
    int slot = 0;
    std::string file;
    Pixels made, small; // small: of a canvas
    std::atomic<bool> done{false};
    pthread_t thread{};

    void run()
    {
        made = read_image(file);
        if (theme->id != 0)
            small = halved(made);
        done = true;
    }
};

Stock::Stock(std::string dir) : dir_(std::move(dir)) {}

Stock::~Stock()
{
    for (auto &job : jobs_)
        if (job)
            pthread_join(job->thread, nullptr);
}

bool Stock::follow(gfx::Renderer &renderer, const theme_data &theme, ArtSet &art)
{
    if (theme_ != &theme)
        theme_ = &theme, next_ = 0;
    const auto put = [&](std::uint32_t &old, const Pixels &p) {
        renderer.batch().destroy_texture(old);
        old = p.rgba.empty() ? 0 : renderer.batch().create_texture(p.w, p.h, p.rgba.data());
    };
    const int all = theme.id == 0 ? kSceneArt + kAvatarArt : 1;
    bool busy = false, uploaded = false;
    for (auto &job : jobs_)
    {
        if (job && job->done && !uploaded)
        {
            pthread_join(job->thread, nullptr);
            // One that was begun for the theme before is dropped; a missing file leaves the flat colour.
            // The old theme's pictures stay until the new one's are here.
            if (job->theme == theme_)
            {
                if (theme.id != 0)
                {
                    put(art.canvas, job->made), put(art.canvas_small, job->small);
                    for (auto *some : {&art.scenes, &art.avatars})
                        for (std::uint32_t &old : *some)
                            put(old, {});
                }
                else
                    put(job->slot < kSceneArt ? art.scenes[static_cast<std::size_t>(job->slot)]
                                              : art.avatars[static_cast<std::size_t>(job->slot - kSceneArt)],
                        job->made);
                uploaded = true; // one a frame
            }
            job.reset();
        }
        if (!job && next_ < all)
        {
            job = std::make_unique<Job>();
            job->theme = theme_;
            job->slot = next_;
            char name[32];
            if (theme.id != 0)
                std::snprintf(name, sizeof name, "/canvas-%02d.webp", theme.id);
            else
                std::snprintf(name, sizeof name, next_ < kSceneArt ? "/scene-%02d.jpg" : "/avatar-%02d.jpg",
                              next_ < kSceneArt ? next_ : next_ - kSceneArt);
            job->file = dir_ + name;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, 1u << 20); // decoding
            const bool started = pthread_create(
                                     &job->thread, &attr,
                                     [](void *self) -> void * {
                                         static_cast<Job *>(self)->run();
                                         return nullptr;
                                     },
                                     job.get()) == 0;
            pthread_attr_destroy(&attr);
            if (started)
                ++next_;
            else // no thread to be had: again on the next frame
            {
                job.reset();
                busy = true;
            }
        }
        busy = busy || job;
    }
    if (theme.id == 0 && !busy && art.canvas) // it covered the paintings while they came in
        put(art.canvas, {}), put(art.canvas_small, {});
    return busy;
}

} // namespace hui::app
