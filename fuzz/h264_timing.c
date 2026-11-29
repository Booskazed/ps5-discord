// SPDX-License-Identifier: GPL-3.0-only
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../capture/src/h264_timing.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    const unsigned rates[] = {30, 60, 0};
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned extra = 0; extra <= 512; extra += 512) {
            size_t capacity = size + extra, length = size;
            uint8_t *copy = malloc(capacity ? capacity : 1);
            if (!copy) abort();
            memcpy(copy, data, size);
            int result = capture_h264_timing(copy, &length, capacity, rates[i]);
            assert(result == -1 || (result == 0 && length <= capacity));
            free(copy);
        }
    }
    return 0;
}
