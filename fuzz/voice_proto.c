// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <stdlib.h>
#include "../src/voice_proto.c"

static void emit(void *context, const uint8_t *p, size_t n, int marker)
{
    (void)marker;
    volatile uint8_t *sum = context;
    for (size_t i = 0; i < n; ++i) *sum ^= p[i];
}
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    voice_bin bin;
    if (!voice_bin_parse(data, size, &bin)) {
        assert(bin.payload == data + 3 && bin.len == size - 3);
    }
    (void)voice_rtp_header_len(data, size);
    rtcp_stats stats = {0};
    uint16_t nacks[RTCP_NACK_MAX], port;
    size_t used;
    uint32_t ssrc = size >= 12 ? be32(data + 8) : 0;
    (void)rtcp_parse_nacks(data, size, ssrc, &stats, nacks, RTCP_NACK_MAX, &used);
    assert(used <= RTCP_NACK_MAX);
    char address[64];
    (void)voice_ip_discovery_parse(data, size, address, &port);
    uint8_t key[32] = {0};
    uint8_t *out = malloc(size ? size : 1);
    if (!out) abort();
    (void)voice_gcm_open(key, data, size, out, size);
    (void)voice_gcm_open_rtcp(key, data, size, out, size);
    free(out);
    volatile uint8_t sum = 0;
    // Production uses a positive MTU. Derive 1..1500, avoiding an invalid zero
    // MTU that cannot advance the packetizer's fragment loop.
    h264_packetize(data, size, size >= 2 ? 1 + ((unsigned)data[0] | (unsigned)data[1] << 8) % 1500 : 1200, emit, (void *)&sum);
    return 0;
}
