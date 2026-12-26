// SPDX-License-Identifier: AGPL-3.0-or-later
#include "welcome.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "log.h"
#include "prefs.h"
#include "update.h"

// pages: the newest set seen, 0 while a welcome is unfinished, -1 none yet.
// checked: the version whose system check was finished.
typedef struct {
    int pages;
    int setup; // a new user's settings are not saved yet
    char checked[64];
} mark;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static mark now;
static char file[220], version[64];
static int32_t owner = -1;

static void parse(const char *line, void *ctx)
{
    mark *m = ctx;
    int pages;
    char junk, checked[64];
    if (!strncmp(line, "pages ", 6)) {
        if (sscanf(line + 6, "%9d %c", &pages, &junk) == 1 && pages >= 0)
            m->pages = pages;
    } else if (!strncmp(line, "checked ", 8)) {
        // A version that cannot be compared would count as seen for ever.
        if (sscanf(line + 8, "%63s %c", checked, &junk) == 1 && update_version_ok(checked))
            memcpy(m->checked, checked, sizeof checked);
    } else if (!strncmp(line, "setup ", 6)) {
        m->setup = 1;
    }
}

static int save(const mark *m)
{
    char text[128];
    int n = 0;
    if (m->pages >= 0)
        n = snprintf(text, sizeof text, "pages %d\n%s", m->pages, m->setup ? "setup 1\n" : "");
    if (m->checked[0])
        n += snprintf(text + n, sizeof text - (size_t)n, "checked %s\n", m->checked);
    return prefs_save_file(file, text, (size_t)n);
}

// The first settings are saved, or the person chose: done only when the file says so too.
static void setup_done(void)
{
    mark done = now;
    done.setup = 0;
    if (now.setup && save(&done) == 0)
        now = done;
}

void welcome_load(const char *data_dir, int32_t user, int known, const char *v)
{
    pthread_mutex_lock(&lock);
    now = (mark){.pages = -1};
    owner = user;
    snprintf(version, sizeof version, "%s", v);
    snprintf(file, sizeof file, "%s/welcome-%08x", data_dir, (unsigned)user);
    if (user < 0) {
        pthread_mutex_unlock(&lock);
        return;
    }
    if (prefs_read_lines(open(file, O_RDONLY | O_NONBLOCK | O_NOFOLLOW), parse, &now) != 0)
        now = (mark){.pages = -1};
    const int fresh = now.pages < 0 && !now.checked[0] && !known;
    if (fresh) {
        // Saved at once: the sign-in and the settings made during the welcome would make the next
        // start look like an update.
        now.pages = 0;
        now.setup = 1;
        if (save(&now) != 0)
            now.setup = 0; // nothing can be saved here
    }
    // Once: a choice made later is the user's.
    if (now.setup && prefs_set("overlay_menu", 0) == 0)
        setup_done();
    if (now.checked[0] && update_version_cmp(now.checked, version) > 0) {
        snprintf(now.checked, sizeof now.checked, "%s", version); // went back: the next update shows it again
        save(&now);
    }
    LOG("welcome: pages %d of %d, checked %s%s", now.pages, WELCOME_PAGES, now.checked[0] ? now.checked : "-",
        fresh ? ", new user" : "");
    pthread_mutex_unlock(&lock);
}

const char *welcome_state(int32_t *user, int *check)
{
    pthread_mutex_lock(&lock);
    const int here = owner >= 0, pages = now.pages;
    *user = owner;
    *check = here && (!now.checked[0] || update_version_cmp(version, now.checked) > 0);
    pthread_mutex_unlock(&lock);
    return !here ? NULL : pages == 0 ? "new" : pages < WELCOME_PAGES ? "upgrade" : "";
}

int welcome_seen(int32_t user, int pages, int check)
{
    pthread_mutex_lock(&lock);
    if (user < 0 || user != owner) { // the console changed users while the answer was on its way
        pthread_mutex_unlock(&lock);
        return -1;
    }
    if (pages && now.pages < WELCOME_PAGES)
        now.pages = WELCOME_PAGES;
    if (check)
        snprintf(now.checked, sizeof now.checked, "%s", version);
    if (pages)
        setup_done();
    const int saved = save(&now); // seen for this run even if it cannot be saved
    pthread_mutex_unlock(&lock);
    return saved;
}

int welcome_menu_chosen(int32_t user)
{
    pthread_mutex_lock(&lock);
    if (user >= 0 && user != owner) {
        pthread_mutex_unlock(&lock);
        return -1;
    }
    if (owner >= 0)
        setup_done();
    const int waiting = now.setup;
    pthread_mutex_unlock(&lock);
    return waiting ? -1 : 0;
}
