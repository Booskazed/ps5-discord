// SPDX-License-Identifier: AGPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "../src/console_user.h"
#include "../src/console_user_test.h"
#include "../src/log.h"
#include "../src/rp_activate.h"
#include "../src/rp_pair.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    UID = 125829376, NAME = 125829632, ACCOUNT = 125830400,
    TYPE = 125874183, FLAG = 125831168, STRIDE = 65536,
    TARGET = 6, DUMMY = 0x300,
    BOOT = 17235968
};

struct slot {
    int uid, flag;
    char name[17], type[17];
    uint64_t account;
};

static struct slot slots[16], before[16];
static char marker[128];
static struct {
    int boot, recurse, changed, identity_reads;
    long unreadable, wrong, writes[6];
    int count, fail_write, wrong_restore, steal, adopt;
} reg;
static struct {
    int account, on, reads, writes, ignore, fail;
} remote;

void log_printf(const char *fmt, ...) { (void)fmt; }

int rp_has_account(int32_t uid)
{
    assert(uid == DUMMY);
    return remote.account;
}

static int access_reg(long key, void *data, int size, int writing)
{
    if (reg.recurse) {
        reg.recurse = 0;
        assert(rp_activate_dummy() == RP_ACT_BUSY);
        assert(rp_enable_remote_play() == RP_ACT_BUSY);
    }
    if (key == reg.unreadable) return -1;
    if (key == BOOT) {
        assert(!writing && size == sizeof(int));
        memcpy(data, &reg.boot, sizeof(int));
        return 0;
    }

    int n = (key - UID) / STRIDE;
    assert(n >= 0 && n < 16);
    struct slot *s = &slots[n];
    long field = key - n * STRIDE;
    void *value;
    switch (field) {
    case UID:     value = &s->uid;     assert(size == 4); break;
    case NAME:    value = s->name;     assert(size == 17); break;
    case ACCOUNT: value = &s->account; assert(size == 8); break;
    case TYPE:    value = s->type;     assert(size == 17); break;
    case FLAG:    value = &s->flag;    assert(size == 4); break;
    default: assert(0); return -1;
    }
    if (writing) {
        assert(n == TARGET && (field == TYPE || field == FLAG || field == ACCOUNT));
        assert(reg.count < 6);
        reg.writes[reg.count++] = field;
        if (reg.count == reg.fail_write && reg.count > 3) return -1;
        memcpy(value, data, size); // Even a failed write may have taken effect.
        if (reg.count == reg.steal) { // deleted; the slot now belongs to someone else
            s->uid = 0x777; strcpy(s->name, "Bob"); s->account = 99; s->flag = 5;
        }
        if (reg.count == reg.adopt) slots[TARGET].account = 77;
        if (reg.count == reg.fail_write) return -1;
    } else {
        memcpy(data, value, size);
        if (n == TARGET && field == reg.changed && ++reg.identity_reads == 2)
            ((unsigned char *)data)[0] ^= 1;
        if (n == TARGET && field == reg.wrong && (reg.count == 3 || (reg.wrong_restore && reg.count == 6)))
            ((unsigned char *)data)[0] ^= 1;
    }
    return 0;
}

static int get_allowed(int32_t uid, void *out)
{
    assert(uid == DUMMY && !memcmp(out, (unsigned char[4]){0}, 4));
    ++remote.reads;
    if (remote.on < 0) return -1;
    *(unsigned char *)out = remote.on;
    return 0;
}

static int set_allowed(int32_t uid, int32_t on)
{
    assert(uid == DUMMY && on == 1);
    ++remote.writes;
    if (remote.fail) return -1;
    if (!remote.ignore) remote.on = on;
    return 0;
}

static void users(const char *name, int duplicate)
{
    console_user_test_reset();
    console_user_test_name(0x100, "Alice", 1);
    if (name) console_user_test_name(DUMMY, name, 1);
    if (duplicate) console_user_test_name(0x400, CONSOLE_DUMMY_NAME, 1);
    console_user_test_foreground(0x100);
    console_user_poll();
}

static void setup(void)
{
    unlink(marker);
    users(CONSOLE_DUMMY_NAME, 0);
    memset(&reg, 0, sizeof reg);
    memset(&remote, 0, sizeof remote);
    reg.boot = 42;
    for (int i = 0; i < 16; ++i)
        slots[i] = (struct slot){0x100 + i, 7, "Alice", "local", 1234 + i};
    slots[TARGET] = (struct slot){DUMMY, 2, CONSOLE_DUMMY_NAME, "local", 0};
    memcpy(before, slots, sizeof slots);
    rp_activate_test_init(access_reg, marker, get_allowed, set_allowed);
}

