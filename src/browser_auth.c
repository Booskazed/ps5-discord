#include "browser_auth.h"
#include "browser_storage.h"
#include "console_user.h"
#include "http.h"
#include "gateway.h"
#include "log.h"
#include "playing.h"
#include "status.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <cJSON.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int allowed, pending; // pending: another way was asked for
static int way = SIGN_IN_LINK;

void browser_auth_allow(int value)
{
    pthread_mutex_lock(&lock);
    allowed = value;
    pending = 0; // also at the start: the last person's choice is not the next one's
    way = SIGN_IN_LINK;
    pthread_mutex_unlock(&lock);
}

int browser_auth_choose(int value)
{
    pthread_mutex_lock(&lock);
    int ok = allowed;
    if (ok && way != value) { way = value; pending = 1; }
    pthread_mutex_unlock(&lock);
    return ok ? 0 : -1;
}

int browser_auth_next(void)
{
    pthread_mutex_lock(&lock);
    int value = way;
    int other = pending;
    pending = 0;
    pthread_mutex_unlock(&lock);
    if (other)
        status_note(NULL); // it was about the way that just ended
    return value;
}

int browser_auth_active(void)
{
    pthread_mutex_lock(&lock);
    const int value = allowed;
    pthread_mutex_unlock(&lock);
    return value;
}

int browser_auth_pending(void)
{
    pthread_mutex_lock(&lock);
    int value = pending;
    pthread_mutex_unlock(&lock);
    return value;
}

#ifdef __PROSPERO__
int sceSystemServiceLaunchWebBrowser(const char *, void *);
#endif

int browser_auth_open(const char *url, int32_t owner)
{
#ifdef __PROSPERO__
    int32_t user;
    uint32_t identity;
    console_user_poll(); // the watcher's last look may be 2 s old
    console_effective_snapshot(&user, &identity);
    // The browser runs as the user in front, who must be the one signing in.
    int r = owner >= 0 && user == owner && console_foreground_raw() == owner ? sceSystemServiceLaunchWebBrowser(url, NULL) : -1;
    if (r != 0)
        LOG("browser: launch failed (%x)", (unsigned)r);
    return r == 0 ? 0 : -1;
#else
    (void)url, (void)owner;
    return -1;
#endif
}

#ifdef __PROSPERO__
#define BROWSER_TITLE "DCSI00001"
#define DCORD_TITLE "PPSA99072"

typedef struct {
    uint32_t size, user_id, options;
    uint64_t crash_report;
    uint32_t flags;
} launch_context;
int sceSystemServiceLaunchApp(const char *title, char **args, launch_context *context);

// ponytail: the test version keeps to the PS5's own browser (own_failed from the start); Dcord's comes later
static atomic_int own_open, own_failed = 1;

static int launch_title(const char *title, char **args, int32_t user)
{
    launch_context context = {.user_id = (uint32_t)user};
    return sceSystemServiceLaunchApp(title, args, &context);
}

static int browser_running(void)
{
    char title[16];
    playing_title(title);
    return strcmp(title, BROWSER_TITLE) == 0;
}

// The PS5 closes Dcord's app when the browser starts: open it again once the browser is gone, unless the
// person went on to something else.
static void *come_back(void *ctx)
{
    const int32_t user = (int32_t)(intptr_t)ctx;
    char title[16];
    int up = 0, ticks = 0;
    for (int i = 0; i < 40 && own_open && !(up = browser_running()); i++) // 20 s to start
        usleep(500000);
    if (!own_open) // it did not start, and Dcord is still there
        return NULL;
    while (up && browser_running()) {
        usleep(500000);
        ticks++;
    }
    if (ticks < 20) // never there, or gone within 10 s: the PS5's own browser next time
        own_failed = 1;
    LOG("browser login: own browser ended after %d s", ticks / 2);
    sleep(1);
    console_user_poll();
    if (!playing_title(title) && !title[0] && console_foreground_raw() == user) {
        const int r = launch_title(DCORD_TITLE, NULL, user);
        if (r < 0)
            LOG("browser login: Dcord did not open again (%x)", (unsigned)r);
    }
    own_open = 0;
    return NULL;
}
#endif

int browser_auth_open_own(int port, const char *key, int32_t owner)
{
#ifdef __PROSPERO__
    int32_t user;
    uint32_t identity;
    console_user_poll();
    console_effective_snapshot(&user, &identity);
    if (own_failed || own_open || owner < 0 || user != owner || console_foreground_raw() != owner)
        return -1;
    pthread_t t; // before the browser: without it nobody would open Dcord again
    own_open = 1;
    if (pthread_create(&t, NULL, come_back, (void *)(intptr_t)owner) != 0) {
        own_open = 0;
        return -1;
    }
    pthread_detach(t);
    char arg[80]; // never in a log: the key is good for this sign-in
    snprintf(arg, sizeof arg, "--env=DCORD_SIGNIN=%d:%s", port, key);
    const int r = launch_title(BROWSER_TITLE, (char *[]){arg, NULL}, owner);
    storage_wipe(arg, sizeof arg);
    if (r < 0) {
        LOG("browser login: own browser did not start (%x)", (unsigned)r);
        own_failed = 1; // not there: not asked again until the core starts anew
        own_open = 0;
        return -1;
    }
    return 0;
#else
    (void)port, (void)key, (void)owner;
    return -1;
#endif
}
