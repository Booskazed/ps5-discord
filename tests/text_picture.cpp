// SPDX-License-Identifier: AGPL-3.0-or-later
// The overlay's text pictures (src/text_picture.cpp), drawn with the app's fonts.
//   text-picture-test                       the checks
//   text-picture-test <folder> <lines.txt>  draws each "label<tab>text" line into <folder>/<n>.png
#include "text_picture.h"

#include "third_party/stb/stb_image.h"

#undef NDEBUG
#include <cassert>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static const char *const kFolder = "app/assets/fonts";

static std::vector<unsigned char> draw(const char *text, int style)
{
    FILE *f = std::tmpfile();
    assert(f && text_picture_draw(text, &kTextBoxes[style], 0xffffff, kFolder, f, nullptr) == 0);
    std::vector<unsigned char> png(static_cast<std::size_t>(std::ftell(f)));
    std::rewind(f);
    assert(std::fread(png.data(), 1, png.size(), f) == png.size());
    std::fclose(f);
    int w = 0, h = 0, n = 0;
    unsigned char *pixels = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &n, 4);
    assert(pixels && w == kTextBoxes[style].w * 2 && h == kTextBoxes[style].h * 2 && n == 4);
    std::vector<unsigned char> cover;
    for (int i = 0; i < w * h; ++i)
    {
        assert(pixels[i * 4] == 255 && pixels[i * 4 + 1] == 255 && pixels[i * 4 + 2] == 255);
        cover.push_back(pixels[i * 4 + 3]);
    }
    stbi_image_free(pixels);
    return cover;
}

// The first and last column with ink; every row of the box's edge must be clear of it.
static void ink(const std::vector<unsigned char> &cover, int style, int *first, int *last)
{
    const int w = kTextBoxes[style].w * 2, h = kTextBoxes[style].h * 2;
    *first = w;
    *last = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (cover[static_cast<std::size_t>(y * w + x)] > 100)
            {
                assert(y > 0 && y < h - 1); // nothing is cut off above or below
                *first = x < *first ? x : *first;
                *last = x > *last ? x : *last;
            }
}

