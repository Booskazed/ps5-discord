// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include "core/audio/avdtp.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65535) return 0;
    const int n = static_cast<int>(size);
    bluev::avdtp::Header header;
    bluev::avdtp::PeerConfig config;
    uint32_t caps = 0;
    (void)bluev::avdtp::parseHeader(data, n, header);
    (void)bluev::avdtp::parseSetConfiguration(data, n, config);
    int used = bluev::avdtp::parseEndpoints(data, n, nullptr, 0);
    assert(used == 0);
    for (int capacity : {1, 16}) {
        auto endpoints = std::make_unique<bluev::avdtp::Endpoint[]>(capacity);
        used = bluev::avdtp::parseEndpoints(data, n, endpoints.get(), capacity);
        assert(used >= 0 && used <= capacity);
    }
    (void)bluev::avdtp::findSbcCapabilities(data, n, caps);
    return 0;
}
