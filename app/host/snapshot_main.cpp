// ps5-homebrew-ui - Headless host renderer: runs the tour and writes PNG files.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: hui_snapshots <assets dir> <output dir> [design id|all] [width height]
//
// Runs the same shell, designs and tour script as the console build, through
// Mesa's surfaceless EGL (llvmpipe), with a fixed 60 Hz clock. Only the frames
// the tour marks are rendered, so a full run takes seconds. With
// HUI_STRIP=<from>,<to> it instead writes every frame of the switch between
// two designs (for reviewing the transition).
//
// HUI_BOXES_ONLY=1 writes only the .boxes files, for tools/check-text-boxes.py.
//
// HUI_REEL=<dir> records instead of photographing: every third simulated frame
// is piped to ffmpeg, which writes animated WebP clips into <dir>.
//   HUI_REEL_SPLIT=1   one clip per tour picture (the Theme Lab: one per theme)
//   otherwise          one clip per design, its whole tour
//   HUI_REEL=<dir> HUI_REEL_SWITCH=1   one clip of L1/R1 cycling through all designs

#include "app/shell.hpp"
#include "app/tour.hpp"
#include "core/i18n.hpp"
#include "core/save_file.hpp"
#include "app/art.hpp"
#include "../../src/themes.h"
#include "app/text_engine.hpp"
#include "discord/sample.hpp"
#include "gfx/gl_program.hpp"
#include "gfx/renderer.hpp"
#include "manifest.hpp"
#include "third_party/stb/stb_image.h"
#include "ui/fonts.hpp"

#include <cstring>
#include <functional>
#include <map>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb/stb_image_write.h"

#include <cstdio>
#include <cassert>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

bool open_context()
{
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display =
        get_platform_display != nullptr
            ? get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
            : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0;
    EGLint minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor) ||
        !eglBindAPI(EGL_OPENGL_API))
        return false;
    const EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION,
                                         4,
                                         EGL_CONTEXT_MINOR_VERSION,
                                         5,
                                         EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                         EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                         EGL_NONE};
    EGLContext context =
        eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, context_attributes);
    return context != EGL_NO_CONTEXT &&
           eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
}

// Two Hebrew words with a time between them: the second word is leftmost, the time reads as typed.
bool words_run_from_the_right(const hui::gfx::Font &font)
{
    const auto wrong = [](int line) { return std::fprintf(stderr, "snapshot_main.cpp:%d\n", line) < 0; };
    const auto quads = [&](const char *text) {
        std::vector<hui::gfx::GlyphQuad> out;
        font.layout(text, 0.0f, 0.0f, 30.0f, hui::gfx::Align::left, out);
        return out;
    };
    const auto line = quads("אב 12:30 גד"), last = quads("ד"), first = quads("א"), time = quads("12:30");
    if (line.size() != 9 || last.size() != 1 || first.size() != 1 || time.size() != 5)
        return wrong(__LINE__);
    for (std::size_t i = 0; i < time.size(); ++i)
        if (line[2 + i].u0 != time[i].u0 || line[2 + i].v0 != time[i].v0)
            return wrong(__LINE__);
    // A time at the end is leftmost, a number at the start rightmost, and emoji keep their number.
    const auto after = quads("אב 12:30"), before = quads("אב"), arabic = quads("١٢سلام"), alone = quads("سلام");
    if (after.size() != 7 || after.front().u0 != time.front().u0 || after.back().u0 != before.back().u0 ||
        arabic.size() != alone.size() + 2 || arabic.front().u0 != alone.front().u0)
        return wrong(__LINE__);
    const auto price = quads("سلام ١٢٫٣٤"), number = quads("١٢٫٣٤");
    for (std::size_t i = 0; i < number.size(); ++i)
        if (number.size() != 5 || price.size() < 5 || price[i].u0 != number[i].u0)
            return wrong(__LINE__);
    // The first letter decides which end a line starts at, and its emoji follow.
    const std::vector<float> right = font.positions("אב \u2003 גד \u2003\u2003 x \u2003", 0x2003, 30.0f);
    const std::vector<float> left = font.positions("x \u2003 אב \u2003 גד \u2003", 0x2003, 30.0f);
    if (right.size() != 4 || !(right[0] > right[1] && right[1] > right[2] && right[2] > right[3]) || left.size() != 3 ||
        !(left[0] < left[1] && left[1] < left[2]))
        return wrong(__LINE__);
    // Two chat lines: the English word sits inside, or at the left end, and keeps its own order.
    const auto lobby = quads("אחי, תפתח lobby"), word = quads("lobby"), ranked = quads("یار ranked کیا؟"), kya = quads("کیا؟");
    if (lobby.size() < 6 || lobby.front().u0 != word.front().u0 || lobby[4].u0 != word[4].u0 ||
        ranked.size() < kya.size() || ranked.front().u0 != kya.front().u0)
        return wrong(__LINE__);
    // Wrapped lines run as their paragraph does.
    const auto wrapped = font.wrap("אבגד lobby 9 אבגד", 30.0f, font.measure("lobby 9", 30.0f) + 1.0f);
    if (wrapped.size() != 3 || !hui::gfx::reads_right_to_left(wrapped[1]))
        return wrong(__LINE__);
    return (line.front().u0 == last.front().u0 && line.front().v0 == last.front().v0 &&
           line.back().u0 == first.front().u0 && line.back().v0 == first.front().v0) || wrong(__LINE__);
}

bool load_font(hui::gfx::Renderer &renderer, const std::string &path, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    if (!hui::save::read_file(path, &data) || !font->load(data))
    {
        std::fprintf(stderr, "cannot load font %s\n", path.c_str());
        return false;
    }
    ref->font = font;
    ref->texture = renderer.batch().create_font_texture(*font);
    return true;
}

// Streams raw frames to ffmpeg and gives the finished clip its name on close
// (the name is only known once the tour reaches the picture that ends it).
class Recorder
{
  public:
    Recorder(std::string directory, int width, int height, int fps)
        : directory_(std::move(directory)), width_(width), height_(height), fps_(fps)
    {
    }
    ~Recorder()
    {
        // Frames after the last picture belong to no clip.
        if (pipe_ != nullptr)
        {
            pclose(pipe_);
            std::remove((directory_ + "/.recording.webp").c_str());
        }
    }
    void frame(const unsigned char *rgba)
    {
        if (pipe_ == nullptr)
        {
            char command[512];
            std::snprintf(command, sizeof(command),
                          "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgba -s %dx%d -r %d -i - "
                          "-vf vflip -c:v libwebp_anim -lossless 0 -q:v 62 -compression_level 5 "
                          "-loop 0 '%s/.recording.webp'",
                          width_, height_, fps_, directory_.c_str());
            pipe_ = popen(command, "w");
            frames_ = 0;
        }
        if (pipe_ != nullptr)
        {
            std::fwrite(rgba, 1, static_cast<std::size_t>(width_) * height_ * 4, pipe_);
            ++frames_;
        }
    }
    void close(const std::string &name)
    {
        if (pipe_ == nullptr)
            return;
        pclose(pipe_);
        pipe_ = nullptr;
        const std::string from = directory_ + "/.recording.webp";
        const std::string to = directory_ + "/" + name + ".webp";
        std::rename(from.c_str(), to.c_str());
        std::fprintf(stderr, "recorded %s: %d frames\n", to.c_str(), frames_);
    }

