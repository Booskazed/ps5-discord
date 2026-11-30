// SPDX-License-Identifier: AGPL-3.0-or-later
#define main crash_core_main
#define usb_headset_rescue crash_usb_rescue
#define bc_rescue_controller crash_controller_rescue
#define stream_golive lifecycle_stream_golive
#define bc_stop_user_changed lifecycle_bc_stop_user_changed
#define gateway_switch lifecycle_gateway_switch
#define gateway_switching lifecycle_gateway_switching
#define chat_token lifecycle_chat_token
#define http_request lifecycle_http_request
#include "../src/main.c"
#undef main
#undef usb_headset_rescue
#undef bc_rescue_controller
#undef stream_golive
#undef bc_stop_user_changed
#undef gateway_switch
#undef gateway_switching
#undef chat_token
#undef http_request
#include <assert.h>
#include <sys/wait.h>

static int marker;
void crash_usb_rescue(void) { if (write(marker, "U", 1) != 1) _exit(3); }
void crash_controller_rescue(void) { if (write(marker, "C", 1) != 1) _exit(3); }

static int lifecycle_step, switching, logout_status;
static int user_stops;
void lifecycle_bc_stop_user_changed(void)
{
    assert(lifecycle_step == 0);
    user_stops++;
}
int lifecycle_stream_golive(int on, const char **why)
{
    assert(!on && !why && lifecycle_step == 0);
    lifecycle_step = 1;
    return 0;
}
int lifecycle_gateway_switching(void) { return switching; }
void lifecycle_gateway_switch(int on)
{
    assert(on == 1 && lifecycle_step == 1);
    lifecycle_step = 2;
    switching = on;
}
void lifecycle_chat_token(char *out, size_t cap)
{
    assert(lifecycle_step == 1);
    snprintf(out, cap, "test-token");
    lifecycle_step = 2;
}
http_response lifecycle_http_request(const char *method, const char *path, const char *json, const char *token)
{
    assert(lifecycle_step == 2 && !strcmp(method, "POST") && !strcmp(path, "/auth/logout"));
    assert(json && !strcmp(token, "test-token"));
    lifecycle_step = 3;
    return (http_response){.status = logout_status};
}

static void user_lifecycle_cases(void)
{
    session_user = 1;
    check_user(1);
    assert(lifecycle_step == 0 && !switching && user_stops == 0); // unchanged user keeps Go Live
    check_user(2);
    assert(lifecycle_step == 2 && switching && user_stops == 1); // capture stops before gateway switch
    lifecycle_step = 0;
    check_user(2);
    assert(lifecycle_step == 0 && user_stops == 1); // switch already underway
    switching = 0;
    check_user(-1);
    assert(lifecycle_step == 1 && !switching && session_user == 1 && user_stops == 2); // console sign-out/unknown
    session_user = -1;
    lifecycle_step = 0;
    check_user(-1);
    assert(lifecycle_step == 1 && !switching && user_stops == 3); // unknown session also stops capture
    const int statuses[] = {204, 401, 500};
    for (unsigned i = 0; i < sizeof statuses / sizeof *statuses; i++) {
        lifecycle_step = 0; logout_status = statuses[i];
        assert(core_sign_out() == (logout_status == 500 ? -1 : 0));
        assert(lifecycle_step == 3); // Go Live stops even if Discord logout fails
    }
}

int main(void)
{
    user_lifecycle_cases();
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
