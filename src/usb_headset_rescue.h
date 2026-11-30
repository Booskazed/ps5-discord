// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <atomic>
#include <sys/ioctl.h>

// No stream objects or locks may be touched from the crash handler.
struct UsbHeadsetRescue {
    static_assert(std::atomic<int>::is_always_lock_free);
    static constexpr int capacity = 64;
    std::atomic<int> fds[capacity];

    UsbHeadsetRescue()
    {
        for (auto& entry : fds) entry.store(-1);
    }

    int reserve()
    {
        for (int i = 0; i < capacity; i++) {
            int empty = -1;
            if (fds[i].compare_exchange_strong(empty, -2)) return i;
        }
        return -1;
    }
    int detach(int slot, int fd, int *index)
    {
        // Armed before the ioctl: a crash right after a successful detach must still hand the
        // device back. A spurious re-enumerate of a device that wasn't detached is harmless.
        const int previous = fds[slot].exchange(fd);
        int rc = ioctl(fd, USB_IFACE_DRIVER_DETACH, index);
        if (rc && previous == -2) fds[slot].store(-2); // nothing of ours detached yet
        return rc;
    }
    int release(int slot)
    {
        return slot >= 0 ? fds[slot].exchange(-1) : -1;
    }
    void rescue()
    {
        for (auto& entry : fds) {
            int fd = entry.exchange(-1);
            if (fd >= 0) {
                int zero = 0;
                ioctl(fd, USB_DEVICEENUMERATE, &zero);
            }
        }
    }
};
