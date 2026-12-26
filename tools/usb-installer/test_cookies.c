// SPDX-License-Identifier: AGPL-3.0-or-later
// Host unit tests for tools/usb-installer/cookies.c.
#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "cookies.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "test_cookies:%d: failed: %s\n", __LINE__, #cond);                     \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)
#define SQL(db, text) CHECK(sqlite3_exec(db, text, NULL, NULL, NULL) == SQLITE_OK)

static int count(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *q;
    CHECK(sqlite3_prepare_v2(db, sql, -1, &q, NULL) == SQLITE_OK && sqlite3_step(q) == SQLITE_ROW);
    int n = sqlite3_column_int(q, 0);
    sqlite3_finalize(q);
    return n;
}

static int own(const char *db)
{
    char path[256];
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s%s", db, (const char *[]){"", "-wal", "-shm"}[i]);
        if (chown(path, 1, 0) != 0) return 0;
    }
    return 1;
}

int main(void)
{
    char dir[] = "/tmp/dcord-cookies.XXXXXX", jar[128], local[128], store[192], why[400];
    CHECK(mkdtemp(dir));
    snprintf(jar, sizeof jar, "%s/NKCookie.jar.db", dir);
    snprintf(local, sizeof local, "%s/local", dir);
    snprintf(store, sizeof store, "%s/https_discord.com_0.localstorage", local);
    CHECK(cookies_clear_discord(dir, why, sizeof why) == 0); // browser never used
    CHECK(access(jar, F_OK) != 0);          // and nothing is created

    // The browser keeps its databases open (WAL) while the installer runs.
    sqlite3 *a, *b;
    CHECK(mkdir(local, 0700) == 0);
    CHECK(sqlite3_open(jar, &a) == SQLITE_OK && sqlite3_open(store, &b) == SQLITE_OK);
    SQL(a, "PRAGMA journal_mode=WAL; CREATE TABLE Cookie(name TEXT, value TEXT, domain TEXT);"
           "INSERT INTO Cookie VALUES (1,1,'discord.com'),(1,1,'.Discord.com'),"
           "(1,1,'.support.discord.com'),(1,1,'.discord.gg'),(1,1,'.discordapp.com'),"
           "(1,1,'.sony.com'),(1,1,'notdiscord.com'),(1,1,'discord.com.example.org')");
    SQL(b, "PRAGMA journal_mode=WAL; CREATE TABLE ItemTable(key TEXT, value BLOB);"
           "INSERT INTO ItemTable VALUES ('token',x'00')");
    if (geteuid() == 0) // as on the PS5: another uid owns the files, in folders open to all
        CHECK(chmod(dir, 0777) == 0 && chmod(local, 0777) == 0 && own(jar) && own(store));
    CHECK(cookies_clear_discord(dir, why, sizeof why) == 6);
    CHECK(geteuid() == getuid());
    CHECK(count(a, "SELECT count(*) FROM Cookie") == 3); // other sites, lookalikes included, stay
    CHECK(count(b, "SELECT count(*) FROM ItemTable") == 0);
    CHECK(cookies_clear_discord(dir, why, sizeof why) == 0);

    SQL(a, "BEGIN IMMEDIATE"); // a busy database is reported, not forced
    CHECK(cookies_clear_discord(dir, why, sizeof why) == -1);
    CHECK(strstr(why, "NKCookie.jar.db: database is locked, code 5") && !strstr(why, "localstorage"));
    SQL(a, "ROLLBACK");
    sqlite3_close(a);
    sqlite3_close(b);

    FILE *f = fopen(jar, "wb"); // not a database
    CHECK(f && fputs("this is not an SQLite database file", f) >= 0 && fclose(f) == 0);
    CHECK(cookies_clear_discord(dir, why, sizeof why) == -1);
    CHECK(unlink(jar) == 0 && unlink(store) == 0 && rmdir(local) == 0 && rmdir(dir) == 0);
    puts("test_cookies: ok");
    return 0;
}
