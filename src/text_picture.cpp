// SPDX-License-Identifier: AGPL-3.0-or-later
// Text the console's font cannot draw, as a picture for the overlay. The layout is the app's own
// (app/src/gfx: HarfBuzz and stb_truetype), drawn in memory instead of by the GPU.
#include "text_picture.h"

#include "gfx/font.hpp"
#include "gfx/shaper.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <pthread.h>
#include <string>
#include <vector>
#include <zlib.h>

namespace
{

using hui::gfx::Font;
using hui::gfx::GlyphQuad;
using hui::gfx::Shaper;

constexpr int kScale = 2;

// In the order they are asked for a letter. Read only once a text needs them.
constexpr const char *kFonts[] = {
    "NotoSans-Regular.ttf",          "NotoEmoji-Regular.ttf",        "NotoSansMalayalam-Regular.ttf",
    "NotoSansDevanagari-VF.ttf",     "NotoSansTamil-VF.ttf",         "NotoSansKannada-VF.ttf",
    "NotoSansTelugu-VF.ttf",         "NotoSansBengali-VF.ttf",       "NotoSansGujarati-Regular.ttf",
    "NotoSansGurmukhi-Regular.ttf",  "NotoSansOriya-Regular.ttf",    "NotoSansSinhala-Regular.ttf",
    "NotoSansArabic-Regular.ttf",    "NotoSansHebrew-Regular.ttf",   "NotoSansThaana-Regular.ttf",
    "NotoSansArmenian-Regular.ttf",  "NotoSansGeorgian-Regular.ttf", "NotoSansEthiopic-Regular.ttf",
    "NotoSansKhmer-Regular.ttf",     "NotoSansLao-Regular.ttf",      "Padauk-Regular.ttf",
    "NotoSansSymbols-Regular.ttf",   "NotoSansSymbols2-Regular.ttf", "NotoSansMath-Regular.ttf",
    "/preinst/common/font/SSTThai-Roman.otf",      "/preinst/common/font/SSTJpPro-Regular.otf",
    "/preinst/common/font/DFHEI5-SONY.ttf",        "/preinst/common/font/YoonGothicProSIE760.otf",
};

bool read_font(const std::string &path, std::string *data)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return false;
    char part[16384];
    for (std::size_t n; data->size() < (24u << 20) && (n = std::fread(part, 1, sizeof part, f)) > 0;)
        data->append(part, n);
    const bool ok = std::ferror(f) == 0 && !data->empty();
    std::fclose(f);
    return ok;
}

struct Engine
{
    Shaper shaper;
    Font font; // empty: every letter comes from the shaper's faces
    bool loaded[std::size(kFonts)] = {};

    Engine()
    {
        font.set_shaper(&shaper);
    }

    // Loads faces until every letter has one, or none is left. A font that could not be read is
    // tried again for the next text.
    void cover(std::string_view text, const char *folder)
    {
        bool tried[std::size(kFonts)] = {};
        for (std::size_t at = 0; at < text.size();)
        {
            const std::uint32_t c = hui::gfx::next_codepoint(text, &at);
            for (std::size_t i = 0; c >= 0x20 && i < std::size(kFonts) && shaper.face_for(c) < 0; ++i)
            {
                const std::string name = kFonts[i];
                std::string data;
                if (loaded[i] || tried[i])
                    continue;
                tried[i] = true;
                loaded[i] = read_font(name[0] == '/' ? name : std::string(folder) + "/" + name, &data) &&
                            shaper.add_face(std::move(data));
                if (loaded[i])
                    font.set_shaper(&shaper); // forgets lines measured without this face
            }
        }
    }
};

void put32(std::string &out, std::uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<char>(v >> shift));
}

void chunk(std::string &out, const char *kind, const std::string &data)
{
    put32(out, static_cast<std::uint32_t>(data.size()));
    const std::string body = kind + data;
    out += body;
    put32(out, static_cast<std::uint32_t>(crc32(0, reinterpret_cast<const Bytef *>(body.data()), static_cast<uInt>(body.size()))));
}

// Pixels of one colour with this coverage. 0 on success.
int write_png(const std::vector<std::uint8_t> &cover, int w, int h, int rgb, FILE *out)
{
    std::string raw;
    raw.reserve(static_cast<std::size_t>(w * 4 + 1) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y)
    {
        raw.push_back(0); // no filter
        for (int x = 0; x < w; ++x)
        {
            for (int shift = 16; shift >= 0; shift -= 8)
                raw.push_back(static_cast<char>(rgb >> shift));
            raw.push_back(static_cast<char>(cover[static_cast<std::size_t>(y * w + x)]));
        }
    }
    z_stream z{};
    if (deflateInit(&z, 6) != Z_OK)
        return -1;
    std::string packed(deflateBound(&z, static_cast<uLong>(raw.size())), '\0');
    z.next_in = reinterpret_cast<Bytef *>(raw.data());
    z.avail_in = static_cast<uInt>(raw.size());
    z.next_out = reinterpret_cast<Bytef *>(packed.data());
    z.avail_out = static_cast<uInt>(packed.size());
    const int done = deflate(&z, Z_FINISH);
    packed.resize(z.total_out);
    deflateEnd(&z);
    if (done != Z_STREAM_END)
        return -1;
    std::string size;
    put32(size, static_cast<std::uint32_t>(w));
    put32(size, static_cast<std::uint32_t>(h));
    size.append("\x08\x06\x00\x00\x00", 5); // 8 bits, RGBA
    std::string png("\x89PNG\r\n\x1a\n", 8);
    chunk(png, "IHDR", size);
    chunk(png, "IDAT", packed);
    chunk(png, "IEND", "");
    return std::fwrite(png.data(), 1, png.size(), out) == png.size() ? 0 : -1;
}

