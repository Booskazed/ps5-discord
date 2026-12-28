// SPDX-License-Identifier: AGPL-3.0-or-later
// Who sees the welcome, who "What's new", and for whom the system check waits.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/prefs.h"
#include "../src/welcome.h"
#include "../src/notify.h"
#include "../src/web.h"

int core_sign_out(unsigned session) { (void)session; return 0; }
void core_quit(int forget_token) { (void)forget_token; }
void core_end_calls(void) {}
void app_alert(const char *context, const char *text, const char *icon, int urgent) { (void)context; (void)text; (void)icon; (void)urgent; }

#define OLD "0.8.3-alpha"
#define NOW "0.8.4-alpha-dev+gabc1234"
#define NEXT "0.9.0"

static char dir[64];

static void put(const char *name, const char *text)
{
    char path[128];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static void is(const char *text)
{
    char path[128], got[256] = "";
    snprintf(path, sizeof path, "%s/welcome-00000001", dir);
    FILE *f = fopen(path, "r");
    if (f) {
        got[fread(got, 1, sizeof got - 1, f)] = 0;
        fclose(f);
    }
    if (strcmp(got, text))
        fprintf(stderr, "expected:\n%sgot:\n%s", text, got);
    assert(!strcmp(got, text));
}

static int due;
static int32_t who;
static const char *state(void)
{
    const char *kind = welcome_state(&who, &due);
    return kind ? kind : "nobody";
}

static int due_now(void) { return state(), due; }

// A start of the core for user 1; signed_in as main.c finds it.
static void start(int signed_in, const char *version, const char *kind, int check)
{
    prefs_load(dir, 1);
    welcome_load(dir, 1, signed_in || prefs_found(), version);
    if (strcmp(state(), kind) || due != check)
        fprintf(stderr, "%s: '%s' %d\n", version, state(), due);
    assert(!strcmp(state(), kind) && due == check);
}

static void fresh(void)
{
    snprintf(dir, sizeof dir, "/tmp/welcome-test-XXXXXX");
    assert(mkdtemp(dir));
}

static void gone(void)
{
    for (const char *const *name = (const char *const[]){"welcome-00000001", "prefs-00000001", "prefs", NULL}; *name; name++) {
        char path[128];
        snprintf(path, sizeof path, "%s/%s", dir, *name);
        unlink(path);
    }
    assert(rmdir(dir) == 0);
}

int main(void)
{
    // New: marked at once, the overlay menu starts off.
    fresh();
    start(0, NOW, "new", 1);
    is("pages 0\n");
    assert(prefs_get("overlay_menu") == 0 && prefs_get("control_center") == 1 && prefs_get("overlay") == 1);
    // Interrupted after the sign-in: it comes back, and a choice made in it stays.
    assert(welcome_seen(1, 0, 1) == 0 && prefs_set("overlay_menu", 1) == 0);
    start(1, NOW, "new", 0);
    assert(prefs_get("overlay_menu") == 1);
    assert(welcome_seen(1, 1, 0) == 0 && !strcmp(state(), ""));
    is("pages 1\nchecked " NOW "\n");
    start(1, NOW, "", 0);
    // The next version: the check again, and no page while there is nothing new to show.
    start(1, NEXT, "", 1);
    assert(welcome_seen(1, 0, 1) == 0 && !due_now());
    // Back to the older one: nothing, but the update after it shows the check.
    start(1, NOW, "", 0);
    is("pages 1\nchecked " NOW "\n");
    start(1, NEXT, "", 1);
    gone();

    // Stopped between the mark and the settings: the menu still starts off, once.
    fresh();
    put("welcome-00000001", "pages 0\nsetup 1\n");
    start(0, NOW, "new", 1);
    is("pages 0\n");
    assert(prefs_get("overlay_menu") == 0);
    // The console changed users while the answer was on its way.
    assert(welcome_seen(2, 1, 1) == -1);
    start(0, NOW, "new", 1);
    gone();
    // The first settings could not be saved: later they are, unless the person chose by then.
    for (int i = 0; i < 3; i++) {
        fresh();
        char blocked[128], inside[140];
        snprintf(blocked, sizeof blocked, "%s/prefs-00000001.tmp", dir);
        snprintf(inside, sizeof inside, "%s/x", blocked);
        assert(mkdir(blocked, 0700) == 0 && mkdir(inside, 0700) == 0);
        start(0, NOW, "new", 1);
        is("pages 0\nsetup 1\n");
        assert(welcome_seen(1, 0, 1) == 0 && rmdir(inside) == 0 && rmdir(blocked) == 0);
        is("pages 0\nsetup 1\nchecked " NOW "\n");
        if (i == 1) {
            // Not certain while the mark cannot be saved; the next try can be.
            snprintf(blocked, sizeof blocked, "%s/welcome-00000001.tmp", dir);
            snprintf(inside, sizeof inside, "%s/x", blocked);
            assert(mkdir(blocked, 0700) == 0 && mkdir(inside, 0700) == 0 && welcome_menu_chosen(-1) == -1);
            is("pages 0\nsetup 1\nchecked " NOW "\n");
            assert(rmdir(inside) == 0 && rmdir(blocked) == 0 && welcome_menu_chosen(-1) == 0 && welcome_menu_chosen(-1) == 0);
        }
        assert(prefs_set("overlay_menu", 1) == 0);
        if (i == 2)
            assert(welcome_seen(1, 1, 0) == 0);
        start(1, NOW, i == 2 ? "" : "new", 0);
        assert(prefs_get("overlay_menu") == (i > 0));
        gone();
    }
    // The settings were saved but the mark was not: a choice still ends the wait.
    fresh();
    put("welcome-00000001", "pages 0\nsetup 1\n");
    char stuck[128], inside[140];
    snprintf(stuck, sizeof stuck, "%s/welcome-00000001.tmp", dir);
    snprintf(inside, sizeof inside, "%s/x", stuck);
    assert(mkdir(stuck, 0700) == 0 && mkdir(inside, 0700) == 0);
    start(0, NOW, "new", 1);
    assert(prefs_get("overlay_menu") == 0 && welcome_menu_chosen(1) == -1);
    assert(rmdir(inside) == 0 && rmdir(stuck) == 0 && welcome_menu_chosen(2) == -1); // another user's choice
    is("pages 0\nsetup 1\n");
    assert(welcome_menu_chosen(1) == 0 && prefs_set("overlay_menu", 1) == 0);
    is("pages 0\n");
    start(1, NOW, "new", 1);
    assert(prefs_get("overlay_menu") == 1);
    gone();
    // A version named by hand still counts as seen.
    fresh();
    start(0, "0.8.4-alpha-dev+gwelcome.1.abc1234", "new", 1);
    assert(welcome_seen(1, 1, 1) == 0);
    start(0, "0.8.4-alpha-dev+gwelcome.1.abc1234", "", 0);
    gone();

    // From before the feature: settings, the one settings file of long ago, or only a sign-in.
    for (int i = 0; i < 3; i++) {
        fresh();
        if (i < 2)
            put(i ? "prefs" : "prefs-00000001", "overlay_hold 5\n");
        start(i == 2, NOW, "upgrade", 1);
        is("");
        assert(prefs_get("overlay_menu") == 1 && prefs_get("overlay_hold") == (i < 2 ? 5 : 3));
        // Quit between the check and "What's new".
        assert(welcome_seen(1, 0, 1) == 0);
        is("checked " NOW "\n");
        start(1, NOW, "upgrade", 0);
        assert(welcome_seen(1, 1, 0) == 0);
        start(1, NOW, "", 0);
        gone();
    }

    // Settings that are there but cannot be read belong to somebody.
    fresh();
    char path[128];
    snprintf(path, sizeof path, "%s/prefs-00000001", dir);
    assert(symlink("nowhere", path) == 0);
    start(0, NOW, "upgrade", 1);
    gone();

    // A damaged mark is no mark: with settings an update, and it never stops the start.
    const char *const damaged[] = {"", "pages\n", "pages x\n", "pages -4\n", "\n\n\x01\x02", "pages 1 2\n", "pages1\n", "checked garbage\n",
                                   "pages 99999999999999\n"};
    for (size_t i = 0; i < sizeof damaged / sizeof *damaged; i++) {
        fresh();
        put("prefs-00000001", "");
        put("welcome-00000001", damaged[i]);
        start(0, NOW, "upgrade", 1);
        gone();
    }
    // Seen an older set of pages, or one from a newer build.
    fresh();
    put("welcome-00000001", "pages 7\nchecked " OLD "\nfuture 3\n");
    start(1, NOW, "", 1);
    gone();

    // Nobody on screen, and a folder that cannot be written: seen for this run only.
    welcome_load("/tmp", -1, 0, NOW);
    assert(!strcmp(state(), "nobody") && !due_now() && welcome_seen(-1, 1, 1) == -1);
    welcome_load("/nonexistent", 1, 0, NOW);
    assert(!strcmp(state(), "new") && welcome_seen(1, 1, 1) == -1 && !strcmp(state(), "") && !due_now());
    puts("welcome: new, interrupted, updated, went back, damaged and unwritable passed");
    return 0;
}
