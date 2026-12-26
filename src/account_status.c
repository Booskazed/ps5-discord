// SPDX-License-Identifier: AGPL-3.0-or-later
#include "account_status.h"
#include <cJSON.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log.h"

// PreloadedUserSettings: the groups and fields used here. Discord puts the default in place of
// every field left out of a group it is sent, so the group goes back whole, unknown fields too.
enum { VERSIONS = 1, DATA_VERSION = 3, STATUS_GROUP = 11 };
enum { STATUS = 1, STATUS_EXPIRES = 4, STATUS_CREATED = 5 };
enum { WIRE_VARINT = 0, WIRE_64 = 1, WIRE_BYTES = 2, WIRE_32 = 5 };
#define SETTINGS_MAX 5242880 // base64 characters Discord takes
#define TRIES 3              // the settings changed elsewhere between the read and the write

typedef struct {
    const uint8_t *at, *end;
} span;
typedef struct {
    uint64_t number, value; // value: a varint
    int wire;
    span whole, bytes; // whole: with its tag
} field;

static int varint(span *s, uint64_t *out)
{
    *out = 0;
    for (int shift = 0; shift < 64 && s->at < s->end; shift += 7) {
        const uint8_t b = *s->at++;
        if (shift == 63 && b > 1)
            return -1; // more than 64 bits
        *out |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80))
            return 0;
    }
    return -1;
}

// 1: a field, 0: the end, -1: broken.
static int next_field(span *s, field *f)
{
    if (s->at == s->end)
        return 0;
    uint64_t tag, len = 0;
    f->whole.at = s->at;
    if (varint(s, &tag) != 0 || tag > UINT32_MAX || !(f->number = tag >> 3))
        return -1;
    f->wire = (int)(tag & 7);
    f->value = 0;
    if (f->wire == WIRE_VARINT) {
        if (varint(s, &f->value) != 0)
            return -1;
    } else if (f->wire == WIRE_64 || f->wire == WIRE_32)
        len = f->wire == WIRE_64 ? 8 : 4;
    else if (f->wire != WIRE_BYTES || varint(s, &len) != 0)
        return -1;
    if (len > (uint64_t)(s->end - s->at))
        return -1;
    f->bytes = (span){s->at, s->at + len};
    s->at += len;
    f->whole.end = s->at;
    return 1;
}

// The only field `number` with this wire type. 1: found, 0: not there, -1: broken, twice or another type.
static int only_field(span s, uint64_t number, int wire, field *out)
{
    field f;
    int r, found = 0;
    while ((r = next_field(&s, &f)) == 1)
        if (f.number == number) {
            if (found++ || f.wire != wire)
                return -1;
            *out = f;
        }
    return r < 0 ? -1 : found;
}

static const char *known(span text)
{
    static const char *const all[] = {"online", "idle", "dnd", "invisible"};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++)
        if ((size_t)(text.end - text.at) == strlen(all[i]) && memcmp(text.at, all[i], strlen(all[i])) == 0)
            return all[i];
    return NULL;
}

// The status in the group: a StringValue, whose field 1 is the text.
static const char *status_in(span group)
{
    field box, text;
    if (only_field(group, STATUS, WIRE_BYTES, &box) != 1 || only_field(box.bytes, 1, WIRE_BYTES, &text) != 1)
        return NULL;
    return known(text.bytes);
}

const char *account_status_known(const char *status)
{
    const uint8_t *s = (const uint8_t *)status;
    return s ? known((span){s, s + strlen(status)}) : NULL;
}

static void wipe(void *p, size_t n)
{
    if (p)
        mbedtls_platform_zeroize(p, n);
    free(p);
}

static uint8_t *decode(const char *b64, size_t *cap, span *out)
{
    const size_t n = b64 ? strlen(b64) : 0;
    if (n == 0 || n > SETTINGS_MAX)
        return NULL;
    size_t len = 0;
    uint8_t *raw = malloc(*cap = n);
    if (!raw || mbedtls_base64_decode(raw, n, &len, (const unsigned char *)b64, n) != 0) {
        wipe(raw, n);
        return NULL;
    }
    *out = (span){raw, raw + len};
    return raw;
}

// The version of the settings. 0: none, or not readable.
static uint32_t version_in(span all)
{
    field versions, v;
    if (only_field(all, VERSIONS, WIRE_BYTES, &versions) != 1 ||
        only_field(versions.bytes, DATA_VERSION, WIRE_VARINT, &v) != 1 || v.value > UINT32_MAX)
        return 0;
    return (uint32_t)v.value;
}

static account_status status_of(span all)
{
    account_status s = {.version = version_in(all)};
    field group, end;
    if (only_field(all, STATUS_GROUP, WIRE_BYTES, &group) != 1)
        return s;
    s.status = status_in(group.bytes);
    const int has_end = only_field(group.bytes, STATUS_EXPIRES, WIRE_64, &end);
    s.timed = has_end < 0 || (has_end && memcmp(end.bytes.at, "\0\0\0\0\0\0\0", 8) != 0);
    return s;
}

account_status account_status_read(const char *settings)
{
    size_t cap = 0;
    span all;
    uint8_t *raw = decode(settings, &cap, &all);
    const account_status s = raw ? status_of(all) : (account_status){0};
    wipe(raw, cap);
    return s;
}

// What was picked, and it stays: one that ends by itself would show you again later.
static int is_picked(const account_status *s, const char *status)
{
    return s->status && !s->timed && strcmp(s->status, status) == 0;
}

