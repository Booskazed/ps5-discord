// ps5-discord - Defensive, transport-free system check model.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "discord/health.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "core/i18n.hpp"
#include "discord/json_log.hpp"

namespace discord
{

namespace
{
using nlohmann::json;

std::string text(const json &j, const char *key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

HealthStatus status_of(const std::string &status)
{
    if (status == "running")
        return HealthStatus::running;
    if (status == "ok")
        return HealthStatus::ok;
    if (status == "block")
        return HealthStatus::block;
    return HealthStatus::warn;
}
} // namespace

namespace
{
Health parse_value(const json &j)
{
    Health out;
    if (!j.is_object())
        return out;

    const auto running = j.find("running");
    const auto finished = j.find("finished_ms");
    const auto checks = j.find("checks");
    out.valid = running != j.end() && running->is_boolean();
    if (out.valid)
        out.running = running->get<bool>();

    // Check before converting: JSON may carry floats, huge unsigned values, or NaN.
    bool have_finished = finished != j.end() && finished->is_number();
    if (have_finished)
    {
        const double value = finished->get<double>();
        have_finished = std::isfinite(value) && value >= 0.0 &&
                        value < static_cast<double>(std::numeric_limits<std::int64_t>::max()) &&
                        std::floor(value) == value;
        if (have_finished)
            out.finished_ms = static_cast<std::int64_t>(value);
    }
    out.valid = out.valid && have_finished;
    if (checks == j.end() || !checks->is_array())
    {
        out.valid = false;
        return out;
    }
    if (checks->empty())
        out.valid = false;
    for (const json &row : *checks)
    {
        if (!row.is_object())
        {
            out.valid = false;
            continue;
        }
        HealthCheck check;
        check.id = text(row, "id");
        check.detail = text(row, "detail");
        check.fix = text(row, "fix");
        const std::string status = text(row, "status");
        check.status = status_of(status);
        // Keep even unnamed/malformed objects: their detail may explain the failure.
        if (check.id.empty() || status.empty())
            out.valid = false;
        for (const char *key : {"detail", "fix"})
        {
            const auto field = row.find(key);
            if (field != row.end() && !field->is_null() && !field->is_string())
                out.valid = false;
        }
        out.checks.push_back(std::move(check));
    }
    return out;
}
} // namespace

Health parse_health(const std::string &body)
{
    return parse_value(json::parse(body, nullptr, false));
}

bool blocks(const Health &health)
{
    return std::any_of(health.checks.begin(), health.checks.end(),
                       [](const HealthCheck &c) { return c.status == HealthStatus::block; });
}

bool warns(const Health &health)
{
    return std::any_of(health.checks.begin(), health.checks.end(),
                       [](const HealthCheck &c) { return c.status == HealthStatus::warn; });
}

bool untested(const Health &health)
{
    return std::any_of(health.checks.begin(), health.checks.end(),
                       [](const HealthCheck &c) { return c.status == HealthStatus::info; });
}

bool checks_running(const Health &health)
{
    return health.running || !health.valid ||
           std::any_of(health.checks.begin(), health.checks.end(),
                       [](const HealthCheck &c) {
                           // The user's own encoder test must not hold Continue.
                           return c.id != "golive" && c.status == HealthStatus::running;
                       });
}

std::string health_check_title(const std::string &id)
{
    if (id == "core")
        return TN("Dcord core");
    if (id == "console_user")
        return TN("Console account");
    if (id == "install")
        return TN("App files");
    if (id == "clock")
        return TN("Date and time");
    if (id == "network")
        return TN("Internet and Discord");
    if (id == "storage")
        return TN("Saving sign-in");
    if (id == "voice")
        return TN("Call audio");
    if (id == "sound")
        return TN("Sound in Dcord");
    if (id == "overlay")
        return TN("Overlay");
    if (id == "headset")
        return TN("Headset");
    if (id == "golive")
        return TN("Go Live");
    if (id == "checks")
        return TN("System checks");
    return id.empty() ? TN("System check") : id;
}

HealthCheck core_health_check(bool health_valid, const std::string &core_error)
{
    if (!core_error.empty())
        return {"core", HealthStatus::block, core_error, "retry"};
    return {"core", health_valid ? HealthStatus::ok : HealthStatus::running, "", ""};
}

} // namespace discord