static void success(void)
{
    setup();
    assert(!rp_activate_restart_needed());
    reg.recurse = 1;
    assert(rp_activate_dummy() == RP_ACT_OK && !reg.recurse);
    assert(reg.count == 3 && reg.writes[0] == TYPE && reg.writes[1] == FLAG && reg.writes[2] == ACCOUNT);
    assert(!remote.reads && !remote.writes);
    assert(!memcmp(slots[TARGET].type, "np", 3) && slots[TARGET].flag == 0x1002);
    assert(slots[TARGET].account == UINT64_C(0x140fa1eeae988537));
    for (int i = 0; i < 16; ++i)
        if (i != TARGET) assert(!memcmp(&slots[i], &before[i], sizeof slots[i]));

    int uid, boot;
    FILE *f = fopen(marker, "r");
    assert(f && fscanf(f, "%d %d", &uid, &boot) == 2 && !fclose(f));
    assert(uid == DUMMY && boot == reg.boot);
    assert(rp_activate_restart_needed());
    rp_activate_test_init(access_reg, marker, get_allowed, set_allowed);
    assert(rp_activate_restart_needed());
    remote.account = 1;
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY && !remote.writes);
    ++reg.boot;
    reg.unreadable = BOOT;
    assert(rp_activate_restart_needed());
    reg.unreadable = 0;
    assert(!rp_activate_restart_needed());

    assert(rp_activate_remote_play_on() == 0);
    remote.on = -1;
    assert(rp_activate_remote_play_on() == -1);
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY && !remote.writes);
    remote.on = 0;
    reg.recurse = 1;
    assert(rp_enable_remote_play() == RP_ACT_OK && !reg.recurse && remote.writes == 1);
    assert(rp_activate_remote_play_on() == 1);
    assert(rp_enable_remote_play() == RP_ACT_OK && remote.writes == 1 && reg.count == 3);

    f = fopen(marker, "w");
    assert(f && fprintf(f, "%d %d\n", 0x100, reg.boot) > 0 && !fclose(f));
    rp_activate_test_init(access_reg, marker, get_allowed, set_allowed);
    assert(!rp_activate_restart_needed());
}

static void refused(rp_activate_result result)
{
    assert(rp_activate_dummy() == result);
    assert(!reg.count && access(marker, F_OK) != 0);
}

static void identity(void)
{
    setup();
    slots[TARGET].account = UINT64_C(0x140fa1904ba454ba);
    assert(rp_activate_dummy() == RP_ACT_ALREADY && !reg.count && rp_activate_restart_needed());
    setup(); // Dcord's id beside other settings: a failed undo, not a finished activation
    slots[TARGET].account = UINT64_C(0x140fa1eeae988537);
    refused(RP_ACT_NOT_RESTORED);
    setup();
    users(NULL, 0);
    refused(RP_ACT_NO_USER);
    setup();
    users("Dcord-live-dummy", 0);
    refused(RP_ACT_NO_USER);
    setup();
    users(CONSOLE_DUMMY_NAME, 1);
    refused(RP_ACT_AMBIGUOUS);
    setup();
    console_user_test_name(0x100, "Alice", 0);
    refused(RP_ACT_AMBIGUOUS);
    setup();
    slots[TARGET].uid = 0x400;
    slots[15].uid = DUMMY;
    refused(RP_ACT_AMBIGUOUS);
    setup();
    strcpy(slots[15].name, CONSOLE_DUMMY_NAME);
    refused(RP_ACT_AMBIGUOUS);
    setup();
    slots[15].uid = DUMMY;
    refused(RP_ACT_AMBIGUOUS);
    const int fields[] = {UID, NAME};
    for (int i = 0; i < 2; ++i) {
        setup();
        reg.unreadable = fields[i] + 15 * STRIDE;
        refused(RP_ACT_AMBIGUOUS);
        setup();
        reg.changed = fields[i];
        refused(RP_ACT_AMBIGUOUS);
    }
}

static void check_restore(int written)
{
    const long fields[] = {TYPE, FLAG, ACCOUNT};
    assert(reg.count == 2 * written && !remote.reads && !remote.writes);
    for (int i = 0; i < written; ++i) assert(reg.writes[written + i] == fields[written - 1 - i]);
}