static uint8_t *put_varint(uint8_t *p, uint64_t v)
{
    for (; v > 0x7f; v >>= 7)
        *p++ = (uint8_t)(v | 0x80);
    *p++ = (uint8_t)v;
    return p;
}

// The PATCH body, or NULL: not safe to change, or not needed (*now is the status already).
static char *change(const char *settings, const char *status, size_t *cap, account_status *now)
{
    size_t raw_cap = 0, out_cap = 0;
    span all, rest = {0};
    field group, f;
    char *json = NULL;
    uint8_t *raw = decode(settings, &raw_cap, &all), *out = NULL;
    *now = (account_status){0};
    if (!raw)
        return NULL;
    *now = status_of(all);
    const int has = only_field(all, STATUS_GROUP, WIRE_BYTES, &group);
    if (has < 0 || !now->version || is_picked(now, status))
        goto end;
    if (has)
        rest = group.bytes;
    const size_t n = strlen(status), group_max = (has ? (size_t)(rest.end - rest.at) : 0) + 32;
    if (!(out = malloc(out_cap = 2 * group_max)))
        goto end;
    uint8_t *const body = out + group_max, *p = body;
    *p++ = STATUS << 3 | WIRE_BYTES;
    *p++ = (uint8_t)(n + 2);
    *p++ = 1 << 3 | WIRE_BYTES;
    *p++ = (uint8_t)n;
    memcpy(p, status, n);
    p += n;
    int r;
    while ((r = next_field(&rest, &f)) == 1) {
        // The end time belongs to the status before: kept, it would end the new one early.
        if (f.number == STATUS || f.number == STATUS_EXPIRES || f.number == STATUS_CREATED)
            continue;
        const size_t len = (size_t)(f.whole.end - f.whole.at);
        memcpy(p, f.whole.at, len);
        p += len;
    }
    if (r < 0)
        goto end;
    const size_t body_len = (size_t)(p - body);
    uint8_t *q = out;
    *q++ = STATUS_GROUP << 3 | WIRE_BYTES;
    q = put_varint(q, body_len);
    memmove(q, body, body_len);
    const size_t len = (size_t)(q - out) + body_len, json_cap = len / 3 * 4 + 96;
    if ((json = malloc(json_cap))) {
        size_t at = (size_t)snprintf(json, json_cap, "{\"settings\":\""), b64 = 0;
        if (mbedtls_base64_encode((unsigned char *)json + at, json_cap - at, &b64, out, len) != 0) {
            wipe(json, json_cap);
            json = NULL;
            goto end;
        }
        snprintf(json + at + b64, json_cap - at - b64, "\",\"required_data_version\":%u}", (unsigned)now->version);
        *cap = json_cap;
    }
end:
    wipe(out, out_cap);
    wipe(raw, raw_cap);
    return json;
}

// Discord's answer. The settings in it are the caller's to wipe with the answer.
typedef struct {
    http_response http;
    cJSON *json;
    const char *settings;
    int out_of_date;
} answer;

static answer ask_discord(account_status_request ask, void *ctx, const char *method, const char *body)
{
    answer a = {.http = ask(ctx, method, body)};
    if (a.http.status == 200 && a.http.body)
        a.json = cJSON_Parse(a.http.body);
    a.settings = cJSON_GetStringValue(cJSON_GetObjectItem(a.json, "settings"));
    a.out_of_date = cJSON_IsTrue(cJSON_GetObjectItem(a.json, "out_of_date"));
    return a;
}

static void drop_answer(answer *a)
{
    if (a->settings)
        mbedtls_platform_zeroize((char *)a->settings, strlen(a->settings));
    cJSON_Delete(a->json);
    wipe(a->http.body, a->http.body_len);
    *a = (answer){0};
}

account_status_result account_status_save(const char *status, account_status_request ask, void *ctx, account_status *saved)
{
    account_status_result failed = ACCOUNT_STATUS_FAILED;
    for (int i = 0; i < TRIES; i++) {
        answer a = ask_discord(ask, ctx, "GET", NULL);
        size_t cap = 0;
        const int read = a.http.status;
        char *body = change(a.settings, status, &cap, saved);
        drop_answer(&a);
        if (read == 0)
            return ACCOUNT_STATUS_DROPPED;
        if (!body) {
            if (is_picked(saved, status))
                return ACCOUNT_STATUS_SAVED;
            LOG("status: not saved, reading the settings gave %d", read);
            return failed;
        }
        a = ask_discord(ask, ctx, "PATCH", body);
        wipe(body, cap);
        const int sent = a.http.status, stale = a.out_of_date;
        *saved = account_status_read(stale ? NULL : a.settings);
        drop_answer(&a);
        if (sent == 0)
            return ACCOUNT_STATUS_DROPPED;
        if (stale) { // Discord threw it away: read what is new, then again
            failed = ACCOUNT_STATUS_UNCONFIRMED; // another device may have changed the status itself
            continue;
        }
        if (is_picked(saved, status))
            return ACCOUNT_STATUS_SAVED;
        if (sent >= 400 && sent < 500) {
            LOG("status: not saved, Discord answered %d", sent);
            return failed;
        }
        // No answer, or none that says it: it may have been saved all the same.
        a = ask_discord(ask, ctx, "GET", NULL);
        const int again = a.http.status;
        *saved = account_status_read(a.settings);
        drop_answer(&a);
        if (again == 0)
            return ACCOUNT_STATUS_DROPPED;
        LOG("status: write %d, read again %d", sent, again);
        return is_picked(saved, status) ? ACCOUNT_STATUS_SAVED : ACCOUNT_STATUS_UNCONFIRMED;
    }
    LOG("status: not saved, the settings kept changing");
    return failed;
}
