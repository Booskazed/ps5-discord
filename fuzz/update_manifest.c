// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/update_verify.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    char *text = malloc(size + 1);
    if (!text) abort();
    memcpy(text, data, size);
    text[size] = 0;
    update_manifest manifest;
    (void)update_manifest_parse(text, &manifest);
    (void)update_version_ok(text);
    (void)update_prerelease(text);
    (void)update_version_cmp(text, "0.5.0-alpha.1");
    free(text);
    return 0;
}
