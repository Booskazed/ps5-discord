// SPDX-License-Identifier: AGPL-3.0-or-later
#include "usb_headset.h"
void usb_headset_init(void) {}
void usb_headset_shutdown(void) {}
size_t usb_headset_devices(usb_headset_device *out, size_t capacity)
{
    (void)out;
    (void)capacity;
    return 0;
}
