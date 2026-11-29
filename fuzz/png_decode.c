// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/png_circle.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    unsigned char *rgba = NULL;
    int width = 0, height = 0;
    (void)png_decode(data, size, &rgba, &width, &height);
    free(rgba);
    return 0;
}
