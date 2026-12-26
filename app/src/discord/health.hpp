// ps5-discord - System checks from the core's loopback /api/health.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>


namespace discord
{

enum class HealthStatus : std::uint8_t
{
    running,
    ok,
    warn,
    block,
    info, // nothing to fix and nothing running, e.g. a test nobody has started
};

struct HealthCheck
{
    std::string id;
    HealthStatus status = HealthStatus::warn;
    std::string detail;
    std::string fix; // core action hint, retained even when this app does not know it
};

struct Health
{
    bool running = false;
    std::int64_t finished_ms = 0;
    std::vector<HealthCheck> checks; // wire order; the caller may prepend the core row
    bool valid = false;
};

// Invalid envelopes retain usable rows but count as still running, so they cannot
// authorize Continue nor, alone, put the screen up for a signed-in user. Missing detail/fix
// are empty; unknown status strings are warnings, so newer cores remain readable.
// Takes the reply body: keeping json.hpp out of this header (model.hpp includes it)
// lets client.cpp install its JSON_ASSERT hook before the library's first include.
Health parse_health(const std::string &body);
bool blocks(const Health &health);         // any block row; an unread reply is not a block
bool warns(const Health &health);          // any warning row
bool untested(const Health &health);       // a row that waits for the user's own test (Go Live's encoder)
bool checks_running(const Health &health); // unread, envelope or any non-Go-Live row still running

std::string health_check_title(const std::string &id);
// Only explicit failures block; unread health remains in progress.
HealthCheck core_health_check(bool health_valid, const std::string &core_error);

} // namespace discord
