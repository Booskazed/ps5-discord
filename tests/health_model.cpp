// SPDX-License-Identifier: AGPL-3.0-or-later
// Pure health parsing and core-row choices; no client, network or console.
#include "discord/health.hpp"

#include <cassert>
#include <limits>
#include <nlohmann/json.hpp>

namespace hui::sys
{
void log(const char *, ...) {}
}

namespace
{
// The parser takes reply bodies; these cases are easier to write as JSON values.
discord::Health parse_health(const nlohmann::json &value)
{
    return discord::parse_health(value.is_discarded() ? std::string("{") : value.dump());
}
} // namespace

int main()
{
    using namespace discord;
    using nlohmann::json;
    const json good = json::parse(R"({"running":false,"finished_ms":1796083200123,"checks":[
        {"id":"console_user","status":"ok","detail":"","fix":""},
        {"id":"install","status":"ok","detail":"","fix":""},
        {"id":"clock","status":"ok","detail":"","fix":""},
        {"id":"network","status":"ok","detail":"","fix":""},
        {"id":"storage","status":"ok","detail":"","fix":""}]})");
    Health health = parse_health(good);
    assert(health.valid && !health.running && health.finished_ms == 1796083200123);
    assert(health.checks.size() == 5 && health.checks[3].id == "network");
    assert(!blocks(health) && !warns(health) && !checks_running(health));

    json value = good;
    value["checks"][3] = {{"id", "network"},
                          {"status", "block"},
                          {"detail", "Allow remote-auth-gateway.discord.gg."},
                          {"fix", "retry"}};
    value["checks"][4]["status"] = "warn";
    health = parse_health(value);
    assert(health.valid && blocks(health) && warns(health));
    assert(health.checks[3].detail == "Allow remote-auth-gateway.discord.gg.");
    assert(health.checks[3].fix == "retry");

    value = good;
    value["running"] = true;
    health = parse_health(value);
    assert(checks_running(health) && !blocks(health));
    value["running"] = false;
    value["checks"][0]["status"] = "running";
    assert(checks_running(parse_health(value)));

    // Manual Go Live diagnostics must not hold Continue or hide other startup warnings.
    for (const char *detail : {"Not tested yet. Press Check again.",
                               "Testing the encoder. This takes a few seconds."})
    {
        health = parse_health(good);
        health.checks.push_back({"golive", *detail == 'N' ? HealthStatus::info : HealthStatus::running, detail, ""});
        assert(!warns(health) && !blocks(health) && !checks_running(health));
        assert(untested(health) == (*detail == 'N') && !untested(parse_health(good)));
        health.checks[4].status = HealthStatus::warn;
        assert(warns(health) && !blocks(health) && !checks_running(health));
        health.checks[0].status = HealthStatus::running;
        assert(checks_running(health));
        health.checks[0].status = HealthStatus::ok;
        health.running = true;
        assert(checks_running(health));
        health.running = false;
        health.valid = false;
        assert(checks_running(health));
    }

    value = good;
    value["checks"].push_back({{"id", "future_check"},
                               {"status", "future_status"},
                               {"detail", "Keep this advice."},
                               {"fix", "future_fix"}});
    health = parse_health(value);
    assert(health.valid && warns(health) && !blocks(health));
    assert(health.checks.back().id == "future_check");
    assert(health.checks.back().detail == "Keep this advice.");
    assert(health.checks.back().fix == "future_fix");

    value = good;
    const std::string long_detail = "Allow Discord. " + std::string(8192, 'x') + " Restart Dcord.";
    value["checks"][3]["status"] = "block";
    value["checks"][3]["detail"] = long_detail;
    health = parse_health(value);
    assert(health.valid && blocks(health) && health.checks[3].detail == long_detail);

    // Optional strings may be omitted/null; no defaults erase real block details.
    value = good;
    value["checks"][0].erase("detail");
    value["checks"][0]["fix"] = nullptr;
    assert(parse_health(value).valid);
    value.erase("running");
    health = parse_health(value);
    assert(!health.valid && health.checks.size() == 5 && checks_running(health));
    value = good;
    value["checks"].push_back(42);
    value["checks"].push_back({{"detail", "Restart Dcord."}, {"fix", "restart"}});
    health = parse_health(value);
    assert(!health.valid && checks_running(health) && warns(health));
    assert(health.checks.size() == 6 && health.checks.back().detail == "Restart Dcord.");
    value = good;
    value["checks"][1]["status"] = false;
    value["checks"][1]["detail"] = "Reinstall Dcord.";
    health = parse_health(value);
    assert(!health.valid && health.checks[1].status == HealthStatus::warn);
    assert(health.checks[1].detail == "Reinstall Dcord.");

    for (const json &garbage : {json(), json(false), json(17), json("wrong"), json::array(),
                                json::object(), json::parse("{", nullptr, false)})
    {
        health = parse_health(garbage);
        assert(!health.valid && !blocks(health) && checks_running(health) && !warns(health)); // unread: wait, not block
    }
    for (const json &bad_checks : {json(), json(1), json::object(), json::array()})
    {
        value = good;
        value["checks"] = bad_checks;
        assert(!parse_health(value).valid);
    }
    for (const json &bad_time :
         {json(-1), json(1.5), json("123"), json(), json(std::numeric_limits<std::uint64_t>::max()),
          json(std::numeric_limits<double>::infinity()),
          json(std::numeric_limits<double>::quiet_NaN())})
    {
        value = good;
        value["finished_ms"] = bad_time;
        health = parse_health(value);
        assert(!health.valid && health.finished_ms == 0);
    }
    value = good;
    value["running"] = 1;
    assert(!parse_health(value).valid);
    value = good;
    value["checks"][0]["detail"] = 7;
    assert(!parse_health(value).valid);

    const auto answering = core_health_check(true, "");
    assert(answering.id == "core" && answering.status == HealthStatus::ok &&
           answering.detail.empty());
    const auto starting = core_health_check(false, "");
    assert(starting.id == "core" && starting.status == HealthStatus::running);
    for (bool valid : {false, true})
    {
        const auto core = core_health_check(valid, "Install folder not found. Reinstall Dcord.");
        assert(core.id == "core" && core.status == HealthStatus::block && core.fix == "retry");
        assert(core.detail == "Install folder not found. Reinstall Dcord.");
    }
    assert(health_check_title("storage") == "Saving sign-in");
    assert(health_check_title("voice") == "Call audio");
    assert(health_check_title("sound") == "Sound in Dcord");
    assert(health_check_title("overlay") == "Overlay");
    assert(health_check_title("headset") == "Headset");
    assert(health_check_title("") == "System check");
    assert(health_check_title("future_check") == "future_check");
    health = parse_health(good);
    health.checks.insert(health.checks.begin(), starting);
    assert(checks_running(health) && !blocks(health));
    health.checks.front() = core_health_check(false, "Restart Dcord.");
    assert(blocks(health));
}
