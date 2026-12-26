// SPDX-License-Identifier: AGPL-3.0-or-later
#include "rp_activate.h"
#include "console_user.h"
#include "log.h"
#include "rp_pair.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

// Slot keys from offact and linkdev (John Tornblom), checked by tools/regmgr-probe.
enum { USER_ID = 125829376, USER_NAME = 125829632, ACCOUNT = 125830400,
       TYPE = 125874183, FLAG = 125831168 };
static pthread_mutex_t activation = PTHREAD_MUTEX_INITIALIZER;
static int (*get_allowed)(int32_t, void *);
static int (*set_allowed)(int32_t, int32_t);

#ifdef __PROSPERO__
#include <dlfcn.h>

static pthread_once_t remote_once = PTHREAD_ONCE_INIT;

static void remote_init(void)
{
    void *lib = dlopen("libSceUserService.sprx", RTLD_LAZY);
    if (!lib) return;
    get_allowed = (int (*)(int32_t, void *))dlsym(lib, "sceUserServiceGetIsRemotePlayAllowed");
    set_allowed = (int (*)(int32_t, int32_t))dlsym(lib, "sceUserServiceSetIsRemotePlayAllowed");
}

static const char *marker = "/data/dcord/rp-activated";
int sceRegMgrGetInt(long, int *);
int sceRegMgrGetStr(long, char *, int);
int sceRegMgrGetBin(long, void *, int);
int sceRegMgrSetInt(long, int);
int sceRegMgrSetStr(long, const char *, int);
int sceRegMgrSetBin(long, const void *, int);

static int access_reg(long key, void *data, int size, int writing)
{
    switch (size) {
    case 4: return writing ? sceRegMgrSetInt(key, *(int *)data) : sceRegMgrGetInt(key, data);
    case 8: return writing ? sceRegMgrSetBin(key, data, size) : sceRegMgrGetBin(key, data, size);
    case 17: return writing ? sceRegMgrSetStr(key, data, size) : sceRegMgrGetStr(key, data, size);
    default: return -1;
    }
}
#else
static const char *marker;
static int (*fake_reg)(long, void *, int, int);

void rp_activate_test_init(int (*reg)(long, void *, int, int), const char *path,
                           int (*get)(int32_t, void *), int (*set)(int32_t, int32_t))
{
    fake_reg = reg;
    marker = path;
    get_allowed = get;
    set_allowed = set;
}

static int access_reg(long key, void *data, int size, int writing)
{
    return fake_reg ? fake_reg(key, data, size, writing) : -1;
}
#endif

static int boot_id(int *boot)
{
    return access_reg(17235968, boot, sizeof *boot, 0);
}

