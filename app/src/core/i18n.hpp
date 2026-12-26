// ps5-discord - The interface in the user's language.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Text is written in English in the code and looked up here by that English text. A
// string with no translation stays in English, so a missing entry never hides text.
// Translations live in tools/i18n/po (one gettext file per language); tools/i18n/gen.py
// turns them into i18n_tables.cpp and checks that none is missing.

#pragma once

#include <initializer_list>
#include <string>
#include <string_view>

namespace hui::i18n
{

// The console's language as sceSystemServiceParamGetInt(1) reports it; anything unknown is
// English. The app uses it until the core has sent the user's Language setting.
void set_system_language(int sce_language);
// The Language setting: 0 follows the console, others are the numbers of src/languages.h.
void set_choice(int choice);
// The language in use (src/languages.h).
int language();

// The translation of an English text, or the text itself.
const char *tr(const char *english);
std::string tr(const std::string &english);
// The right plural form for a count, before its {0} is filled in.
std::string plural(const char *one, const char *many, long long count);
// Replaces {0}, {1}... A translation may use them in any order.
std::string fill(std::string_view pattern, std::initializer_list<std::string> values);

} // namespace hui::i18n

// Marks text the user sees. Functions, not macros: libraries use T as a template parameter.
inline const char *T(const char *text)
{
    return hui::i18n::tr(text);
}
inline std::string T(const std::string &text)
{
    return hui::i18n::tr(text);
}
// A sentence with names or numbers in it: Tf("Call with {0}", {name}). Never glue sentences
// from pieces: word order differs between languages.
inline std::string Tf(const char *pattern, std::initializer_list<std::string> values)
{
    return hui::i18n::fill(hui::i18n::tr(pattern), values);
}
// A counted text: Tn("{0} person", "{0} people", n). `shown` replaces the plain number.
inline std::string Tn(const char *one, const char *many, long long count, const std::string &shown = {})
{
    return hui::i18n::fill(hui::i18n::plural(one, many, count), {shown.empty() ? std::to_string(count) : shown});
}
// Marks text that must stay English where it is written (constant tables, problem ids that are
// compared) and goes through T() where it is drawn.
constexpr const char *TN(const char *text)
{
    return text;
}
