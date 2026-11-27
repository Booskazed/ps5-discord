// SPDX-License-Identifier: AGPL-3.0-or-later
// Read-only probe: can a payload read the universal mic mute (DualSense mute button)?
// Polls sceShellCoreUtilGetUmmStatus(user, 8-byte out) every 250 ms for PROBE_SECONDS and
// logs the raw bytes on every change. Builds only; never deploys.
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef PROBE_SECONDS
#define PROBE_SECONDS 90
#endif

int32_t sceShellCoreUtilGetUmmStatus(int32_t user, void *out8);
int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int32_t *user);

static FILE *out;
#define SAY(...) do { if (out) { fprintf(out, __VA_ARGS__); fflush(out); } printf("[umm-probe] " __VA_ARGS__); } while (0)

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    out = fopen("/data/discord-overlay-poc/umm-probe.log", "a");
    int32_t user = -1;
    int init = sceUserServiceInitialize(NULL);
    int urc = sceUserServiceGetForegroundUser(&user);
    SAY("user init 0x%x get 0x%x user 0x%x\n", (unsigned)init, (unsigned)urc, (unsigned)user);
    if (user == -1)
        user = 0x15c5b66e; // the console log's user, as a fallback
    uint8_t last[8];
    int32_t last_rc = 1;
    memset(last, 0xee, sizeof last);
    for (int i = 0; i < PROBE_SECONDS * 4; i++) {
        uint8_t b[8];
        memset(b, 0xa5, sizeof b);
        int32_t rc = sceShellCoreUtilGetUmmStatus(user, b);
        if (rc != last_rc || memcmp(b, last, sizeof b)) {
            SAY("t=%d.%02ds rc 0x%08x bytes %02x %02x %02x %02x %02x %02x %02x %02x\n", i / 4, (i % 4) * 25,
                (unsigned)rc, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
            last_rc = rc;
            memcpy(last, b, sizeof b);
        }
        usleep(250000);
    }
    SAY("done\n");
    if (out)
        fclose(out);
    return 0;
}