// The overlay's texts and the menu's come from different threads.
pthread_mutex_t engine_mu = PTHREAD_MUTEX_INITIALIZER;
struct Hold
{
    Hold() { pthread_mutex_lock(&engine_mu); }
    ~Hold() { pthread_mutex_unlock(&engine_mu); }
};

} // namespace

static Engine *engine_for(std::string_view text, const char *fonts)
{
    static Engine *const engine = new Engine;
    engine->cover(text, fonts);
    engine->shaper.per_frame = 1 << 20; // no frames here: every letter at once
    engine->shaper.new_frame();
    return engine;
}

int text_picture_wrap(const char *text, const text_box *box, const char *fonts, char (*lines)[TEXT_PICTURE_BYTES + 1],
                      int cap, int cut)
{
    const Hold hold;
    int n = 0, left = 0;
    const std::vector<std::string> all = engine_for(text, fonts)->font.wrap(text, box->size * kScale, box->w * kScale);
    for (const std::string &line : all)
    {
        if (n >= cap && cut) // drawing ends it with an ellipsis when it is too wide; short lines may fit
        {
            left = static_cast<int>(all.size()) - cap;
            std::string longer = std::string(lines[cap - 1]) + " " + line;
            if (left > 1 || longer.size() > TEXT_PICTURE_BYTES)
            {
                std::size_t end = std::min<std::size_t>(longer.size(), TEXT_PICTURE_BYTES - 3);
                while (end < longer.size() && end > 0 && (static_cast<unsigned char>(longer[end]) & 0xc0) == 0x80)
                    --end; // not inside a letter
                longer.replace(end, std::string::npos, "\xe2\x80\xa6");
            }
            std::snprintf(lines[cap - 1], TEXT_PICTURE_BYTES + 1, "%s", longer.c_str());
            break;
        }
        if (n >= cap || line.size() > TEXT_PICTURE_BYTES)
            return -1;
        std::snprintf(lines[n++], TEXT_PICTURE_BYTES + 1, "%s", line.c_str());
    }
    return n;
}

int text_picture_draw(const char *text, const text_box *shape, int rgb, const char *fonts, FILE *out, int *width)
{
    const Hold hold;
    std::size_t n = strnlen(text, TEXT_PICTURE_BYTES);
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80)
        --n; // not inside a letter
    Engine *const engine = engine_for({text, n}, fonts);

    const text_box &box = *shape;
    const int h = box.h * kScale;
    int w = box.w * kScale;
    const float size = static_cast<float>(box.size * kScale);
    const std::string_view all{text, n};
    std::size_t tail = all.rfind(TEXT_PICTURE_LTR " +");
    if (tail == std::string_view::npos || n - tail > 12 || all.find_first_not_of("0123456789", tail + 5) != std::string_view::npos)
        tail = n;
    const std::string_view end = all.substr(tail);
    const std::string line = engine->font.fit(all.substr(0, tail), size, static_cast<float>(w) - engine->font.measure(end, size)) + std::string(end);
    std::vector<GlyphQuad> quads;
    for (int pass = 0; pass < 2; ++pass) // the first can start the glyph atlas over; then every letter is in it
    {
        quads.clear();
        // Where the console's labels put their first line: its ascent below the box's top.
        engine->font.layout(line, 0.0f, std::round(size * 1.06f), size, hui::gfx::Align::left, quads);
    }
    if (width != nullptr)
    {
        float end = 0.0f;
        for (const GlyphQuad &q : quads)
            end = std::max(end, q.x1);
        *width = std::clamp((static_cast<int>(std::ceil(end)) + kScale) / kScale, 1, static_cast<int>(box.w));
        w = *width * kScale;
    }
    std::vector<std::uint8_t> cover(static_cast<std::size_t>(w * h), 0);
    const std::vector<std::uint8_t> &atlas = engine->shaper.atlas();
    const int side = Shaper::kAtlasSide;
    for (const GlyphQuad &q : quads)
    {
        const int x0 = std::max(0, static_cast<int>(std::floor(q.x0))), x1 = std::min(w, static_cast<int>(std::ceil(q.x1)));
        const int y0 = std::max(0, static_cast<int>(std::floor(q.y0))), y1 = std::min(h, static_cast<int>(std::ceil(q.y1)));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
            {
                // The distance to the letter's edge, between the atlas's pixels.
                const float u = (q.u0 + (q.u1 - q.u0) * (static_cast<float>(x) + 0.5f - q.x0) / (q.x1 - q.x0)) * static_cast<float>(side) - 0.5f;
                const float v = (q.v0 + (q.v1 - q.v0) * (static_cast<float>(y) + 0.5f - q.y0) / (q.y1 - q.y0)) * static_cast<float>(side) - 0.5f;
                const int ax = std::clamp(static_cast<int>(std::floor(u)), 0, side - 2), ay = std::clamp(static_cast<int>(std::floor(v)), 0, side - 2);
                const float fx = std::clamp(u - static_cast<float>(ax), 0.0f, 1.0f), fy = std::clamp(v - static_cast<float>(ay), 0.0f, 1.0f);
                const auto at = [&](int dx, int dy) { return static_cast<float>(atlas[static_cast<std::size_t>((ay + dy) * side + ax + dx)]); };
                const float d = (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy;
                const float a = std::clamp((d - 128.0f) / 128.0f * q.range + 0.5f + (box.bold ? size * 0.018f : 0.0f), 0.0f, 1.0f);
                std::uint8_t &c = cover[static_cast<std::size_t>(y * w + x)];
                c = std::max(c, static_cast<std::uint8_t>(a * 255.0f + 0.5f));
            }
    }
    return write_png(cover, w, h, rgb, out);
}
