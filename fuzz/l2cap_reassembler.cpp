// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include "core/bluetooth/l2cap_reassembler.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    bluev::L2capReassembler parser;
    // A sequence of [flags LE16, payload length LE16, payload]. A truncated
    // final record feeds only the bytes actually present, never a forged size.
    while (size >= 4) {
        const uint16_t flags = data[0] | uint16_t(data[1]) << 8;
        const size_t length = std::min(size - 4, size_t(data[2] | unsigned(data[3]) << 8));
        if (parser.feed(flags, data + 4, static_cast<uint32_t>(length))) {
            assert(parser.payloadLength() >= 0 && parser.payloadLength() <= 4092);
            volatile uint8_t consumed = 0;
            for (int i = 0; i < parser.payloadLength(); ++i)
                consumed = static_cast<uint8_t>(consumed ^ parser.payload()[i]);
            (void)consumed;
            (void)parser.cid();
            parser.release();
        }
        data += 4 + length;
        size -= 4 + length;
    }
    parser.reset();
    return 0;
}
