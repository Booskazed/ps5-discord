// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/ioctl.h>
#define USB_DEVICEENUMERATE 0x1234ul
#define USB_IFACE_DRIVER_DETACH 0x1235ul
static int rescue_ioctl(int fd, unsigned long request, void *arg);
#define ioctl rescue_ioctl
#include "../src/usb_headset_rescue.h"
#undef ioctl

static int calls, detach_result, rescued[UsbHeadsetRescue::capacity];
static int rescue_ioctl(int fd, unsigned long request, void *arg)
{
    if (request == USB_IFACE_DRIVER_DETACH) return detach_result;
    assert(request == USB_DEVICEENUMERATE && *(int *)arg == 0);
    assert(calls < UsbHeadsetRescue::capacity);
    rescued[calls++] = fd;
    return -1; // One failing device must not prevent the other handbacks.
}

int main()
{
    FILE *source = std::fopen("src/usb_headset.cpp", "r");
    assert(source);
    std::string code;
    char line[1024];
    while (std::fgets(line, sizeof line, source)) code += line;
    std::fclose(source);
    auto close = code.find("void close_device()");
    auto release = code.find("g_rescue.release(rescue_slot)", close);
    auto enumerate = code.find("ioctl(fd, USB_DEVICEENUMERATE", close);
    assert(close != std::string::npos && enumerate != std::string::npos && release < enumerate);
    assert(code.find("if (!leased || handback_fd == fd) ::close(fd);") != std::string::npos);
    assert(code.find("g_rescue.reserve()") != std::string::npos);
    assert(code.find("g_rescue.detach(rescue_slot, fd, &index)") != std::string::npos);
    UsbHeadsetRescue state;
    state.rescue();
    assert(calls == 0);
    int slot = state.reserve(), index = 0;
    assert(slot >= 0);
    state.rescue(); // Reserved before detach, still unarmed.
    assert(calls == 0);
    slot = state.reserve();
    detach_result = -1;
    assert(state.detach(slot, 10, &index) == -1);
    state.rescue(); // A failed first detach must not reset an untouched device.
    assert(calls == 0);
    detach_result = 0;
    slot = state.reserve();
    assert(state.detach(slot, 10, &index) == 0);
    assert(state.release(slot) == 10); // Normal teardown owns the handback now.
    state.rescue(); // Crash during normal ioctl/LOG cannot send a duplicate.
    assert(calls == 0);
    for (int i = 0; i < UsbHeadsetRescue::capacity; i++) {
        slot = state.reserve();
        assert(slot >= 0 && state.detach(slot, 20 + i, &index) == 0);
    }
    assert(state.reserve() == -1); // Refuse before touching another device.
    state.rescue();
    assert(calls == UsbHeadsetRescue::capacity);
    assert(state.release(slot) == -1); // Normal cleanup cannot reuse a crash-owned fd.
    for (int i = 0; i < calls; i++) assert(rescued[i] == 20 + i);
    state.rescue();
    assert(calls == UsbHeadsetRescue::capacity);
    assert(state.reserve() >= 0);
}
