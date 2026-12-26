// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
struct dcord_asset {
    const char* name;
    const unsigned char* data;
    unsigned int size;
};
extern const struct dcord_asset dcord_assets[];
extern const unsigned int dcord_asset_count;
#ifdef __cplusplus
}
#endif