  private:
    std::string directory_;
    int width_;
    int height_;
    int fps_;
    FILE *pipe_ = nullptr;
    int frames_ = 0;
};

// The call screen with made-up people: one picture for each number, then a stream made large.
// Pictures: <user>-stream.jpg and <user>-camera.jpg in the folder; a plain colour where there is none.
void draw_stage(const std::string &folder, hui::app::Shell &shell, discord::Snapshot &snapshot, hui::gfx::Renderer &renderer,
                const std::function<void(const std::string &)> &render)
{
    using hui::Action;
    using hui::Direction;
    constexpr float kStep = 1.0f / 60.0f;
    std::map<std::string, std::uint32_t> pictures;
    const auto step = [&](const hui::InputFrame &given) {
        hui::InputFrame input = given;
        input.connected = true;
        shell.update(input, kStep);
        for (discord::WatchPicture &p : snapshot.watching)
        {
            const std::string name = p.user_id + (p.camera ? "-camera" : "-stream");
            const auto [picture, fresh] = pictures.try_emplace(name, 0);
            std::string data;
            int w = 0, h = 0, n = 0;
            if (fresh)
            {
                stbi_uc *px = hui::save::read_file(folder + "/" + name + ".jpg", &data)
                                  ? stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(data.data()), static_cast<int>(data.size()), &w, &h, &n, 4)
                                  : nullptr;
                if (px)
                    picture->second = renderer.batch().create_texture(w, h, px);
                else
                {
                    const bool upright = p.aspect < 1.0f;
                    const unsigned char shade = static_cast<unsigned char>(90 + 40 * (pictures.size() % 4));
                    std::vector<unsigned char> flat;
                    for (int i = 0; i < 90 * 160; ++i)
                        flat.insert(flat.end(), {shade, 120, static_cast<unsigned char>(230 - shade), 255});
                    picture->second = renderer.batch().create_texture(upright ? 90 : 160, upright ? 160 : 90, flat.data());
                }
                stbi_image_free(px);
            }
            p.texture = picture->second;
            p.state = discord::WatchPicture::State::playing;
        }
    };
    const auto settle = [&] {
        for (int i = 0; i < 60; ++i)
            step({});
    };
    const auto press = [&](Action action) {
        hui::InputFrame input;
        input.pressed = hui::action_bit(action);
        step(input);
        settle();
    };
    for (const int people : {1, 2, 3, 4, 6, 10})
    {
        discord::sample_call(snapshot, people, false);
        settle();
        render("stage-" + std::to_string(people) + "-people");
    }
    discord::sample_call(snapshot, 4, true);
    settle();
    hui::InputFrame up; // from Mute onto the tile above it: Mira
    up.nav = Direction::up;
    step(up);
    press(Action::confirm);
    render("stage-stream-large");
    press(Action::menu);
    render("stage-stream-menu");
    press(Action::back);
    press(Action::confirm);
    render("stage-stream-full");
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <assets dir> <output dir> [design id|all] [width height]\n",
                     argv[0]);
        return 2;
    }
    if (const char *language = std::getenv("HUI_LANGUAGE")) // a value of src/languages.h
        hui::i18n::set_choice(std::atoi(language));
    const std::string assets = argv[1];
    const std::string output = argv[2];
    const std::string only = argc > 3 && std::string(argv[3]) != "all" ? argv[3] : "";
    const int width = argc > 5 ? std::atoi(argv[4]) : 1920;
    const int height = argc > 5 ? std::atoi(argv[5]) : 1080;

    if (!open_context())
    {
        std::fprintf(stderr, "no surfaceless EGL OpenGL 4.5 context\n");
        return 1;
    }
    std::fprintf(stderr, "GL %s / %s\n", reinterpret_cast<const char *>(glGetString(GL_VERSION)),
                 reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    hui::gfx::set_glsl_prefix("#version 450 core\n");

    hui::gfx::Renderer renderer;
    hui::gfx::Font regular;
    hui::gfx::Font semibold;
    hui::gfx::Font display;
    hui::gfx::Font mono;
    hui::gfx::Font pixel;
    hui::gfx::Font hand;
    hui::ui::Fonts fonts;
    if (!renderer.init() ||
        !load_font(renderer, assets + "/fonts/nunito-sans-regular.huifont", &regular, &fonts.regular) ||
        !load_font(renderer, assets + "/fonts/nunito-sans-bold.huifont", &semibold,
                   &fonts.semibold) ||
        !load_font(renderer, assets + "/fonts/nunito-sans-extrabold.huifont", &display,
                   &fonts.display) ||
        !load_font(renderer, assets + "/fonts/dejavu-sans-mono.huifont", &mono, &fonts.mono) ||
        !load_font(renderer, assets + "/fonts/press-start-2p.huifont", &pixel, &fonts.pixel) ||
        !load_font(renderer, assets + "/fonts/patrick-hand.huifont", &hand, &fonts.hand))
        return 1;
    hui::gfx::Shaper shaper;
    hui::app::attach_text_engine(shaper, renderer, assets + "/fonts", {&regular, &semibold, &display, &mono});
    hui::app::ArtSet art = hui::app::load_art(renderer, assets + "/art");
    discord::Snapshot snapshot = discord::sample_snapshot();
    snapshot.health = discord::parse_health(R"({"running":false,"finished_ms":123,"checks":[
        {"id":"console_user","status":"ok"},
        {"id":"install","status":"ok"},
        {"id":"clock","status":"ok"},
        {"id":"network","status":"ok"},
        {"id":"storage","status":"ok"}]})");
    // Include the Updates row and its status in the About help snapshot.
    snapshot.update.state = "none"; // Up to date; no check or download is requested.
    int quit_requests = 0;
    const std::function<void(const discord::Request &)> submit = [&snapshot, &quit_requests](const discord::Request &r) {
        if (r.kind == discord::Request::Kind::quit) ++quit_requests;
        if (r.kind == discord::Request::Kind::voice_person)
        {
            snapshot.people[r.user_id] = {r.value, r.mute};
            snapshot.person_reply = r.person_seq;
            return;
        }
        discord::apply_sample(snapshot, r);
    };

    const int per_frame = std::exchange(shaper.per_frame, 4096); // all of the check's letters at once
    const bool in_order = words_run_from_the_right(regular);
    shaper.per_frame = per_frame;
    if (!in_order)
    {
        std::fprintf(stderr, "right-to-left text is laid out in the wrong order\n");
        return 1;
    }
    // HUI_TEXT=<file.txt>: draw its lines ("label<tab>text") with the app's fonts and stop.
    // HUI_TEXT_FONTS=<folder>: a copy of the console's own fonts, for the scripts that use them.
    if (const char *text_path = std::getenv("HUI_TEXT"))
    {
        for (const char *name : {"SSTThai-Roman.otf", "SSTJpPro-Regular.otf", "DFHEI5-SONY.ttf", "YoonGothicProSIE760.otf"})
        {
            std::string data;
            const char *folder = std::getenv("HUI_TEXT_FONTS");
            if (folder != nullptr && hui::save::read_file(std::string(folder) + "/" + name, &data, 16u << 20))
                shaper.add_face(std::move(data));
        }
        std::string lines;
        if (!hui::save::read_file(text_path, &lines, 1u << 20))
            return 1;
        GLuint target = 0, storage = 0;
        glGenFramebuffers(1, &target);
        glGenRenderbuffers(1, &storage);
        glBindRenderbuffer(GL_RENDERBUFFER, storage);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, storage);
        shaper.per_frame = 4096;
        for (int pass = 0; pass < 2; ++pass) // the first rasterises, the second draws
        {
            hui::gfx::DrawList list;
            float y = 60.0f, x = 40.0f;
            for (std::size_t at = 0; at < lines.size();)
            {
                const std::size_t end = std::min(lines.find('\n', at), lines.size());
                const std::string line = lines.substr(at, end - at);
                const std::size_t tab = line.find('\t');
                hui::ui::text(list, fonts.regular, line.substr(0, tab), x, y, 18, hui::gfx::Color::rgb(0x9aa0b0));
                if (tab != std::string::npos)
                    hui::ui::text(list, fonts.regular, line.substr(tab + 1), x + 190.0f, y, 26, hui::gfx::Color::rgb(0xffffff));
                at = end + 1;
                if ((y += 44.0f) > 1050.0f)
                    y = 60.0f, x += 950.0f;
            }
            renderer.begin();
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            shaper.upload(renderer.batch());
            renderer.draw(list);
            renderer.present(target, width, height, 1920.0f, 1080.0f);
        }
        std::vector<unsigned char> picture(static_cast<std::size_t>(width * height * 4));
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, picture.data());
        for (std::size_t i = 3; i < picture.size(); i += 4)
            picture[i] = 255;
        stbi_flip_vertically_on_write(1);
        return stbi_write_png((output + "/text.png").c_str(), width, height, 4, picture.data(), width * 4) != 0 ? 0 : 1;
    }

    // HUI_ICON=<file.png>: draw the 512x512 launcher icon with the kit and stop.
    if (const char *icon_path = std::getenv("HUI_ICON"))
    {
        constexpr int kIcon = 512;
        GLuint target = 0;
        GLuint storage = 0;
        glGenFramebuffers(1, &target);
        glGenRenderbuffers(1, &storage);
        glBindRenderbuffer(GL_RENDERBUFFER, storage);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, kIcon, kIcon);
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, storage);
        using hui::gfx::Color;
        hui::gfx::BackdropSpec spec;
        spec.mode = hui::gfx::BackdropMode::aurora;
        spec.colors[0] = Color::rgb(0x0b0e20);
        spec.colors[1] = Color::rgb(0x1b1450);
        spec.colors[2] = Color::rgb(0x3b6cff);
        spec.colors[3] = Color::rgb(0x7cf0c8);
        spec.time = 42.0f;
        hui::gfx::DrawList list;
        // Three cards fanned out, the front one focused: the app in one glance.
        list.rotated_rect({118, 150, 230, 150}, 26, -0.28f, Color::rgb(0xffffff, 0.16f));
        list.rotated_rect({150, 136, 230, 150}, 26, -0.12f, Color::rgb(0xffffff, 0.3f));
        list.shadow({170, 150, 250, 160}, 30, 40, Color::rgb(0x000000, 0.5f));
        list.glow({166, 128, 250, 160}, 30, 26, Color::rgb(0x7cf0c8, 0.55f));
        list.gradient_rect({166, 128, 250, 160}, 30, Color::rgb(0xf4f7ff), Color::rgb(0xcfd8ff));
        list.bordered_rect({160, 122, 262, 172}, 34, Color::rgb(0x000000, 0.0f), 5,
                           Color::rgb(0x7cf0c8));
        list.rounded_rect({196, 164, 96, 18}, 9, Color::rgb(0x1b1450));
        list.rounded_rect({196, 198, 160, 12}, 6, Color::rgb(0x1b1450, 0.45f));
        list.rounded_rect({196, 222, 124, 12}, 6, Color::rgb(0x1b1450, 0.45f));
        list.arc(366, 176, 30, 9, 0.0f, 4.4f, Color::rgb(0x3b6cff));
        hui::ui::text(list, fonts.display, "UI Lab", 256, 402, 82, Color::rgb(0xffffff),
                      hui::gfx::Align::center);
        hui::ui::text(list, fonts.semibold, "HOMEBREW", 256, 446, 24, Color::rgb(0x7cf0c8),
                      hui::gfx::Align::center, 9.0f);
        renderer.begin();
        renderer.backdrop(spec);
        renderer.draw(list);
        renderer.present(target, kIcon, kIcon, 512.0f, 512.0f);
        std::vector<unsigned char> icon(static_cast<std::size_t>(kIcon * kIcon * 4));
        glReadPixels(0, 0, kIcon, kIcon, GL_RGBA, GL_UNSIGNED_BYTE, icon.data());
        for (std::size_t i = 3; i < icon.size(); i += 4)
            icon[i] = 255;
        stbi_flip_vertically_on_write(1);
        return stbi_write_png(icon_path, kIcon, kIcon, 4, icon.data(), kIcon * 4) != 0 ? 0 : 1;
    }

    GLuint framebuffer = 0;
    GLuint color = 0;
    glGenFramebuffers(1, &framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return 1;

    // Settings are not read from (or written to) a real save: a scratch folder.
    const std::string data_root = output + "/.data";
    hui::save::ensure_directory(output);
    hui::save::ensure_directory(data_root);
    std::remove((data_root + "/settings.bin").c_str());
    hui::app::Shell shell(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
    shell.set_version("host");

    constexpr float kDt = 1.0f / 60.0f;
    // HUI_MANIFEST=<file.json>: describe every design and theme (host/manifest.cpp).
    if (const char *manifest = std::getenv("HUI_MANIFEST"))
        return hui::host::write_manifest(manifest, shell) ? 0 : 1;

    std::vector<unsigned char> pixels(static_cast<std::size_t>(width * height * 4));
    stbi_flip_vertically_on_write(1);
    bool ok = true;
    // DCORD_THEME=<id> draws every picture in that theme; DCORD_PICTURES=a,b keeps only those.
    const char *theme = std::getenv("DCORD_THEME");
    if (theme)
    {
        snapshot.prefs.theme = std::atoi(theme);
        snapshot.prefs_loaded = true; // the app wears it only once the settings are read
    }
    hui::app::Stock stock(assets + "/art");
    for (int waited = 0; stock.follow(renderer, *theme_by_id(snapshot.prefs.theme), art); ++waited)
    {
        if (waited > 120000) // two minutes: no thread to be had
        {
            std::fprintf(stderr, "the stock pictures were never finished\n");
            return 1;
        }
        usleep(1000);
    }
    const char *wanted = std::getenv("DCORD_PICTURES");
    const std::string pictures = wanted ? "," + std::string(wanted) + "," : std::string();
    const auto render = [&](const std::string &name)
    {
        if (!pictures.empty() && pictures.find("," + name + ",") == std::string::npos)
            return;
        std::string boxes;
        hui::gfx::box_log = &boxes;
        shell.compose(renderer);
        hui::gfx::box_log = nullptr;
        FILE *const file = std::fopen((output + "/" + name + ".boxes").c_str(), "w");
        const bool wrote = file && std::fwrite(boxes.data(), 1, boxes.size(), file) == boxes.size();
        ok = file && std::fclose(file) == 0 && wrote && ok;
        shaper.upload(renderer.batch());
        if (std::getenv("HUI_BOXES_ONLY") != nullptr) // for tools/check-text-boxes.py: no pictures
            return;
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        renderer.present(framebuffer, width, height);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        // The PNG is opaque whatever the blending left in the alpha channel.
        for (std::size_t i = 3; i < pixels.size(); i += 4)
            pixels[i] = 255;
        const std::string path = output + "/" + name + ".png";
        ok = stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4) != 0 && ok;
        std::fprintf(stderr, "wrote %s: %zu shapes, %zu draw calls, GL error 0x%x\n", path.c_str(),
                     renderer.last_instances(), renderer.last_draw_calls(), glGetError());
    };

    // ps5-discord: the states before READY, from a copy of the sample account.
    {
        const discord::Snapshot ready = snapshot;
        hui::InputFrame idle;
        idle.connected = true;
        const auto settle = [&] {
            for (int frame = 0; frame < 90; ++frame) // glyphs rasterise a few per frame
            {
                shell.update(idle, kDt);
                shell.compose(renderer);
                shaper.upload(renderer.batch());
            }
        };
        const auto step = [&](hui::Direction nav, std::uint32_t pressed = 0) {
            hui::InputFrame input;
            input.connected = true;
            input.nav = nav;
            input.pressed = pressed;
            shell.update(input, kDt);
            settle();
        };
        // Focus the live group, then open its chat from Recent.
        snapshot.voice = {};
        snapshot.recent[0] = {"crew", "", "Night Crew", "New messages", "", snapshot.now_ms - 240000, 2, false,
                              3, {"ana", "kenji", "mira"}};
        snapshot.recent[3] = {"weekend", "", "Weekend Plans", "Sam: Saturday works", "", snapshot.now_ms - 720000,
                              0, false, 3, {"jo", "sam"}};
        --snapshot.unread_total; // the quiet group replaces an unread channel
        snapshot.calls = {{"crew", "", {}}};
        snapshot.seats["crew"] = {{"ana"}, {"kenji"}, {"mira"}};
        snapshot.live_rooms.insert(snapshot.live_rooms.begin(),
                                   {"crew", "", "", snapshot.recent[0].title, 0, {"ana", "kenji", "mira"}, 3});
        snapshot.messages["crew"] = snapshot.messages.at("gamenight");
        for (auto &message : discord::edit_messages(snapshot, "crew"))
            message.channel_id = "crew";
        settle();
        render("00-home-group-calls");
        step(hui::Direction::down);
        step(hui::Direction::none, hui::action_bit(hui::Action::confirm));
        render("00-chat-group-join");
        step(hui::Direction::none, hui::action_bit(hui::Action::back));
        step(hui::Direction::up);
        snapshot = ready;
        // "tight": as much text side by side as there can be, for tools/check-text-boxes.py.
        snapshot.mention_count = 120;
        snapshot.overlay_state = "stopped";
        snapshot.bt.state = "connecting";
        settle();
        render("00-home-tight");
        snapshot.voice.muted = true;
        snapshot.voice.room_name = "Friday Night Raid Planning and Leftovers";
        settle();
        render("00-home-tight-call");
        snapshot = ready;
        // Square opens the room we are in. Whoever has the focus is live: their panel, their stream before the first
        // picture, and why it cannot be shown.
        snapshot.voice.state = discord::VoiceState::connected;
        for (discord::VoiceSeat &seat : snapshot.seats[snapshot.voice.channel_id])
            seat.streaming = true;
        snapshot.watch_limit = 3, snapshot.watch_each[0] = 1, snapshot.watch_each[1] = 2;
        step(hui::Direction::none, hui::action_bit(hui::Action::west));
        step(hui::Direction::up);
        step(hui::Direction::none, hui::action_bit(hui::Action::menu));
        render("00-voice-person-live");
        for (int i = 0; i < 2; ++i) // the panel, the tile
            step(hui::Direction::none, hui::action_bit(hui::Action::back));
        // Their stream before the first picture, one that cannot be shown, and a camera beside it. No textures here: tour HUI_STAGE has them.
        const std::string them = snapshot.seats[snapshot.voice.channel_id].front().user_id == snapshot.me.id
                                     ? snapshot.seats[snapshot.voice.channel_id].back().user_id
                                     : snapshot.seats[snapshot.voice.channel_id].front().user_id;
        snapshot.watching = {{them}};
        settle();
        render("00-voice-stream-wait");
        snapshot.watching.push_back({them, true});
        snapshot.watching[0].state = discord::WatchPicture::State::ended;
        snapshot.watching[0].error = TN("This stream is larger than 1080p, which Dcord can't show yet.");
        settle();
        render("00-voice-stream-problem");
        snapshot.watching.clear();
        step(hui::Direction::none);
        step(hui::Direction::none, hui::action_bit(hui::Action::back)); // the room
        snapshot = ready;
        // A server's page with nothing new, then with one card and as much text as there can be.
        snapshot.voice = {};
        snapshot.mentions.clear();
        snapshot.seats.clear();
        discord::Guild &server = snapshot.guilds[0];
        server.unread = 0;
        server.rooms = {server.rooms[2]};
        while (server.channels.size() < 12)
            server.channels.push_back(server.channels[server.channels.size() % 5]);
        for (std::size_t i = 0; i < server.channels.size(); ++i)
        {
            discord::Channel &c = server.channels[i];
            c.id += std::to_string(i);
            c.unread = 0;
            c.mentioned = c.has_unread = false;
        }
        for (int i = 0; i < 2; ++i)
            step(hui::Direction::none, hui::action_bit(hui::Action::page_next));
        step(hui::Direction::none, hui::action_bit(hui::Action::confirm));
        render("00-server-quiet");
        snapshot = ready;
        // The latest messages: some channels only have what came in meanwhile, one names us.
        for (int i = 0; i < 6; ++i)
        {
            discord::Message m = snapshot.messages["general"]->at(static_cast<std::size_t>(i));
            m.id = "live" + std::to_string(i);
            m.channel_id = i % 2 ? "clips" : "builds";
            m.time_ms = snapshot.now_ms - (6 - i) * 40000;
            discord::edit_list(snapshot.live["nightshift"]).push_back(m);
        }
        settle();
        render("00-server-below");
        step(hui::Direction::right);
        step(hui::Direction::right);
        render("00-server-live");
        for (int i = 0; i < 9; ++i)
            step(hui::Direction::down);
        render("00-server-live-older");
        step(hui::Direction::left);
        snapshot.live.clear();
        snapshot.messages.clear();
        snapshot.mentions.clear();
        settle();
        render("00-server-empty");
        snapshot = ready;
        snapshot.voice.room_name = "Friday Night Raid Planning and Leftovers";
        snapshot.guilds[0].name = "The Friday Night Raid Planning and Leftovers Society";
        snapshot.voice.muted = true;
        snapshot.mentions[0].message.content =
            "are you in for the raid tonight? We still need two people for the second group, and "
            "somebody has to bring the party code because the old one ran out yesterday evening";
        settle();
        render("00-server-tight");
        // Back to its first room and channel: the page remembers them, and the tour starts there.
        for (const hui::Direction d : {hui::Direction::up, hui::Direction::left, hui::Direction::left, hui::Direction::down, hui::Direction::left})
            step(d);
        step(hui::Direction::none, hui::action_bit(hui::Action::back));
        // The mentions: one in a chat that is loaded, one with a picture, one with too much text, none.
        snapshot = ready;
        discord::Mention &known = snapshot.mentions[2];
        known.message_id = known.message.id = "n1";
        step(hui::Direction::none, hui::action_bit(hui::Action::page_next));
        step(hui::Direction::down);
        render("00-mentions-picture");
        step(hui::Direction::down);
        render("00-mentions-around");
        known.message_id = known.message.id = "long";
        for (int i = 0; i < 12; ++i)
            known.message.content += " We still need two people for the second group, and somebody has to bring the party code.";
        known.message.reply_text = known.message.content;
        snapshot.guilds[0].name = "The Friday Night Raid Planning and Leftovers Society";
        for (discord::Channel &c : snapshot.guilds[0].channels)
            if (c.id == known.channel_id)
                c.name = "raid-planning-and-everything-else";
        settle();
        render("00-mentions-tight");
        snapshot.mentions.clear();
        settle();
        render("00-mentions-empty");
        for (int i = 0; i < 3; ++i)
            step(hui::Direction::none, hui::action_bit(hui::Action::page_prev));
        snapshot = ready;

        step(hui::Direction::none, hui::action_bit(hui::Action::menu));
        for (int i = 0; i < 3; ++i) step(hui::Direction::down); // Go Live
        step(hui::Direction::right);
        for (int i = 0; i < 3; ++i) step(hui::Direction::down); // H.265
        snapshot.prefs.golive_method = 0;
        for (const char *state : {"refused", "testing"})
        {
            snapshot.voice.encoder_h265 = state;
            settle();
            render(std::string("00-settings-h265-") + state);
        }
        snapshot = ready;
        snapshot.prefs.golive_method = 1;
        auto &voice = snapshot.voice;
        voice = {};
        auto &dummy = voice.rp_dummy;
        dummy.loaded = true;
        const auto capture_setup = [&](const char *state) {
            settle();
            render(std::string("00-golive-setup-") + state);
        };
        const auto cross = [&] { step(hui::Direction::none, hui::action_bit(hui::Action::confirm)); };
        step(hui::Direction::down);
        capture_setup("settings");
        cross();
        capture_setup("create");
        voice.rp_users = {{"00000200", "Dcord_live_dummy", false, false, false, "", 0, false}};
        capture_setup("wrong-name");
        voice.rp_users.clear();
        voice.encoder_failed = true;
        snapshot.activation = discord::Activation::restore_failed;
        capture_setup("restore-failed");
        voice.encoder_failed = false;
        snapshot.activation = discord::Activation::idle;
        dummy.exists = true;
        dummy.id = "00000200";
        capture_setup("activate");
        voice.state = discord::VoiceState::connected;
        capture_setup("in-call");
        voice.state = discord::VoiceState::idle;
        settle();
        cross();
        capture_setup("confirm");
        snapshot.activation = discord::Activation::running;
        capture_setup("activating");
        snapshot.activation = discord::Activation::failed;
        capture_setup("failed");
        snapshot.activation = discord::Activation::idle;
        dummy.activated = dummy.restart_needed = true;
        capture_setup("restart");
        dummy.restart_needed = false;
        dummy.remote_play = "off";
        snapshot.remoteplay_enabling = true;
        capture_setup("remote-play-enabling");
        snapshot.remoteplay_enabling = false;
        capture_setup("remote-play");
        dummy.remote_play = "on";
        capture_setup("switch");
        dummy.in_front = true;
        capture_setup("pair");
        voice.pair_state = "pairing";
        capture_setup("pairing");
        voice.pair_state = "error";
        voice.pair_error = "The console did not answer.";
        capture_setup("pair-failed");
        voice.pair_state = "paired";
        voice.rp_use = dummy.id;
        dummy.paired = true;
        capture_setup("switch-back");
        dummy.in_front = false;
        settle(); // ready returns to the Go Live row
        snapshot.prefs.golive_method = 0;
        voice.encoder = "failed";
        voice.encoder_failed = voice.encoder_present = true;
        step(hui::Direction::up);
        render("00-settings-h265-auto-remote-play");
        snapshot = ready;
        step(hui::Direction::none, hui::action_bit(hui::Action::back)); // sections
        for (int i = 0; i < 6; ++i) step(hui::Direction::down); // About
        step(hui::Direction::right);
        step(hui::Direction::down); // Updates
        step(hui::Direction::down); // System check
        render("00-settings-about-system-check");
        step(hui::Direction::none, hui::action_bit(hui::Action::confirm));
        render("00-system-check-manual");
        step(hui::Direction::none, hui::action_bit(hui::Action::back)); // same Settings row
        step(hui::Direction::none, hui::action_bit(hui::Action::back)); // sections
        step(hui::Direction::none, hui::action_bit(hui::Action::back)); // Home
        snapshot.connection = discord::Connection::signing_in;
        snapshot.health.running = true;
        snapshot.health.checks[3].status = discord::HealthStatus::running;
        settle();
        render("00-system-check-running");
        snapshot.health = ready.health;
        settle();
        render("00-system-check-ok");
        const discord::Snapshot before_golive = snapshot;
        snapshot.prefs_loaded = true;
        snapshot.prefs.golive_method = 0;
        snapshot.voice.encoder_present = true;
        hui::InputFrame to_end = idle;
        to_end.nav = hui::Direction::down;
        for (const char *encoder : {"", "testing", "stuck", "failed"})
        {
            snapshot.voice.encoder = encoder;
            snapshot.voice.encoder_failed = !std::strcmp(encoder, "failed");
            for (int press = 0; press < 12; ++press)
                shell.update(to_end, kDt);
            settle();
            render(std::string("00-system-check-golive-") + (*encoder ? encoder : "untested"));
        }
        snapshot = before_golive;
        snapshot.health.checks[4].status = discord::HealthStatus::warn;
        snapshot.health.checks[4].detail = "Dcord can't save to its data folder, so sign-in won't be remembered.";
        settle();
        render("00-system-check-warning");
        // Every voice and audio warning at once; overlay and headset show after 10 s.
        const discord::Snapshot before_audio = snapshot;
        snapshot.health = ready.health;
        snapshot.health.checks.push_back({"voice", discord::HealthStatus::warn,
                                          "Call audio could not start. Restart Dcord.", "restart"});
        snapshot.prefs_loaded = true;
        snapshot.audio_output_startup = discord::AudioOutputStartup::failed;
        snapshot.prefs.golive_method = 0;
        snapshot.voice.encoder = "failed";
        snapshot.voice.encoder_present = true;
        snapshot.voice.encoder_failed = true;
        snapshot.voice.backend = "wireless";
        snapshot.voice.rp_dummy = {};
        snapshot.prefs.speaker = 3;
        snapshot.voice.speaker = {3, "app", true};
        snapshot.prefs.microphone = 1;
        snapshot.overlay_state = "off";
        snapshot.bt.state = "idle";
        snapshot.bt.name.clear();
        for (int frame = 0; frame < 11 * 60; ++frame)
            shell.update(idle, kDt);
        settle();
        render("00-system-check-audio-warnings");
        hui::InputFrame down = idle;
        down.nav = hui::Direction::down;
        for (int press = 0; press < 12; ++press)
            shell.update(down, kDt);
        settle();
        render("00-system-check-audio-warnings-end");
        snapshot = before_audio;
        snapshot.health = ready.health;
        snapshot.health.checks[3].status = discord::HealthStatus::block;
        snapshot.health.checks[3].detail = "Can't reach Discord. Check your network or DNS blocker.";
        settle();
        render("00-system-check-network-block");
        snapshot.health = discord::Health{}; // no core, no /api/health answer
        snapshot.connection = discord::Connection::starting;
        snapshot.core_error = "Port 9041 is used by another program. Restart the console.";
        settle();
        render("00-system-check-core-port-block");
        snapshot.health = ready.health;
        snapshot.connection = discord::Connection::signing_in;
        snapshot.core_error.clear();
        snapshot.status_message.clear();
        settle();
        hui::InputFrame proceed = idle;
        proceed.pressed = hui::action_bit(hui::Action::confirm);
        shell.update(proceed, kDt);
        snapshot.login_qr_size = 25;
        snapshot.login_qr.assign(25 * 25, '0');
        for (int i = 0; i < 25 * 25; ++i) // a stand-in pattern; the core sends the real code
            snapshot.login_qr[static_cast<std::size_t>(i)] = ((i * 7919) % 13) < 6 ? '1' : '0';
        settle();
        render("00-signin");
        snapshot.login_link = true;
        settle();
        render("00-signin-choice");
        hui::InputFrame quit = idle, no = idle;
        quit.pressed = hui::action_bit(hui::Action::north);
        no.pressed = hui::action_bit(hui::Action::back);
        shell.update(quit, kDt);
        settle();
        render("00-signin-quit");
        shell.update(no, kDt); // the choice again
        settle();
        hui::InputFrame other = idle;
        other.nav = hui::Direction::right;
        shell.update(other, kDt);
        settle();
        render("00-signin-choice-qr");
        snapshot.login_note = "Discord didn't accept that sign-in. Try again, or scan the QR code.";
        settle();
        render("00-signin-choice-refused");
        snapshot.login_note.clear();
        other.nav = hui::Direction::left;
        shell.update(other, kDt);
        shell.update(proceed, kDt); // the browser
        render("00-signin-link");
        snapshot.login_note = "Discord didn't accept that sign-in. Your browser and Dcord may have used different "
                              "internet connections. Try again, or scan the QR code."; // the longest
        settle();
        render("00-signin-link-refused");
        snapshot.login_link = false;
        snapshot.login_confirm = true;
        snapshot.login_name = "Example Name @example.name";
        settle();
        render("00-signin-confirm");
        snapshot.login_confirm = false;
        snapshot.login_note.clear();
        snapshot.login_link = false;
        snapshot.login_captcha = "http://192.0.2.1:5/x";
        snapshot.login_note = "Discord needs to check that you're human. To use your phone instead, connect it to the same network as your PS5 and scan the code with its camera.";
        settle();
        render("00-signin-captcha");
        snapshot.login_captcha.clear();
        const std::string qr = std::exchange(snapshot.login_qr, "");
        const std::string note = std::exchange(snapshot.login_note,
            "Discord refused this sign-in. Wait a few hours before trying again. More tries now can make it harder to sign in.");
        snapshot.login_refused = true;
        render("00-signin-refused");
        snapshot.login_refused = false;
        snapshot.login_qr = qr;
        snapshot.login_note = note;
        snapshot.login_note.clear();
        snapshot.login_browser = true;
        snapshot.login_qr.clear();
        snapshot.login_qr_size = 0;
        snapshot.login_note = "Opening Discord. Sign in, then close the browser to return here.";
        settle();
        render("00-browser-signin");
        snapshot.login_browser = false;
        snapshot.login_note.clear();
        snapshot.connection = discord::Connection::reconnecting;
        settle();
        render("00-reconnecting");
        snapshot.connection = discord::Connection::starting;
        snapshot.status_message = "Starting the Dcord core...";
        settle();
        render("00-starting-core");
        snapshot.status_message = "Waiting for the Dcord core. Send its payload to elfldr (port 9021).";
        settle();
        render("00-waiting-core");
        // A new install, from the first page to Home.
        const auto press = [&](hui::Action action) { step(hui::Direction::none, hui::action_bit(action)); };
        snapshot = ready;
        ++snapshot.account; // another PS5 user than the one above
        snapshot.prefs_loaded = true;
        snapshot.welcome = "new";
        snapshot.welcome_user = 1;
        snapshot.welcome_check = true;
        snapshot.prefs.overlay_menu = false;
        snapshot.connection = discord::Connection::signing_in;
        settle();
        render("00-welcome-1-hello");
        press(hui::Action::confirm);
        render("00-welcome-2-check");
        press(hui::Action::back);
        press(hui::Action::confirm); // Circle went back to the first page
        press(hui::Action::confirm);
        render("00-welcome-3-sign-in");
        assert(!snapshot.welcome_check);
        snapshot.connection = discord::Connection::ready;
        settle();
        for (int i = 0; i < 5; ++i)
            step(hui::Direction::right);
        render("00-welcome-4-theme");
        press(hui::Action::back); // Skip
        render("00-welcome-5-menus");
        step(hui::Direction::up);
        step(hui::Direction::right);
        press(hui::Action::confirm);
        assert(snapshot.prefs.overlay_menu);
        render("00-welcome-5-menus-both");
        step(hui::Direction::down);
        press(hui::Action::confirm);
        assert(snapshot.welcome.empty());
        render("00-welcome-6-start");
        step(hui::Direction::up); // Chat audio to headphones: its setting, and back
        press(hui::Action::confirm);
        render("00-welcome-6-start-setting");
        press(hui::Action::back);
        render("00-welcome-6-start-card");
        step(hui::Direction::down);
        press(hui::Action::confirm);
        // An update: the check over the signed-in app, then what is new.
        snapshot = ready;
        snapshot.account += 2;
        snapshot.prefs_loaded = true;
        snapshot.welcome = "upgrade";
        snapshot.welcome_user = 2;
        snapshot.welcome_check = true;
        settle();
        render("00-update-1-check");
        press(hui::Action::confirm);
        render("00-update-2-news");
        step(hui::Direction::down);
        press(hui::Action::confirm);
        render("00-update-3-menus");
        press(hui::Action::confirm); // Done: back to the list
        step(hui::Direction::down);
        step(hui::Direction::down);
        step(hui::Direction::down);
        step(hui::Direction::right);
        render("00-update-6-news-buttons");
        press(hui::Action::confirm);
        render("00-update-7-notes");
        for (int i = 0; i < 20; ++i)
            step(hui::Direction::down);
        settle();
        render("00-update-8-notes-end");
        press(hui::Action::back);
        step(hui::Direction::up);
        render("00-update-4-news-mentions");
        press(hui::Action::confirm);
        render("00-update-5-mentions");
        assert(snapshot.welcome.empty() && !snapshot.welcome_check);
        press(hui::Action::page_next); // back to the first tab
        snapshot = ready;
        settle();
        snapshot = ready;
        snapshot.reinstall_needed = true;
        settle();
        render("00-reinstall-needed");
        const int before_quit = quit_requests;
        hui::InputFrame blocked = idle;
        blocked.pressed = hui::action_bit(hui::Action::back);
        shell.update(blocked, kDt);
        assert(quit_requests == before_quit);
        blocked.pressed = hui::action_bit(hui::Action::confirm);
        shell.update(blocked, kDt);
        shell.update(blocked, kDt); // duplicate press must not enqueue duplicate quits
        assert(quit_requests == before_quit + 1);
        snapshot = ready;
        settle();
        press(hui::Action::back); // out of the call: the tour starts at Home
        for (int i = 0; i < 4; ++i)
            settle(); // until "Quitting Dcord" has gone
    }

    if (const char *strip = std::getenv("HUI_STRIP"))
    {
        int from = 0;
        int to = 1;
        std::sscanf(strip, "%d,%d", &from, &to);
        hui::InputFrame idle;
        idle.connected = true;
        shell.show(static_cast<std::size_t>(from), false);
        for (int frame = 0; frame < 120; ++frame)
            shell.update(idle, kDt);
        shell.show(static_cast<std::size_t>(to), true);
        for (int frame = 0; frame < 36; ++frame)
        {
            shell.update(idle, kDt);
            char name[32];
            std::snprintf(name, sizeof(name), "strip-%02d", frame);
            render(name);
        }
        return ok ? 0 : 1;
    }

    if (const char *reel = std::getenv("HUI_REEL"))
    {
        constexpr int kEvery = 3; // 60 Hz simulated, 20 frames per second recorded
        hui::save::ensure_directory(reel);
        Recorder recorder(reel, width, height, 60 / kEvery);
        const auto record = [&]()
        {
            shell.compose(renderer);
            shaper.upload(renderer.batch());
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            renderer.present(framebuffer, width, height);
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            recorder.frame(pixels.data());
        };
        hui::InputFrame idle;
        idle.connected = true;
        long count = 0;
        if (std::getenv("HUI_REEL_SWITCH") != nullptr)
        {
            // R1 through every design, then the info panel: the app in one clip.
            shell.show(0, false);
            for (std::size_t i = 0; i <= shell.concept_count(); ++i)
            {
                for (int frame = 0; frame < 66; ++frame, ++count)
                {
                    hui::InputFrame input = idle;
                    if (frame == 0 && i > 0)
                        input.pressed = hui::action_bit(hui::Action::page_next);
                    shell.update(input, kDt);
                    if (count % kEvery == 0)
                        record();
                }
            }
            recorder.close("switcher");
            return 0;
        }
        const bool split = std::getenv("HUI_REEL_SPLIT") != nullptr;
        hui::app::Tour tour(shell, only);
        std::size_t design = shell.current();
        char name[96];
        while (!tour.finished() && count < 60 * 60 * 60)
        {
            const hui::InputFrame input = tour.step(kDt);
            if (!split && shell.current() != design)
            {
                std::snprintf(name, sizeof(name), "%s", shell.concept_at(design).info().id);
                recorder.close(name);
                design = shell.current();
            }
            shell.update(input, kDt);
            if (count % kEvery == 0)
                record();
            ++count;
            if (!tour.capture().empty())
            {
                if (split)
                    recorder.close(tour.capture());
                tour.capture_done();
            }
        }
        if (!split)
            recorder.close(shell.concept_at(design).info().id);
        return 0;
    }

    hui::app::Tour tour(shell, only);
    if (tour.finished())
    {
        std::fprintf(stderr, "no design named '%s'\n", only.c_str());
        return 2;
    }
    bool settings_dropdown_captured = false;
    long frames = 0;
    while (!tour.finished() && frames < 60 * 60 * 60)
    {
        const hui::InputFrame input = tour.step(kDt);
        // Nothing is presented here, so the numbers a console would measure
        // are stood in for: 60 Hz with a little jitter and a rare long frame.
        hui::app::Telemetry &telemetry = shell.telemetry();
        const float jitter = static_cast<float>((frames * 7919) % 97) / 97.0f;
        telemetry.push(16.3f + jitter * 0.8f + (frames % 211 == 0 ? 5.5f : 0.0f));
        telemetry.fps = 59.9f;
        telemetry.average_ms = 16.7f;
        telemetry.voices = static_cast<int>(frames / 40 % 4);
        telemetry.draw_calls = renderer.last_draw_calls();
        telemetry.instances = renderer.last_instances();
        shell.update(input, kDt);
        ++frames;
        if (!tour.capture().empty())
        {
            discord::sample_picture(snapshot, tour.capture()); // states only the input cannot reach
            render(tour.capture());
            if (tour.capture() == "01-Dcord-voice-room")
            {
                // HUI_STAGE=<folder>: the call with more and more people, and a stream large (draw_stage).
                if (const char *folder = std::getenv("HUI_STAGE"))
                {
                    draw_stage(folder, shell, snapshot, renderer, render);
                    return ok ? 0 : 1;
                }
                const auto before_golive = snapshot;
                const auto step = [&](hui::Direction nav, std::uint32_t pressed = 0) {
                    hui::InputFrame input;
                    input.connected = true;
                    input.nav = nav;
                    input.pressed = pressed;
                    shell.update(input, kDt);
                };
                const auto confirm = hui::action_bit(hui::Action::confirm);
                const auto back = hui::action_bit(hui::Action::back);
                step(hui::Direction::up);
                step(hui::Direction::up); // a speaker in the top row
                render("01-Dcord-voice-faces");
                step(hui::Direction::none, confirm);
                step(hui::Direction::left);
                step(hui::Direction::left);
                render("01-Dcord-voice-person-80");
                step(hui::Direction::down);
                step(hui::Direction::none, confirm);
                step(hui::Direction::none, back);
                render("01-Dcord-voice-person-muted");
                auto &seats = snapshot.seats[snapshot.voice.channel_id];
                for (const char *name : {"Kai", "Noor", "Leo", "Bea", "Arun", "Max", "Sora"})
                {
                    discord::User user;
                    user.id = user.name = name;
                    user.art = static_cast<int>(seats.size() % 12);
                    snapshot.friends.push_back(user);
                    seats.push_back({user.id});
                }
                snapshot.voice.member_count = static_cast<int>(seats.size());
                step(hui::Direction::none, hui::action_bit(hui::Action::page_next));
                render("01-Dcord-voice-19-scrolled");
                step(hui::Direction::none, back);
                snapshot = before_golive;
                snapshot.voice.backend = "wireless";
                snapshot.voice.rp_dummy = {};
                for (int press = 0; press < 3; ++press) step(hui::Direction::right);
                snapshot.prefs.golive_method = 1;
                step(hui::Direction::none, confirm);
                render("01-Dcord-golive-setup");
                step(hui::Direction::none, back);
                for (int press = 0; press < 3; ++press) step(hui::Direction::left);
                snapshot = before_golive;
            }
            if (tour.capture() == "01-Dcord-voice-audio" || tour.capture() == "01-Dcord-dm-actions" ||
                tour.capture() == "01-Dcord-chat-channels-dock")
            {
                const auto before = snapshot;
                const bool chat = tour.capture() == "01-Dcord-dm-actions";
                const auto step = [&](hui::Direction nav, std::uint32_t pressed = 0) {
                    hui::InputFrame input;
                    input.connected = true;
                    input.nav = nav;
                    input.pressed = pressed;
                    shell.update(input, kDt);
                };
                const auto confirm = hui::action_bit(hui::Action::confirm);
                snapshot.voice.muted = snapshot.voice.deafened = true;
                if (chat) // the message as mine: Delete, asked once more
                {
                    for (auto &[channel, list] : snapshot.messages)
                        for (auto &message : discord::edit_messages(snapshot, channel))
                            message.author_id = snapshot.me.id;
                    for (int i = 0; i < 3; ++i) step(hui::Direction::down);
                    step(hui::Direction::none, confirm);
                }
                else
                {
                    snapshot.voice.broadcast = "live";
                    snapshot.bt.name = "WH-1000XM5 Wireless Noise Cancelling";
                    snapshot.prefs.speaker = snapshot.prefs.microphone = 3;
                }
                render(tour.capture() + "-tight");
                snapshot = before;
                if (chat) // out of the menu and in again, as the tour left it
                {
                    step(hui::Direction::none, hui::action_bit(hui::Action::back));
                    step(hui::Direction::none, confirm);
                }
            }
            if (tour.capture() == "01-Dcord-settings-overlay-dropdown")
                settings_dropdown_captured = true;
            tour.capture_done();
        }
        else
        {
            shell.rehearse(); // as on the console, every frame is drawn
        }
    }
    if ((only.empty() || only == "Dcord") && !settings_dropdown_captured)
    {
        std::fprintf(stderr, "tour missed 01-Dcord-settings-overlay-dropdown.png\n");
        ok = false;
    }
    std::fprintf(stderr, "tour: %ld frames simulated\n", frames);
    return ok ? 0 : 1;
}