static void failures(void)
{
    const long fields[] = {TYPE, FLAG, ACCOUNT};
    for (int i = 0; i < 3; ++i) {
        setup();
        reg.unreadable = fields[i] + TARGET * STRIDE;
        refused(RP_ACT_AMBIGUOUS);
        setup();
        reg.changed = fields[i];
        refused(RP_ACT_AMBIGUOUS);
        setup();
        reg.fail_write = i + 1;
        assert(rp_activate_dummy() == RP_ACT_RESTORED);
        check_restore(i + 1);
        assert(!memcmp(before, slots, sizeof slots));
        setup();
        reg.wrong = fields[i];
        if (fields[i] == ACCOUNT) { // not the id Dcord wrote: could be someone else's, so it stays
            assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED && reg.count == 3);
            assert(!rp_activate_restart_needed());
            continue;
        }
        assert(rp_activate_dummy() == RP_ACT_RESTORED);
        check_restore(3);
        assert(!memcmp(before, slots, sizeof slots));
    }
    setup();
    reg.wrong = FLAG;
    reg.fail_write = 4;
    assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED);
    check_restore(3);
    assert(slots[TARGET].account != 0 && !rp_activate_restart_needed());
    assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED); // still says so after a core restart
    assert(slots[TARGET].flag == 2 && !strcmp(slots[TARGET].type, "local"));

    setup();
    reg.wrong = FLAG;
    reg.wrong_restore = 1;
    assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED);
    check_restore(3);

    // Another user in the slot after any write: nothing more is written, not even to undo.
    for (int n = 1; n <= 3; ++n) {
        setup();
        reg.steal = n;
        assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED && reg.count == n);
        assert(slots[TARGET].uid == 0x777 && slots[TARGET].account == 99 && slots[TARGET].flag == 5);
        users(NULL, 0);
        assert(!rp_activate_restart_needed());
    }
    // An account that appears meanwhile is neither replaced nor cleared.
    for (int n = 1; n <= 3; ++n) {
        setup();
        reg.adopt = n;
        assert(rp_activate_dummy() == RP_ACT_NOT_RESTORED && reg.count == n);
        assert(slots[TARGET].account == 77 && !rp_activate_restart_needed());
        reg.adopt = 0;
        assert(rp_activate_dummy() == RP_ACT_ALREADY && rp_activate_restart_needed());
    }
    // Interrupted before the account, or the user was made again with the same id.
    setup();
    assert(rp_activate_dummy() == RP_ACT_OK && rp_activate_restart_needed());
    slots[TARGET].account = 0;
    assert(!rp_activate_restart_needed());

    // The restart note comes first: without it nothing is written.
    setup();
    reg.unreadable = BOOT;
    refused(RP_ACT_NOT_READY);
    setup();
    char bad_path[160];
    snprintf(bad_path, sizeof bad_path, "%s/missing/marker", marker);
    rp_activate_test_init(access_reg, bad_path, get_allowed, set_allowed);
    refused(RP_ACT_NOT_READY);

    // A failed user lookup does not hide a needed restart; a deleted user does.
    setup();
    assert(rp_activate_dummy() == RP_ACT_OK && rp_activate_restart_needed());
    console_user_test_name(0x100, "Alice", 0);
    assert(rp_activate_restart_needed());
    users(NULL, 0);
    assert(!rp_activate_restart_needed());
    unlink(marker);
}

static void remote_play(void)
{
    setup();
    remote.account = 1;
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY); // no registry account
    slots[TARGET].account = 123;
    remote.account = 0;
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY); // no UserService account
    remote.account = 1;
    remote.on = 2;
    assert(rp_activate_remote_play_on() == -1);
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY);
    remote.on = 0;
    rp_activate_test_init(access_reg, marker, NULL, set_allowed);
    assert(rp_activate_remote_play_on() == -1 && rp_enable_remote_play() == RP_ACT_NOT_READY);
    rp_activate_test_init(access_reg, marker, get_allowed, NULL);
    assert(rp_activate_remote_play_on() == -1 && rp_enable_remote_play() == RP_ACT_NOT_READY);
    assert(!remote.writes && !reg.count);

    rp_activate_test_init(access_reg, marker, get_allowed, set_allowed);
    remote.ignore = 1; // A successful setter alone is not enough.
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY && remote.writes == 1);
    remote.fail = 1;
    assert(rp_enable_remote_play() == RP_ACT_NOT_READY && remote.writes == 2);
    assert(!reg.count && access(marker, F_OK) != 0);

    setup();
    remote.account = 1;
    slots[TARGET].account = 123;
    slots[15].uid = DUMMY;
    assert(rp_activate_remote_play_on() == -1 && rp_enable_remote_play() == RP_ACT_AMBIGUOUS);
    slots[15].uid = 0x10f;
    users(NULL, 0);
    assert(rp_enable_remote_play() == RP_ACT_NO_USER);
    users(CONSOLE_DUMMY_NAME, 0);
    const int fields[] = {UID, NAME, ACCOUNT};
    for (int i = 0; i < 3; ++i) {
        reg.changed = fields[i];
        reg.identity_reads = 0;
        assert(rp_enable_remote_play() == RP_ACT_AMBIGUOUS);
    }
    assert(!remote.writes && !reg.count);
}

int main(void)
{
    char dir[] = "/tmp/dcord-activate-XXXXXX";
    assert(mkdtemp(dir));
    snprintf(marker, sizeof marker, "%s/marker", dir);
    success();
    identity();
    failures();
    remote_play();
    assert(!rmdir(dir));
    puts("offline activation: ok");
    return 0;
}
