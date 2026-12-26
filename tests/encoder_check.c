// SPDX-License-Identifier: AGPL-3.0-or-later
#include "encoder_check.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static encoder_check fresh(uint32_t fw, uint64_t key)
{
    encoder_check s;
    encoder_check_init(&s, fw, key);
    return s;
}

static void state_rules(void)
{
    encoder_check s = fresh(1, 2);
    assert(!s.manual && !encoder_check_paired(&s));
    for (unsigned i = 0; i < 10; ++i) {
        assert(encoder_check_again(&s) && s.manual);
        s.manual = 0;
        encoder_check_result(&s, ENCODER_UNKNOWN, UINT64_MAX - i);
        assert(!s.manual && !s.refusals);
    }
    encoder_check_result(&s, ENCODER_REFUSED, 120);
    assert(s.refusals == 1 && !strcmp(encoder_check_status(&s), ""));
    encoder_check_result(&s, ENCODER_REFUSED, 119); // Clock rollback cannot count twice.
    encoder_check_result(&s, ENCODER_REFUSED, 719);
    encoder_check_result(&s, ENCODER_UNKNOWN, 719);
    assert(s.refusals == 1 && !s.manual);
    encoder_check_result(&s, ENCODER_REFUSED, 720);
    assert(s.refusals == 2 && !strcmp(encoder_check_status(&s), "failed"));
    assert(encoder_check_again(&s) && s.manual);
    s.manual = 0;
    encoder_check_result(&s, ENCODER_UNKNOWN, 721);
    assert(s.state == ENCODER_FAILED); // An inconclusive retest must retain fallback.
    encoder_check_result(&s, ENCODER_REFUSED, 1400);
    assert(s.refusals == 2 && s.state == ENCODER_FAILED);
    encoder_check_result(&s, ENCODER_OK, 1401);
    assert(!strcmp(encoder_check_status(&s), "ok") && !s.refusals);
    assert(!encoder_check_again(&s) && !s.manual); // works: once is enough
    encoder_check_result(&s, ENCODER_REFUSED, 1402);
    assert(!encoder_check_paired(&s) && s.state == ENCODER_WORKS && s.refusals == 1);
    encoder_check_result(&s, ENCODER_REFUSED, 2002);
    assert(s.state == ENCODER_FAILED);
    encoder_check_result(&s, ENCODER_OK, 2003);
    assert(s.state == ENCODER_WORKS && !s.refusals);

    s = fresh(1, 2);
    encoder_check_result(&s, ENCODER_STUCK, 121);
    assert(s.stuck_current && !s.refusals && !s.manual);
    assert(!encoder_check_again(&s));
    encoder_check_result(&s, ENCODER_UNKNOWN, 122);
    assert(s.stuck_current && !encoder_check_again(&s));
    encoder_check_result(&s, ENCODER_OK, 123);
    assert(!s.stuck_current && !encoder_check_again(&s));
}

