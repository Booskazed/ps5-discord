// SPDX-License-Identifier: AGPL-3.0-or-later
#include "voice_people.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "data_path_errors.h"
#include "prefs.h"

#define PEOPLE_MAX 256
#define ID_MAX 20

typedef struct {
    char id[ID_MAX + 1];
    voice_person value;
} entry;

typedef struct {
    entry items[PEOPLE_MAX];
    int count;
} people;

static const voice_person defaults = {100, 0};
// io_lock serializes edits and user switches. Audio takes only lock, never across I/O.
static pthread_mutex_t io_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char file[221];
static people current;

static int valid_id(const char *id)
{
    if (!id || !*id)
        return 0;
    for (int i = 0; id[i]; i++)
        if (i >= ID_MAX || id[i] < '0' || id[i] > '9')
            return 0;
    return 1;
}

static int find(const people *p, const char *id)
{
    for (int i = 0; i < p->count; i++)
        if (!strcmp(p->items[i].id, id))
            return i;
    return p->count;
}

voice_person voice_people_get(const char *id)
{
    if (!valid_id(id))
        return defaults;
    pthread_mutex_lock(&lock);
    int i = find(&current, id);
    voice_person value = i < current.count ? current.items[i].value : defaults;
    pthread_mutex_unlock(&lock);
    return value;
}

static int update(people *p, const char *id, int volume, int muted, voice_person *result)
{
    int i = find(p, id);
    voice_person value = i < p->count ? p->items[i].value : defaults;
    if (volume != -1)
        value.volume = volume;
    if (muted != -1)
        value.muted = muted;
    if (value.volume == defaults.volume && value.muted == defaults.muted) {
        if (i < p->count)
            p->items[i] = p->items[--p->count];
    } else {
        if (i == PEOPLE_MAX)
            return -3;
        if (i == p->count) {
            strcpy(p->items[i].id, id);
            p->count++;
        }
        p->items[i].value = value;
    }
    if (result)
        *result = value;
    return 0;
}

static void parse_line(const char *line, void *ctx)
{
    while (isspace((unsigned char)*line))
        line++;
    size_t len = strspn(line, "0123456789");
    if (!len || len > ID_MAX || !isspace((unsigned char)line[len]))
        return;
    char id[ID_MAX + 1];
    memcpy(id, line, len);
    id[len] = 0;
    line += len;
    while (isspace((unsigned char)*line))
        line++;
    if (*line < '0' || *line > '9')
        return;
    char *end;
    long volume = strtol(line, &end, 10);
    if (volume > 200 || !isspace((unsigned char)*end))
        return;
    while (isspace((unsigned char)*end))
        end++;
    if (*end != '0' && *end != '1')
        return;
    int muted = *end++ - '0';
    while (isspace((unsigned char)*end))
        end++;
    if (!*end)
        update(ctx, id, (int)volume, muted, NULL);
}

static void publish(const people *next)
{
    pthread_mutex_lock(&lock);
    current = *next;
    pthread_mutex_unlock(&lock);
}

void voice_people_load(const char *data_dir, int32_t user)
{
    pthread_mutex_lock(&io_lock);
    people next = {0};
    file[0] = 0;
    if (user >= 0 && data_dir && *data_dir) {
        int n = snprintf(file, sizeof file, "%s/people-%08x", data_dir, (unsigned)user);
        if (n <= 0 || (size_t)n >= sizeof file)
            file[0] = 0;
        else {
            int fd = open(file, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
            // Not read in full: a save would replace the file with what is missing here.
            if ((fd >= 0 || !data_path_absent_error(errno)) && prefs_read_lines(fd, parse_line, &next) != 0)
                file[0] = 0;
        }
    }
    publish(&next);
    pthread_mutex_unlock(&io_lock);
}

static int save(const people *p)
{
    char buf[PEOPLE_MAX * (ID_MAX + 7) + 1]; // " 200 1\n" after each id
    size_t len = 0;
    for (int i = 0; i < p->count; i++) {
        const entry *e = &p->items[i];
        int n = snprintf(buf + len, sizeof buf - len, "%s %d %d\n", e->id,
                         e->value.volume, e->value.muted);
        if (n <= 0 || (size_t)n >= sizeof buf - len)
            return -1;
        len += (size_t)n;
    }
    return prefs_save_file(file, buf, len);
}

int voice_people_set(const char *id, int volume, int muted, voice_person *result)
{
    if (!valid_id(id) || volume < -1 || volume > 200 || muted < -1 || muted > 1 ||
        (volume == -1 && muted == -1))
        return -1;
    pthread_mutex_lock(&io_lock);
    people next = current; // all writers hold io_lock
    voice_person value;
    int rc = file[0] ? update(&next, id, volume, muted, &value) : -2;
    if (rc == 0 && save(&next) != 0)
        rc = -2;
    if (rc == 0) {
        publish(&next);
        if (result)
            *result = value;
    }
    pthread_mutex_unlock(&io_lock);
    return rc;
}

cJSON *voice_people_json(void)
{
    pthread_mutex_lock(&lock);
    people snapshot = current;
    pthread_mutex_unlock(&lock);
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return NULL;
    for (int i = 0; i < snapshot.count; i++) {
        const entry *e = &snapshot.items[i];
        cJSON *item = cJSON_AddObjectToObject(o, e->id);
        if (!item || !cJSON_AddNumberToObject(item, "volume", e->value.volume) ||
            !cJSON_AddBoolToObject(item, "muted", e->value.muted)) {
            cJSON_Delete(o);
            return NULL;
        }
    }
    return o;
}
