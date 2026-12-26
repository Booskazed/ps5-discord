// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

// LibrePods docs/control_commands.md, 0x28 (Conversation Detect config).
inline std::array<std::uint8_t, 11> aacp_conversation_command(std::uint8_t value)
{
    return {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x28, value, 0x00, 0x00, 0x00};
}

struct AacpConversation
{
    std::uint8_t previous = 1; // Unreported state: restore enabled.
    bool active = false, reported = false;
    void report(const std::uint8_t* data, std::size_t size)
    {
        if ((active && reported) || size != 11 || (data[7] != 1 && data[7] != 2)) return;
        const auto packet = aacp_conversation_command(data[7]);
        for (std::size_t i = 0; i < size; i++)
            if (packet[i] != data[i]) return;
        previous = data[7];
        reported = true;
    }
};
