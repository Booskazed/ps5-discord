// ps5-discord - The interface in the user's language.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "core/i18n.hpp"

#include <atomic>
#include <unordered_map>

#include "../../../src/languages.h"
#include "core/i18n_tables.hpp"

namespace hui::i18n
{

namespace
{

// Atomic: the client's thread applies the setting while the screens draw.
std::atomic<int> system_language{LANGUAGE_ENGLISH};
std::atomic<int> chosen{LANGUAGE_AUTOMATIC};

const char *find(std::string_view english, int now)
{
    if (now == LANGUAGE_ENGLISH || english.empty())
        return nullptr;
    static const std::unordered_map<std::string_view, const Entry *> index = [] {
        std::unordered_map<std::string_view, const Entry *> map;
        map.reserve(kEntryCount);
        for (std::size_t i = 0; i < kEntryCount; ++i)
            map.emplace(kEntries[i].english, &kEntries[i]);
        return map;
    }();
    const auto it = index.find(english);
    return it == index.end() ? nullptr : it->second->text[now - LANGUAGE_FIRST_TRANSLATED];
}

} // namespace

void set_system_language(int sce_language)
{
    system_language = language_of_console(sce_language);
}

void set_choice(int choice)
{
    chosen = choice > LANGUAGE_AUTOMATIC && choice < LANGUAGE_COUNT ? choice : LANGUAGE_AUTOMATIC;
}

int language()
{
    const int choice = chosen;
    return choice == LANGUAGE_AUTOMATIC ? system_language.load() : choice;
}

const char *tr(const char *english)
{
    if (english == nullptr)
        return english;
    const char *found = find(english, language());
    return found != nullptr ? found : english;
}

std::string tr(const std::string &english)
{
    const char *found = find(english, language());
    return found != nullptr ? std::string(found) : english;
}

std::string plural(const char *one, const char *many, long long count)
{
    const unsigned long long n = count < 0 ? 0ull - static_cast<unsigned long long>(count)
                                           : static_cast<unsigned long long>(count);
    // The table keeps form k of a counted text under "<one>\x01k" (gen.py).
    const int now = language(); // once: another thread may change it between form and text
    std::string key = one;
    key += '\x01';
    key += static_cast<char>('0' + plural_form(now, n));
    const char *found = find(key, now);
    return found != nullptr ? found : n == 1 ? one : many;
}

std::string fill(std::string_view pattern, std::initializer_list<std::string> values)
{
    std::string out;
    for (std::size_t i = 0; i < pattern.size(); ++i)
    {
        if (pattern[i] == '{' && i + 2 < pattern.size() && pattern[i + 2] == '}' && pattern[i + 1] >= '0' &&
            static_cast<std::size_t>(pattern[i + 1] - '0') < values.size())
        {
            out += values.begin()[pattern[i + 1] - '0'];
            i += 2;
        }
        else
            out += pattern[i];
    }
    return out;
}

} // namespace hui::i18n
