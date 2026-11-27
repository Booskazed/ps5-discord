// SPDX-License-Identifier: AGPL-3.0-or-later
// One-shot probe: does sceAudioOutSetAllMute silence the TV while avcap capture
// (the headset's game audio) keeps running? Mutes, waits MUTE_SECONDS, unmutes.
// Built with -DUNMUTE_ONLY it only unmutes (recovery). Builds only; never deploys.
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#ifndef MUTE_SECONDS
#define MUTE_SECONDS 15
#endif

int sceAudioOutInit(void);
int sceAudioOutSetAllMute(int value);

static FILE *out;
// The file first: stdout may be the sender's socket, gone once it hangs up.
#define SAY(...) do { if (out) { fprintf(out, __VA_ARGS__); fflush(out); } printf("[mute-probe] " __VA_ARGS__); } while (0)

int main(void)
{
    signal(SIGPIPE, SIG_IGN); // never die between mute and unmute
    out = fopen("/data/discord-overlay-poc/mute-probe.log", "a");
    SAY("init rc 0x%x\n", sceAudioOutInit());
#ifndef UNMUTE_ONLY
    SAY("mute(1) rc 0x%x, holding %d s\n", sceAudioOutSetAllMute(1), MUTE_SECONDS);
    sleep(MUTE_SECONDS);
#endif
    // Unmute even if mute failed: the probe must never leave the console silent.
    for (int i = 0; i < 3; i++) {
        int rc = sceAudioOutSetAllMute(0);
        SAY("mute(0) try %d rc 0x%x\n", i + 1, rc);
        if (rc == 0)
            break;
        sleep(1);
    }
    SAY("done\n");
    if (out)
        fclose(out);
    return 0;
}
