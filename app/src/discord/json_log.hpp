// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/ps5/system.hpp"

// Keep JSON's internal assertions visible without aborting the app.
inline void json_assert_failed(const char *what, int line)
{
    hui::sys::log("[CLIENT] json assert at json.hpp:%d: %s", line, what);
}
#define JSON_ASSERT(x) ((x) ? (void)0 : json_assert_failed(#x, __LINE__))
#include <nlohmann/json.hpp>
