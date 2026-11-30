// SPDX-License-Identifier: AGPL-3.0-or-later
#define main crash_core_main
#define usb_headset_rescue crash_usb_rescue
#define bc_rescue_controller crash_controller_rescue
#include "../src/main.c"
#undef main
#undef usb_headset_rescue
#undef bc_rescue_controller
#include <assert.h>
#include <sys/wait.h>

static int marker;
void crash_usb_rescue(void) { if (write(marker, "U", 1) != 1) _exit(3); }
void crash_controller_rescue(void) { if (write(marker, "C", 1) != 1) _exit(3); }

int main(void)
{
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(pipefd[0]);
        marker = pipefd[1];
        on_crash(SIGABRT, NULL, NULL);
        _exit(1);
    }
    close(pipefd[1]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    assert(WEXITSTATUS(status) == 128 + SIGABRT);
    char result[3] = {0};
    assert(read(pipefd[0], result, sizeof result) == 2 && !strcmp(result, "CU"));
    close(pipefd[0]);
}
