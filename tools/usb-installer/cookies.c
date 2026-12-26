// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cookies.h"
#include "../../src/data_path_errors.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

// The browser may have these files open: change rows under SQLite's own locks, never
// delete or replace the files. secure_delete zeroes the removed values.
static int run(const char *dir, const char *file, const char *sql, char *why, size_t cap)
{
    char path[512];
    struct stat st;
    int n = snprintf(path, sizeof path, "%s/%s", dir, file);
    if (n < 0 || (size_t)n >= sizeof path) return -1;
    errno = 0;
    int absent = lstat(path, &st) != 0;
    if (absent && data_path_absent_error(errno)) return 0;
    size_t used = strlen(why);
    if (absent || !S_ISREG(st.st_mode)) {
        snprintf(why + used, cap - used, " [%s: not a readable file, errno %d]", file, errno);
        return -1;
    }
    // The browser's files belong to its own uid, and uid 0 may not write them on the PS5: act as
    // the owner meanwhile. Files SQLite creates then belong to the browser too.
    uid_t self = geteuid();
    int other = st.st_uid != self;
    if (other && seteuid(st.st_uid) != 0) {
        snprintf(why + used, cap - used, " [%s: cannot act as its uid %d, errno %d]", file, (int)st.st_uid, errno);
        return -1;
    }
    sqlite3 *db = NULL;
    int removed = -1;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW, NULL) == SQLITE_OK) {
        sqlite3_busy_timeout(db, 2000);
        sqlite3_exec(db, "PRAGMA secure_delete=ON", NULL, NULL, NULL);
        if (sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK) removed = sqlite3_changes(db);
    }
    if (removed < 0)
        snprintf(why + used, cap - used, " [%s: %s, code %d, errno %d%s]", file, sqlite3_errmsg(db),
                 sqlite3_extended_errcode(db), sqlite3_system_errno(db),
                 db && sqlite3_db_readonly(db, "main") == 1 ? ", opened read-only" : "");
    sqlite3_close(db);
    if (other && seteuid(self) != 0) {
        snprintf(why + used, cap - used, " [cannot switch back to uid %d, errno %d]", (int)self, errno);
        return -1;
    }
    return removed;
}

#define SITE(d) "domain = '" d "' COLLATE NOCASE OR domain LIKE '%." d "'"

int cookies_clear_discord(const char *dir, char *why, size_t cap)
{
    why[0] = 0;
    int cookies = run(dir, "NKCookie.jar.db", "DELETE FROM Cookie WHERE " SITE("discord.com")
                      " OR " SITE("discordapp.com") " OR " SITE("discord.gg"), why, cap);
    int page = run(dir, "local/https_discord.com_0.localstorage", "DELETE FROM ItemTable",
                   why, cap);
    return cookies < 0 || page < 0 ? -1 : cookies + page;
}
