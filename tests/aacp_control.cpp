// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/bt/aacp_control.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    const std::array<std::uint8_t, 11> disabled = {4, 0, 4, 0, 9, 0, 0x28, 2, 0, 0, 0};
    assert(aacp_conversation_command(2) == disabled);
    auto enabled = disabled;
    enabled[7] = 1;
    assert(aacp_conversation_command(1) == enabled);
    AacpConversation state;
    assert(state.previous == 1);
    state.report(disabled.data(), disabled.size() - 1);
    assert(state.previous == 1);
    state.report(disabled.data(), disabled.size());
    assert(state.previous == 2);
    state.active = true;
    state.report(enabled.data(), enabled.size());
    assert(state.previous == 2); // Commands/notifications during the call cannot overwrite restoration.
    state.active = false;
    state.report(enabled.data(), enabled.size());
    assert(state.previous == 1);
    AacpConversation late;
    late.active = true;
    late.report(disabled.data(), disabled.size()); // Initial notification can arrive after mic start.
    assert(late.previous == 2 && late.reported);
    enabled[6] = 0x29;
    state.report(enabled.data(), enabled.size());
    assert(state.previous == 1);
    puts("PASS: AACP Conversation Awareness packets, reported/default restore state");
}
