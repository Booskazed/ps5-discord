// SPDX-License-Identifier: AGPL-3.0-or-later
#include <stddef.h>
#include <stdint.h>
#include "../src/uac_desc.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct uac_device device;
    if (uac_parse(data, size, &device) >= 0)
        (void)uac_playback_feature(data, size, &device.playback);
    return 0;
}
