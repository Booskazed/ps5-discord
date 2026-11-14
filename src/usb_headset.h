// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Automatic only: never detaches a kernel driver. One worker owns all device I/O.
void usb_headset_init(void);
// Requests stop and waits at most 3 s. Does not perform device ioctls on the caller.
void usb_headset_shutdown(void);

typedef struct {
    uint16_t vid, pid, uac_version;
    char node[64], name[128], reason[160];
    int kernel_driver_attached, supported, active;
} usb_headset_device;
// Copies a consistent snapshot (up to capacity entries); returns total connected
// audio devices. NULL/0 queries the count. Internal only, no stage-A web API.
size_t usb_headset_devices(usb_headset_device *out, size_t capacity);

#ifdef __cplusplus
}
#endif