static void layout_changes(void)
{
    encoder_check s = fresh(1, 2);
    encoder_check_result(&s, ENCODER_REFUSED, 120);
    encoder_check_result(&s, ENCODER_REFUSED, 720);
    assert(!encoder_check_refresh(&s, 2) && s.state == ENCODER_FAILED);
    assert(encoder_check_refresh(&s, 3));
    assert(s.state == ENCODER_NONE && !s.refusals && !s.refused_current && !s.last_refusal);
    assert(!s.manual);
    encoder_check_result(&s, ENCODER_REFUSED, 722);
    assert(s.refusals == 1 && s.state == ENCODER_NONE); // Never combine layout sets.
    encoder_check_result(&s, ENCODER_OK, 723);
    assert(encoder_check_refresh(&s, 4) && s.state == ENCODER_WORKS);
    assert(!s.manual);
    encoder_check_result(&s, ENCODER_STUCK, 725);
    assert(encoder_check_refresh(&s, 5));
    assert(s.stuck_current && !encoder_check_again(&s)); // New bytes cannot unjam a live helper.
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

static void files(void)
{
    char dir[] = "/tmp/dcord-encoder-XXXXXX", path[256], tmp[260], layout[256], victim[256];
    assert(mkdtemp(dir));
    snprintf(path, sizeof path, "%s/golive-encoder", dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(layout, sizeof layout, "%s/layouts.bin", dir);
    snprintf(victim, sizeof victim, "%s/victim", dir);
    encoder_check s = fresh(1, 2), loaded = fresh(1, 2);
    assert(!encoder_check_load(&loaded, path) && loaded.state == ENCODER_NONE);
    encoder_keys missing = encoder_check_keys(0x10200000u, layout);
    assert(missing.h264 && !(uint32_t)missing.h264 && !missing.h265);
    put(layout, "invalid");
    assert(encoder_check_keys(0x10200000u, layout).h264 == missing.h264);
    assert(encoder_check_keys(0x13000000u, layout).h264 != missing.h264);
    assert(encoder_check_keys(0x13000000u, layout).h265);

    encoder_check_result(&s, ENCODER_REFUSED, 120);
    assert(!encoder_check_save(&s, path));
    struct stat st;
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0600);
    assert(!access(path, F_OK) && access(tmp, F_OK));
    assert(!encoder_check_load(&loaded, path) && loaded.refusals == 1 && !loaded.refused_current);
    encoder_check_result(&loaded, ENCODER_REFUSED, 121); // earlier core run counts immediately
    assert(loaded.state == ENCODER_FAILED);
    assert(!encoder_check_save(&loaded, path));
    s = fresh(1, 2);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_FAILED);
    s = fresh(1, 3);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_NONE && !s.refusals);
    s = fresh(2, 2);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_NONE);

    encoder_check_result(&loaded, ENCODER_OK, 122);
    encoder_check_result(&loaded, ENCODER_REFUSED, 123);
    assert(encoder_check_again(&loaded));
    assert(!encoder_check_save(&loaded, path));
    s = fresh(1, 3);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_WORKS && !s.refusals);
    s = fresh(2, 2);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_NONE);
    s = fresh(1, 2);
    assert(!encoder_check_load(&s, path) && s.state == ENCODER_WORKS && s.refusals == 1);
    assert(!s.manual);

    s = fresh(1, 2);
    encoder_check_result(&s, ENCODER_STUCK, 121);
    assert(!encoder_check_save(&s, path));
    loaded = fresh(1, 2);
    assert(!encoder_check_load(&loaded, path) && !loaded.stuck_current && !loaded.manual);
    assert(!loaded.manual && encoder_check_again(&loaded));

    // Independent codec records retain only their own firmware picture.
    encoder_check h264 = fresh(1, 2), h265 = fresh(1, 2);
    encoder_check_result(&h265, ENCODER_OK, 200);
    assert(h264.state == ENCODER_NONE && h265.state == ENCODER_WORKS);
    assert(!encoder_check_save(&h265, path));
    encoder_check next = fresh(1, 99);
    assert(!encoder_check_load(&next, path) && next.state == ENCODER_WORKS);
    next = fresh(2, 99);
    assert(!encoder_check_load(&next, path) && next.state == ENCODER_NONE);
    h265 = fresh(1, 2); // A refused H.265 trial clears proof, without failed persistence.
    assert(!encoder_check_save(&h265, path));
    next = fresh(1, 2);
    assert(!encoder_check_load(&next, path) && next.state == ENCODER_NONE && !next.refusals);
    assert(h264.state == ENCODER_NONE);

    s = fresh(1, 2);
    encoder_check_result(&s, ENCODER_REFUSED, 120);
    assert(encoder_check_paired(&s) && !encoder_check_paired(&s));
    assert(!encoder_check_save(&s, path));
    loaded = fresh(1, 2);
    assert(!encoder_check_load(&loaded, path) && loaded.state == ENCODER_FAILED && loaded.refusals == 1);
    assert(!encoder_check_refresh(&loaded, 0)); // Missing download is not a new layout.
    assert(!encoder_check_refresh(&loaded, 2) && loaded.state == ENCODER_FAILED);
    assert(encoder_check_refresh(&loaded, 1ULL << 32 | 2) && loaded.state == ENCODER_NONE);

    // Old keys included the core version. Only pictures carry over.
    put(path, "encoder-check 2 1 2 1 1\n");
    loaded = fresh(1, 2);
    assert(!encoder_check_load(&loaded, path) && loaded.state == ENCODER_WORKS && !loaded.refusals);
    put(path, "encoder-check 2 1 2 2 2\n");
    loaded = fresh(1, 2);
    assert(!encoder_check_load(&loaded, path) && loaded.state == ENCODER_NONE && !loaded.refusals);
    put(path, "encoder-check 1 1 2 2 2 1\n");
    loaded = fresh(1, 2);
    (void)encoder_check_load(&loaded, path);
    assert(loaded.state == ENCODER_NONE && !loaded.refusals && !loaded.manual);
    const char *bad[] = {"", "garbage", "encoder-check 3 1 2 2 0\n", "encoder-check 2 1 2 3 0\n",
        "encoder-check 2 1 2 0 3\n", "encoder-check 2 1 2 2 1\n",
        "encoder-check 2 1 2 1 2\n", "encoder-check 2 1 2 0 0 trailing\n"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        put(path, bad[i]);
        loaded = fresh(1, 2);
        assert(encoder_check_load(&loaded, path) == -1 && loaded.state == ENCODER_NONE);
    }
    FILE *binary = fopen(path, "w");
    static const char embedded[] = "encoder-check 2 1 2 0 0\n\0junk";
    assert(binary && fwrite(embedded, 1, sizeof embedded - 1, binary) == sizeof embedded - 1 && !fclose(binary));
    loaded = fresh(1, 2);
    assert(encoder_check_load(&loaded, path) == -1);
    assert(!unlink(path));
    put(victim, "unchanged");
    assert(!symlink(victim, path));
    loaded = fresh(1, 2);
    assert(encoder_check_load(&loaded, path) == -1);
    assert(!unlink(path));
    assert(!symlink(victim, tmp));
    assert(encoder_check_save(&loaded, path) == -1);
    assert(!stat(victim, &st) && st.st_size == 9);
    assert(!unlink(tmp));
    assert(!mkdir(tmp, 0700));
    assert(encoder_check_save(&loaded, path) == -1);
    assert(!rmdir(tmp));

    s = fresh(0, 2);
    assert(!s.manual && !encoder_check_again(&s));
    encoder_check_result(&s, ENCODER_OK, 120);
    assert(s.state == ENCODER_NONE && !encoder_check_save(&s, path) && access(path, F_OK));
    assert(!unlink(victim) && !unlink(layout) && !rmdir(dir));
}

int main(void)
{
    state_rules();
    layout_changes();
    files();
    puts("encoder check: ok");
    return 0;
}