int main(int argc, char **argv)
{
    if (argc == 3)
    {
        std::ifstream in(argv[2]);
        std::string line;
        for (int n = 0; std::getline(in, line); ++n)
        {
            const std::string text = line.substr(line.find('\t') + 1);
            FILE *f = std::fopen((std::string(argv[1]) + "/" + std::to_string(n) + ".png").c_str(), "wb");
            assert(f && text_picture_draw(text.c_str(), &kTextBoxes[std::stoi(line)], 0xffffff, kFolder, f, nullptr) == 0 && std::fclose(f) == 0);
        }
        return 0;
    }
    char key[TEXT_PICTURE_KEY];
    // What the console draws itself, and what it cannot.
    for (const char *text : {"", "Hello", "Größe Żółć ığüş", "Привет", "γεια", "日本語 한국어 中文", "ไทย", "العربية", "🎮 🔥", "\xe0", "\xd7"})
        assert(!text_picture_key(text, TEXT_CHAT, key));
    for (const char *text : {"മലയാളം", "हिन्दी", "தமிழ்", "తెలుగు", "ಕನ್ನಡ", "বাংলা", "ગુજરાતી", "ਪੰਜਾਬੀ", "ଓଡ଼ିଆ", "සිංහල",
                             "עברית", "کھیلیں گے", "မြန်မာ", "ລາວ", "ខ្មែរ", "ქართული", "հայերեն", "አማርኛ", "ok രാത്രി"})
    {
        assert(text_picture_key(text, TEXT_CHAT, key));
        for (int style = 0; style < TEXT_STYLES; ++style)
        {
            int first, last;
            ink(draw(text, style), style, &first, &last);
            assert(first < 20 && last > first + 20 && last < kTextBoxes[style].w * 2);
        }
    }
    // A long line ends in an ellipsis inside the box; a cut or broken letter does no harm.
    std::string longest;
    while (longest.size() < 1000)
        longest += "രാത്രി ";
    int first, last;
    ink(draw(longest.c_str(), TEXT_CHAT), TEXT_CHAT, &first, &last);
    assert(last > 600 && last < 774);
    draw("\xe0\xb4", TEXT_CHAT);
    // A whole message breaks into lines that need no ellipsis, and none is lost.
    static char lines[64][TEXT_PICTURE_BYTES + 1];
    const int count = text_picture_wrap(longest.c_str(), &kTextBoxes[TEXT_READER], kFolder, lines, 64, 0);
    std::size_t bytes = 0;
    for (int i = 0; i < count; ++i)
    {
        bytes += std::strlen(lines[i]) + 1;
        assert(!std::strstr(lines[i], "\xe2\x80\xa6") && text_picture_key(lines[i], TEXT_READER, key));
        ink(draw(lines[i], TEXT_READER), TEXT_READER, &first, &last);
        assert(last < 942);
    }
    assert(count > 5 && bytes + 2 >= longest.size() && text_picture_wrap(longest.c_str(), &kTextBoxes[TEXT_READER], kFolder, lines, 3, 0) == -1);
    draw("", TEXT_CHAT);
    // The menu's: two lines of a long one, the second cut by an ellipsis; the picture ends with the text.
    const text_box menu = {1045, 43, 24, 0};
    assert(text_picture_wrap(longest.c_str(), &menu, kFolder, lines, 2, 1) == 2);
    // Short lines that end early still say that more follows.
    assert(text_picture_wrap("ക\nഖ\nഗ\nഘ", &menu, kFolder, lines, 2, 1) == 2 && !std::strcmp(lines[1], "ഖ ഗ\xe2\x80\xa6"));
    assert(text_picture_wrap("ക\nഖ", &menu, kFolder, lines, 2, 1) == 2 && !std::strcmp(lines[1], "ഖ"));
    // At the end of the buffer too, the last letter stays whole.
    std::string narrow;
    while (narrow.size() < 3000)
        narrow += "\u0d15\u200b";
    for (const char *start : {"", "a", "ab"})
    {
        assert(text_picture_wrap((start + narrow).c_str(), &menu, kFolder, lines, 1, 1) == 1);
        std::size_t end = std::strlen(lines[0]);
        assert(end <= TEXT_PICTURE_BYTES && !std::strcmp(lines[0] + end - 3, "\xe2\x80\xa6"));
        const unsigned char *last_letter = reinterpret_cast<const unsigned char *>(lines[0]) + end - 6;
        assert((*last_letter & 0xf0) == 0xe0 || last_letter[2] < 0x80);
    }
    text_picture_wrap(longest.c_str(), &menu, kFolder, lines, 2, 1);
    const char *const samples[] = {"രാത്രി", "ערב", lines[0], lines[1]};
    for (const char *text : samples)
    {
        int width = 0;
        FILE *f = std::tmpfile();
        assert(f && text_picture_draw(text, &menu, 0x5ce698, kFolder, f, &width) == 0);
        unsigned char png[29];
        std::rewind(f);
        assert(std::fread(png, 1, sizeof png, f) == sizeof png && (png[18] << 8 | png[19]) == width * 2 && png[23] == 86);
        std::fclose(f);
        assert(text == lines[0] || text == lines[1] ? width > 900 && width <= 1045 : width > 20 && width < 90);
    }
    // A left-to-right mark ends the Hebrew name: the count after it stays at the right.
    assert(draw("Mira, דנה\u200e +3", TEXT_PEOPLE) != draw("Mira, דנה +3", TEXT_PEOPLE));
    // Cut to the box, a list of people keeps its count: other counts, other last columns.
    const std::string many = std::string(TEXT_PICTURE_LTR) + "דנה, അഭിരാം കൃഷ്ണൻ, ശ്രീകുമാർ നമ്പൂതിരി, കൂട്ടുകാരൻ" + TEXT_PICTURE_LTR + " +";
    const std::vector<unsigned char> one = draw((many + "1").c_str(), TEXT_PEOPLE), eight = draw((many + "8").c_str(), TEXT_PEOPLE);
    ink(one, TEXT_PEOPLE, &first, &last);
    assert(one != eight && last > 700);
    // Enough different letters to start the glyph atlas over: a line still comes out the same.
    const std::vector<unsigned char> before = draw("മച്ചാനേ ഇന്ന് രാത്രി", TEXT_CHAT);
    for (unsigned c = 0x1200; c < 0x1380; c += 4)
    {
        std::string text;
        for (unsigned k = c; k < c + 4; ++k)
            text += {static_cast<char>(0xe0 | (k >> 12)), static_cast<char>(0x80 | ((k >> 6) & 63)), static_cast<char>(0x80 | (k & 63))};
        draw(text.c_str(), TEXT_MENTION);
    }
    for (unsigned c = 0x2190; c < 0x2bff; c += 4)
    {
        std::string text;
        for (unsigned k = c; k < c + 4; ++k)
            text += {static_cast<char>(0xe0 | (k >> 12)), static_cast<char>(0x80 | ((k >> 6) & 63)), static_cast<char>(0x80 | (k & 63))};
        draw(text.c_str(), TEXT_MENTION);
    }
    const std::vector<unsigned char> after = draw("മച്ചാനേ ഇന്ന് രാത്രി", TEXT_CHAT);
    for (std::size_t i = 0; i < before.size(); ++i) // its letters lie elsewhere in the atlas: rounding may differ
        assert(before[i] - after[i] <= 2 && after[i] - before[i] <= 2);
    std::puts("text pictures: ok");
    return 0;
}
