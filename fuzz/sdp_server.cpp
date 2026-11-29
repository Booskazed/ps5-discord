// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "core/bluetooth/sdp_server.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65540) return 0;
    // Exact allocations make writes beyond the advertised capacity visible to ASan.
    for (int capacity : {0, 63, 64, 128, 4096}) {
        std::vector<uint8_t> out(static_cast<size_t>(capacity));
        int n = bluev::handleSdpRequest(data, static_cast<uint32_t>(size), out.data(), capacity);
        assert(n >= 0 && n <= capacity);
    }
    return 0;
}
