// SPDX-License-Identifier: AGPL-3.0-or-later
// The language lookup: which language is shown, plural forms, placeholders, English fallback.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/languages.h"
#include "../src/plain_letters.h"
#include "core/i18n.hpp"

static void styled_letters()
{
    const auto plain = [](const char *in) {
        char out[128];
        plain_letters(in, out, sizeof out);
        return std::string(out);
    };
    assert(plain("𝗟𝗦 • 𝗠𝗘𝗘𝗧𝗦") == "LS • MEETS" && plain("𝒆𝓶𝔪𝕒 𝟗𝟶") == "emma 90");
    assert(plain("ꜱᴍᴀʟʟ 🆇 ℋℯ") == "SMALL X He");
    assert(plain("1️⃣ 𓆩ᶜʰᵃᵗ𓆪") == "1\xef\xb8\x8f chat");
    // Real scripts, emoji, plain and broken text stay as they are.
    for (const char *same : {"Größe Привет Żółć 日本語 العربية", "🅰🅱🎮👨‍👩‍👧", "", "a\xf0\x9d", "\x9d\xe1z", "\xf8\x9d\x90\x80", "\xe0\x89\xa2"})
        assert(plain(same) == same);
    // A name of nothing but decorations is still a name.
    assert(plain("𓆩𓆪") == "𓆩𓆪");
    char wings[] = "𓆩𓆪";
    plain_letters(wings, wings, sizeof wings);
    assert(!std::strcmp(wings, "𓆩𓆪"));
    plain_letters("𓆩𓆪", wings, 7);
    assert(!std::strcmp(wings, "𓆩"));
    // Cut between letters, and in place.
    char small[4] = "";
    plain_letters("𝗟𝗦𝗠𝗘", small, sizeof small);
    assert(!std::strcmp(small, "LSM"));
    plain_letters("abé", small, sizeof small);
    assert(!std::strcmp(small, "ab"));
    char same[] = "x 𝗟𝗦 é";
    plain_letters(same, same, sizeof same);
    assert(!std::strcmp(same, "x LS é"));
}

int main()
{
    styled_letters();
    using namespace hui::i18n;
    // Every number the console may report gives a language we have; unknown ones give English.
    for (int sce = -5; sce < 60; ++sce)
    {
        set_system_language(sce);
        assert(language() >= LANGUAGE_ENGLISH && language() < LANGUAGE_COUNT);
    }
    const struct { int sce; const char *off; } console[] = {{1, "Off"}, {18, "Off"}, {0, "Off"}, {99, "Off"}, {3, "No"}, {20, "No"}};
    for (const auto &c : console)
    {
        set_system_language(c.sce);
        assert((language() == LANGUAGE_ENGLISH) == !std::strcmp(c.off, "Off"));
    }
    // The setting wins over the console; a value of a newer version follows the console.
    set_system_language(3);
    const int spanish = language();
    set_choice(LANGUAGE_ENGLISH);
    assert(language() == LANGUAGE_ENGLISH && !std::strcmp(T("Settings"), "Settings"));
    for (int bad : {-1, int(LANGUAGE_COUNT), 1000})
    {
        set_choice(bad);
        assert(language() == spanish);
    }
    set_choice(LANGUAGE_AUTOMATIC);
    assert(std::strcmp(T("Settings"), "Settings"));

    // Text without a translation, empty text and names pass through unchanged.
    assert(!std::strcmp(T("no such text"), "no such text") && T(std::string()).empty());
    assert(T(nullptr) == nullptr);

    // Placeholders: any order, unknown ones and braces in names stay.
    assert(fill("{1} of {0}", {"a", "b"}) == "b of a");
    assert(fill("{0}{2}{", {"{0}"}) == "{0}{2}{");
    assert(Tf("Call with {0}", {"{0} %s"}).find("{0} %s") != std::string::npos);

    // Every language: a count is always shown, and one entry per plural form exists.
    const char *const names[] = {LANGUAGE_NAMES};
    static_assert(sizeof names / sizeof *names == LANGUAGE_COUNT - LANGUAGE_ENGLISH);
    for (int now = LANGUAGE_ENGLISH; now < LANGUAGE_COUNT; ++now)
    {
        set_choice(now);
        for (long long n : {0LL, 1LL, 2LL, 5LL, 11LL, 12LL, 21LL, 22LL, 25LL, 101LL, 111LL, 1000000LL})
            assert(Tn("{0} person", "{0} people", n).find(std::to_string(n)) != std::string::npos);
        assert(Tn("{0} member", "{0} members", 1200, "1.2K").find("1.2K") != std::string::npos);
    }
    set_choice(LANGUAGE_ENGLISH);
    assert(Tn("{0} person", "{0} people", 1) == "1 person" && Tn("{0} person", "{0} people", 0) == "0 people");
    // Polish and Russian have three forms: 1, 2-4, 5 and up, with the teens in the last.
    for (int now = LANGUAGE_ENGLISH; now < LANGUAGE_COUNT; ++now)
        if (!std::strcmp(names[now - 1], "Polski") || !std::strcmp(names[now - 1], "Русский"))
        {
            set_choice(now);
            const auto word = [](long long n) { return Tn("{0} person", "{0} people", n).substr(std::to_string(n).size()); };
            assert(word(1) != word(2) && word(2) == word(4) && word(5) == word(12) && word(22) == word(2));
        }
    std::puts("i18n: ok");
}