static int save_marker(int uid)
{
    int boot;
    char tmp[1024];
    int rc = boot_id(&boot);
    LOG("activation: boot count rc=%d", rc);
    if (rc || !marker || !*marker ||
        snprintf(tmp, sizeof tmp, "%s.tmp", marker) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int ok = fprintf(f, "%d %d\n", uid, boot) > 0;
    if (!fclose(f) && ok && !rename(tmp, marker)) return 0;
    remove(tmp);
    return -1;
}

typedef struct { int uid; long offset; } target;

static rp_activate_result lookup(target *out, int audit)
{
    int uid = console_registered_dummy();
    if (audit) LOG("activation: registered dummy rc=%d", uid > 0 ? 0 : uid ? -1 : 1);
    if (uid <= 0) return uid ? RP_ACT_AMBIGUOUS : RP_ACT_NO_USER;

    int names = 0, ids = 0;
    long match = -1;
    for (int i = 0; i < 16; ++i) {
        long offset = i * 65536L;
        char name[17] = {0};
        int id = 0;
        int ur = access_reg(USER_ID + offset, &id, sizeof id, 0);
        int nr = access_reg(USER_NAME + offset, name, sizeof name, 0);
        if (ur || nr || !memchr(name, 0, sizeof name)) {
            if (audit) LOG("activation: slot %d unreadable uid rc=%d name rc=%d", i + 1, ur, nr);
            return RP_ACT_AMBIGUOUS;
        }
        int named = !strcmp(name, CONSOLE_DUMMY_NAME);
        names += named;
        ids += id == uid;
        if (named && id == uid) match = offset;
    }
    int ok = names == 1 && ids == 1 && match >= 0;
    if (audit) LOG("activation: slot check rc=%d", ok ? 0 : -1);
    if (!ok) return RP_ACT_AMBIGUOUS;
    *out = (target){uid, match};
    return RP_ACT_OK;
}

int rp_activate_restart_needed(void)
{
    FILE *f = marker && *marker ? fopen(marker, "r") : NULL;
    if (!f) return 0;
    long long uid, saved;
    char extra;
    int fields = fscanf(f, "%11lld %11lld %c", &uid, &saved, &extra);
    fclose(f);
    if (fields != 2 || uid <= 0) return 0;
    // The marker is saved before the first write, so it counts only once this user has an
    // account. A failed lookup proves nothing: keep asking for the restart.
    target dummy;
    uint64_t id = 0;
    rp_activate_result found = lookup(&dummy, 0);
    if (found == RP_ACT_NO_USER) return 0;
    if (found == RP_ACT_OK &&
        (dummy.uid != uid || (!access_reg(ACCOUNT + dummy.offset, &id, sizeof id, 0) && !id))) return 0;
    int now;
    return boot_id(&now) || now == saved;
}

static int remote_play(int32_t uid)
{
#ifdef __PROSPERO__
    pthread_once(&remote_once, remote_init);
#endif
    unsigned char value[16] = {0}; // UserService writes only the first byte.
    if (!get_allowed || !set_allowed || get_allowed(uid, value) || value[0] > 1) return -1;
    return value[0];
}

int rp_activate_remote_play_on(void)
{
    target dummy;
    if (lookup(&dummy, 0) != RP_ACT_OK) return -1;
    return remote_play(dummy.uid);
}

typedef struct { char type[17]; int flag; uint64_t id; } settings;

static rp_activate_result read_settings(long offset, settings *v, int initial)
{
    int ar = access_reg(ACCOUNT + offset, &v->id, sizeof v->id, 0);
    LOG("activation: read account rc=%d", ar);
    if (initial && ar) return RP_ACT_AMBIGUOUS;
    int tr = access_reg(TYPE + offset, v->type, sizeof v->type, 0);
    int fr = access_reg(FLAG + offset, &v->flag, sizeof v->flag, 0);
    LOG("activation: read type rc=%d flag rc=%d", tr, fr);
    return ar || tr || fr || !memchr(v->type, 0, sizeof v->type) ? RP_ACT_AMBIGUOUS : RP_ACT_OK;
}

static int matches(long offset, const settings *want)
{
    settings got = {0};
    int ok = read_settings(offset, &got, 0) == RP_ACT_OK && !strcmp(got.type, want->type) &&
             got.flag == want->flag && got.id == want->id;
    LOG("activation: verify rc=%d", ok ? 0 : -1);
    return ok;
}

// The slot still belongs to the same dummy: checked before every single write.
static int owned(target t)
{
    char name[17] = {0};
    int id = 0;
    int ok = console_registered_dummy() == t.uid &&
             !access_reg(USER_ID + t.offset, &id, sizeof id, 0) && id == t.uid &&
             !access_reg(USER_NAME + t.offset, name, sizeof name, 0) &&
             memchr(name, 0, sizeof name) && !strcmp(name, CONSOLE_DUMMY_NAME);
    if (!ok) LOG("activation: the slot changed; stopping");
    return ok;
}

static rp_activate_result enable_remote_play(void)
{
    target t, check;
    rp_activate_result result = lookup(&t, 1);
    if (result != RP_ACT_OK) return result;
    uint64_t id = 0, current = 0;
    if (rp_activate_restart_needed() || !rp_has_account(t.uid) ||
        access_reg(ACCOUNT + t.offset, &id, sizeof id, 0) || !id) return RP_ACT_NOT_READY;

    int on = remote_play(t.uid);
    if (on < 0) return RP_ACT_NOT_READY;
    if (on) return RP_ACT_OK;
    if (lookup(&check, 1) != RP_ACT_OK || t.uid != check.uid || t.offset != check.offset ||
        !rp_has_account(t.uid) || !owned(t) ||
        access_reg(ACCOUNT + t.offset, &current, sizeof current, 0) || current != id)
        return RP_ACT_AMBIGUOUS;

    int rc = set_allowed(t.uid, 1);
    LOG("activation: enable remote play rc=%d", rc);
    return !rc && owned(t) && remote_play(t.uid) == 1 ? RP_ACT_OK : RP_ACT_NOT_READY;
}

rp_activate_result rp_enable_remote_play(void)
{
    if (pthread_mutex_trylock(&activation)) return RP_ACT_BUSY;
    rp_activate_result result = enable_remote_play();
    pthread_mutex_unlock(&activation);
    return result;
}

static int write_field(target t, settings *v, int field)
{
    // The account comes last, so an interrupted activation never looks finished.
    const struct { long key; void *data; int size; } fields[] = {
        {TYPE, v->type, sizeof v->type},
        {FLAG, &v->flag, sizeof v->flag},
        {ACCOUNT, &v->id, sizeof v->id}
    };
    int rc = access_reg(fields[field].key + t.offset, fields[field].data, fields[field].size, 1);
    LOG("activation: write key=%ld rc=%d", fields[field].key, rc);
    return !rc;
}

// Asked right before every write: still our user, and no account but the one Dcord may have
// written (0 before that). Anything else is someone else's, and nothing more is touched.
static int may_write(target t, uint64_t ours)
{
    uint64_t id = 0;
    return owned(t) && !access_reg(ACCOUNT + t.offset, &id, sizeof id, 0) && (!id || id == ours);
}

// Undo only what was written, newest first. A failed write may have taken effect, so it counts.
static int restore(target t, settings *old, int written, uint64_t ours)
{
    LOG("activation: restoring %d values", written);
    if (written < 3) ours = 0; // the account was never written
    int ok = 1;
    while (written--) {
        if (!may_write(t, ours)) return 0;
        if (!write_field(t, old, written)) ok = 0;
    }
    return may_write(t, 0) && matches(t.offset, old) && ok;
}

static rp_activate_result activate(void)
{
    target t, check;
    rp_activate_result result = lookup(&t, 1);
    if (result != RP_ACT_OK) return result;
    settings old = {0}, active = {"np", 0x1002, UINT64_C(0x140fa1eeae988537)};
    result = read_settings(t.offset, &old, 1);
    if (result != RP_ACT_OK) return result;
    if (old.id) {
        // Dcord's own id with other settings is an activation that failed and couldn't be undone.
        if (old.id == active.id && (strcmp(old.type, active.type) || old.flag != active.flag))
            return RP_ACT_NOT_RESTORED;
        // The caller asks only while the PS5 doesn't show the account yet: it needs a restart.
        return save_marker(t.uid) ? RP_ACT_NOT_READY : RP_ACT_ALREADY;
    }
    if (lookup(&check, 1) != RP_ACT_OK || t.uid != check.uid || t.offset != check.offset ||
        !matches(t.offset, &old)) return RP_ACT_AMBIGUOUS;
    // Saved first: without it, a core restart would forget that the PS5 still needs one.
    if (save_marker(t.uid)) return RP_ACT_NOT_READY;

    int written = 0, ok = 1;
    while (ok && written < 3) {
        ok = may_write(t, 0);
        if (ok) ok = write_field(t, &active, written++);
    }
    if (ok && owned(t) && matches(t.offset, &active)) return RP_ACT_OK;
    result = restore(t, &old, written, active.id) ? RP_ACT_RESTORED : RP_ACT_NOT_RESTORED;
    remove(marker); // a restart must not make a failed activation look finished; asking again sorts it out
    return result;
}

rp_activate_result rp_activate_dummy(void)
{
    int rc = pthread_mutex_trylock(&activation);
    LOG("activation: begin rc=%d", rc);
    if (rc) return RP_ACT_BUSY;
    rp_activate_result result = activate();
    LOG("activation: finished rc=%d", result);
    pthread_mutex_unlock(&activation);
    return result;
}
