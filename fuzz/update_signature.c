// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/update_verify.c"
#include "../src/update_keys.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    // The first 69 bytes are the detached signature, the remainder is the
    // exact manifest bytes. Short inputs exercise signature-length rejection.
    size_t sig_size = size < 69 ? size : 69;
    (void)update_signature_ok((const char *)data + sig_size, size - sig_size,
                             data, sig_size, update_keys,
                             (int)(sizeof update_keys / sizeof *update_keys));
    return 0;
}
