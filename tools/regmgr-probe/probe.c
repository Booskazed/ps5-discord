// SPDX-License-Identifier: GPL-3.0-or-later
// Reads only: registry account slots and UserService identity; writes only its log.
// Key numbers credited to offact and linkdev (John Tornblom).
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <ps5/klog.h>

#define DUMMY "dcord-live-dummy"
#define LOG_PATH "/data/dcord/logs/regmgr-probe.log"
int sceUserServiceInitialize(void *);
int sceUserServiceGetRegisteredUserIdList(int32_t *);
int sceUserServiceGetUserName(int32_t, char *, size_t);
int sceRegMgrGetInt(long, int *);
int sceRegMgrGetStr(long, char *, int);
int sceRegMgrGetBin(long, void *, int);
static FILE *out;

static void say(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    klog_printf("regmgr-probe: %s\n", line);
    if (out) { fprintf(out, "%ld %s\n", (long)time(NULL), line); fflush(out); }
}

int main(void)
{
    out = fopen(LOG_PATH, "w");
    int init_rc = sceUserServiceInitialize(NULL);
    say("UserService init rc=0x%08x", (unsigned)init_rc);
    int32_t ids[64], dummy = -1;
    memset(ids, 0xff, sizeof ids); // System writes more than 16 entries.
    int list_rc = sceUserServiceGetRegisteredUserIdList(ids), users = 0;
    say("registered list rc=0x%08x", (unsigned)list_rc);
    if (!list_rc) for (int i = 0; i < 64; i++) {
        char name[64] = {0};
        if (ids[i] == -1 || ids[i] == 0) continue;
        int rc = sceUserServiceGetUserName(ids[i], name, sizeof name);
        int terminated = memchr(name, 0, sizeof name) != NULL;
        name[sizeof name - 1] = 0;
        say("registered entry=%d name rc=0x%08x", i, (unsigned)rc);
        if (!rc && terminated && !strcmp(name, DUMMY)) { users++; dummy = ids[i]; }
    }
    void *lib = dlopen("libSceUserService.sprx", RTLD_LAZY);
    int (*acct)(int32_t, uint64_t *) = lib ?
        (int (*)(int32_t, uint64_t *))dlsym(lib, "sceUserServiceGetNpAccountId") : NULL;
    say("NpAccountId resolved=%s", acct ? "yes" : "no");
    int slots = 0, uid_slots = 0, unread = 0, uid_ok = 0, account_ok = 0, nonzero = 0, np_ok = 0, equal = 0;
    for (int n = 1; n <= 16; n++) {
        long offset = (n - 1) * 65536L;
        int uid = 0, flag = 0;
        uint64_t account = 0, np = 0;
        char name[64] = {0}, type[64] = {0};
        int ur = sceRegMgrGetInt(125829376L + offset, &uid);
        int nr = sceRegMgrGetStr(125829632L + offset, name, 17);
        int ar = sceRegMgrGetBin(125830400L + offset, &account, 8);
        int tr = sceRegMgrGetStr(125874183L + offset, type, 17);
        int fr = sceRegMgrGetInt(125831168L + offset, &flag);
        int terminated = memchr(name, 0, 17) != NULL;
        name[16] = type[16] = 0;
        int named = !nr && terminated && !strcmp(name, DUMMY);
        int uid_match = users == 1 && !ur && uid == dummy;
        slots += named;
        uid_slots += uid_match;
        unread += ur || nr;
        int is_dummy = named && uid_match; // only then are the values ours to log
        if (!is_dummy) {
            say("slot=%d in_use=%s named_dummy=%s uid_equals_dummy=%s rc: uid=0x%08x name=0x%08x account=0x%08x type=0x%08x flag=0x%08x",
                n, ((!ur && uid != 0 && uid != -1) || (!nr && name[0])) ? "yes" : "no",
                named ? "yes" : "no", uid_match ? "yes" : "no",
                (unsigned)ur, (unsigned)nr, (unsigned)ar, (unsigned)tr, (unsigned)fr);
            continue;
        }
        int pr = acct ? acct(uid, &np) : -1;
        say("dummy slot=%d uid=0x%08x account_id=0x%016llx type=%s flag=0x%08x",
            n, (unsigned)uid, (unsigned long long)account, type, (unsigned)flag);
        say("rc: uid=0x%08x name=0x%08x account=0x%08x type=0x%08x flag=0x%08x",
            (unsigned)ur, (unsigned)nr, (unsigned)ar, (unsigned)tr, (unsigned)fr);
        say("NpAccountId rc=0x%08x account_id=0x%016llx", (unsigned)pr, (unsigned long long)np);
        say("known id: %s", !ar && account == UINT64_C(0x140fa1904ba454ba) ? "yes" : "no");
        uid_ok = 1;
        account_ok = !ar; nonzero = !ar && account != 0;
        np_ok = acct && !pr; equal = !ar && np_ok && account == np;
    }
    say("dummy counts: registered=%d named slots=%d uid slots=%d unreadable slots=%d",
        users, slots, uid_slots, unread);
    int failed = 0;
#define REQUIRE(ok, why) do { if (!(ok)) { say("RESULT: FAIL: %s", why); failed = 1; } } while (0)
    REQUIRE(!list_rc, "registered user list read failed");
    REQUIRE(users == 1, "registered dummy count must equal one");
    REQUIRE(slots == 1, "dummy slot count must equal one");
    REQUIRE(uid_slots == 1, "exactly one slot must hold the dummy uid");
    REQUIRE(!unread, "every slot's name and uid must be readable");
    REQUIRE(uid_ok, "slot uid must equal UserService dummy uid (successful read required)");
    REQUIRE(account_ok, "dummy account_id read must succeed");
    REQUIRE(nonzero, "dummy account_id must be non-zero");
    REQUIRE(np_ok, "dummy NpAccountId resolution and read must succeed");
    REQUIRE(equal, "dummy account_id must equal NpAccountId");
#undef REQUIRE
    if (!failed) say("RESULT: PASS");
    if (out) fclose(out);
    return failed ? 1 : 0;
}
