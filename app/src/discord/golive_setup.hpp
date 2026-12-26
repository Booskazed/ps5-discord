// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "core/i18n.hpp"
#include "discord/model.hpp"
#include <string_view>

namespace discord
{
inline constexpr std::string_view kGoLiveUser = "dcord-live-dummy";

enum class SetupPage
{
    checking, restore_failed, activating, failed, wrong_name, create, return_to_activate,
    activate, restart, remote_play, switch_user, pair, pairing, pair_failed, switch_back, ready
};

inline std::string_view similar_user(const Voice &v)
{
    for (const auto &u : v.rp_users)
    {
        if (u.name == kGoLiveUser || u.name.size() != kGoLiveUser.size()) continue;
        std::size_t i = 0;
        for (char c : u.name)
        {
            if (c == ' ' || c == '_') c = '-';
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (c != kGoLiveUser[i]) break;
            ++i;
        }
        if (i == kGoLiveUser.size()) return u.name;
    }
    return {};
}

inline SetupPage setup_page(const Snapshot &s)
{
    using P = SetupPage;
    const auto &v = s.voice;
    const auto &d = v.rp_dummy;
    if (!d.loaded) return P::checking;
    if (s.activation == Activation::restore_failed) return P::restore_failed;
    if (s.activation == Activation::running) return P::activating;
    if (s.activation == Activation::failed || s.activation == Activation::error) return P::failed;
    if (!d.exists) return similar_user(v).empty() ? P::create : P::wrong_name;
    if (!d.activated) return d.in_front ? P::return_to_activate : P::activate;
    if (d.restart_needed) return P::restart;
    if (d.remote_play != "on") return P::remote_play;
    // Saving a dummy pairing also selects it. A legacy, unselected pairing can be paired again.
    if (d.paired && !d.id.empty() && v.rp_use == d.id)
        return d.in_front ? P::switch_back : P::ready;
    if (!d.in_front) return P::switch_user;
    if (v.pair_state == "pairing") return P::pairing;
    if (v.pair_state == "error" || v.pair_state == "need_pin") return P::pair_failed;
    return P::pair;
}

enum class SetupStep { create, activate, restart, pair, none };
inline constexpr const char *kSetupSteps[] = {TN("Create user"), TN("Activate"), TN("Restart PS5"), TN("Pair")};

inline SetupStep setup_step(SetupPage page)
{
    using P = SetupPage;
    switch (page)
    {
    case P::checking: case P::ready: return SetupStep::none;
    case P::wrong_name: case P::create: return SetupStep::create;
    case P::restore_failed: case P::activating: case P::failed:
    case P::return_to_activate: case P::activate: return SetupStep::activate;
    case P::restart: return SetupStep::restart;
    default: return SetupStep::pair;
    }
}

inline const char *setup_value(SetupPage page)
{
    if (page == SetupPage::checking) return TN("Checking…");
    if (page == SetupPage::ready) return TN("Ready");
    return kSetupSteps[static_cast<int>(setup_step(page))];
}

inline const char *setup_lock(const Voice &v)
{
    if (v.broadcast == "starting" || v.broadcast == "live" || v.rp_dummy.active)
        return TN("Stop streaming and leave the call.");
    if (v.active()) return TN("Leave the call to continue.");
    return nullptr;
}
} // namespace discord
