// SPDX-License-Identifier: AGPL-3.0-or-later
#include "capture_layouts.h"
#include "capture_layout_file.h"
#include "app_path.h"
#include "broadcast.h"
#include "capture_bc.h"
#include "capture_proto.h"

#include <cJSON.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "http.h"
#include "log.h"

#define CAP_LAYOUTS_MAX_JSON (128u * 1024u)
#define CAP_LAYOUTS_OK_TTL_S (6 * 3600)
#define CAP_LAYOUTS_RETRY_TTL_S (15 * 60)

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char bin_file[256] = CAP_LAYOUTS_BIN_FILE;
static char source_url[512] = CAP_LAYOUTS_DEFAULT_URL;
static capture_layouts_fetcher custom_fetcher;
static int in_flight;
static uint64_t last_attempt_s;
static uint64_t last_success_s;
static struct { uint32_t fw_min, fw_max; } hevc_ranges[CAP_LAYOUTS_MAX_PROFILES];
static uint32_t hevc_range_count;
static int hevc_ranges_loaded;

static uint64_t mono_sec(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec + 1u; // +1 so 0 always means "never"
}

static int layouts_host_allowed(const char *host)
{
    return host && strcmp(host, "raw.githubusercontent.com") == 0;
}

typedef struct {
    char *data;
    size_t len, cap;
} fetch_buf;

static int append_sink(void *user, const void *data, size_t len)
{
    fetch_buf *b = user;
    if (len > CAP_LAYOUTS_MAX_JSON || b->len + len > CAP_LAYOUTS_MAX_JSON)
        return 0;
    if (b->len + len + 1 > b->cap) {
        size_t cap = (b->len + len + 1) * 2;
        if (cap > CAP_LAYOUTS_MAX_JSON + 1)
            cap = CAP_LAYOUTS_MAX_JSON + 1;
        char *p = realloc(b->data, cap);
        if (!p)
            return 0;
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = 0;
    return 1;
}

static int default_fetch(const char *url, char **out_body, size_t *out_len)
{
    fetch_buf b = {0};
    int status = http_get_url(url, layouts_host_allowed, CAP_LAYOUTS_MAX_JSON, append_sink, &b);
    if (status != 200 || !b.data || b.len == 0) {
        free(b.data);
        return -1;
    }
    *out_body = b.data;
    *out_len = b.len;
    return 0;
}

static int parse_u64_item(const cJSON *item, uint64_t *out)
{
    if (!item || !out)
        return -1;
    if (cJSON_IsNumber(item)) {
        double d = item->valuedouble;
        if (d < 0.0 || d > 9007199254740991.0) // exact uint range in IEEE 754 double
            return -1;
        uint64_t v = (uint64_t)d;
        if ((double)v != d)
            return -1;
        *out = v;
        return 0;
    }
    if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
        const char *s = item->valuestring;
        if (s[0] < '0' || s[0] > '9')
            return -1;
        int base = 10;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            if (!s[2])
                return -1;
            base = 16;
            s += 2;
        }
        // strtoull itself would also take spaces, a sign or a second 0x here.
        if (s[strspn(s, base == 16 ? "0123456789abcdefABCDEF" : "0123456789")])
            return -1;
        char *end = NULL;
        errno = 0;
        unsigned long long v = strtoull(s, &end, base);
        if (errno != 0 || !end || *end != 0)
            return -1;
        *out = (uint64_t)v;
        return 0;
    }
    return -1;
}

static int parse_u32_item(const cJSON *item, uint32_t *out)
{
    uint64_t v = 0;
    if (parse_u64_item(item, &v) != 0 || v > UINT32_MAX)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static int parse_u16_item(const cJSON *item, uint16_t *out)
{
    uint64_t v = 0;
    if (parse_u64_item(item, &v) != 0 || v > UINT16_MAX)
        return -1;
    *out = (uint16_t)v;
    return 0;
}

static int parse_u8_item(const cJSON *item, uint8_t *out)
{
    uint64_t v = 0;
    if (parse_u64_item(item, &v) != 0 || v > UINT8_MAX)
        return -1;
    *out = (uint8_t)v;
    return 0;
}

static int parse_profile(const cJSON *obj, cap_layout_profile *p)
{
    if (!cJSON_IsObject(obj))
        return -1;
    memset(p, 0, sizeof *p);

    const cJSON *id = cJSON_GetObjectItemCaseSensitive(obj, "id");
    if (!cJSON_IsString(id) || !id->valuestring || !id->valuestring[0])
        return -1;
    size_t id_len = strlen(id->valuestring);
    if (id_len >= CAP_LAYOUT_ID_LEN)
        return -1;
    memcpy(p->id, id->valuestring, id_len + 1);

    if (parse_u32_item(cJSON_GetObjectItemCaseSensitive(obj, "fw_min"), &p->fw_min) != 0 ||
        parse_u32_item(cJSON_GetObjectItemCaseSensitive(obj, "fw_max"), &p->fw_max) != 0)
        return -1;

    const cJSON *codec = cJSON_GetObjectItemCaseSensitive(obj, "codec");
    if (codec) {
        if (!cJSON_IsString(codec) || !codec->valuestring)
            return -1;
        if (strcmp(codec->valuestring, "hevc") == 0)
            p->flags |= CAP_LAYOUT_HEVC;
        else if (strcmp(codec->valuestring, "avc") != 0)
            return -1;
    }

    const cJSON *verified = cJSON_GetObjectItemCaseSensitive(obj, "verified");
    if (verified) {
        if (!cJSON_IsBool(verified))
            return -1;
        if (cJSON_IsTrue(verified))
            p->flags |= CAP_LAYOUT_VERIFIED;
    }

    const cJSON *read_api = cJSON_GetObjectItemCaseSensitive(obj, "read_api");
    if (read_api) {
        if (!cJSON_IsString(read_api) || !read_api->valuestring)
            return -1;
        if (strcmp(read_api->valuestring, "read2") == 0)
            p->flags |= CAP_LAYOUT_READ2;
        else if (strcmp(read_api->valuestring, "read") != 0)
            return -1;
    }

    if (parse_u16_item(cJSON_GetObjectItemCaseSensitive(obj, "config_size"), &p->config_size) != 0 ||
        parse_u16_item(cJSON_GetObjectItemCaseSensitive(obj, "read_desc_size"), &p->read_desc_size) != 0)
        return -1;

    const cJSON *hdr_sz = cJSON_GetObjectItemCaseSensitive(obj, "headers_size");
    if (hdr_sz) {
        if (parse_u16_item(hdr_sz, &p->headers_size) != 0)
            return -1;
    } else {
        p->headers_size = 0x1a8u;
    }

    const cJSON *hdr_offs = cJSON_GetObjectItemCaseSensitive(obj, "headers_offsets");
    if (hdr_offs) {
        if (!cJSON_IsArray(hdr_offs) || cJSON_GetArraySize(hdr_offs) != 3)
            return -1;
        for (int i = 0; i < 3; i++) {
            if (parse_u16_item(cJSON_GetArrayItem(hdr_offs, i), &p->headers_offsets[i]) != 0)
                return -1;
        }
    } else if (p->flags & CAP_LAYOUT_HEVC) {
        p->headers_offsets[0] = 0x120u;
        p->headers_offsets[1] = 0x10u;
        p->headers_offsets[2] = 0x98u;
    } else {
        p->headers_offsets[0] = 0x10u;
        p->headers_offsets[1] = 0x98u;
        p->headers_offsets[2] = 0x120u;
    }

    const cJSON *mem_res = cJSON_GetObjectItemCaseSensitive(obj, "mem_reserve");
    if (mem_res) {
        if (!cJSON_IsObject(mem_res))
            return -1;
        if (parse_u16_item(cJSON_GetObjectItemCaseSensitive(mem_res, "req_size"), &p->mem_req_size) != 0 ||
            parse_u16_item(cJSON_GetObjectItemCaseSensitive(mem_res, "hdr2_size"), &p->mem_hdr2_size) != 0 ||
            parse_u16_item(cJSON_GetObjectItemCaseSensitive(mem_res, "hdr5_off"), &p->mem_hdr5_off) != 0)
            return -1;
    }

    const cJSON *fill_ff = cJSON_GetObjectItemCaseSensitive(obj, "fill_ff");
    if (fill_ff) {
        if (!cJSON_IsArray(fill_ff) || cJSON_GetArraySize(fill_ff) != 2)
            return -1;
        if (parse_u16_item(cJSON_GetArrayItem(fill_ff, 0), &p->fill_ff_off) != 0 ||
            parse_u16_item(cJSON_GetArrayItem(fill_ff, 1), &p->fill_ff_len) != 0)
            return -1;
    }

    const cJSON *u64_arr = cJSON_GetObjectItemCaseSensitive(obj, "u64");
    if (!cJSON_IsArray(u64_arr))
        return -1;
    int n64 = cJSON_GetArraySize(u64_arr);
    if (n64 <= 0 || (unsigned)n64 > CAP_LAYOUT_MAX_U64)
        return -1;
    p->u64_count = (uint8_t)n64;
    for (int i = 0; i < n64; i++) {
        const cJSON *pair = cJSON_GetArrayItem(u64_arr, i);
        if (!cJSON_IsArray(pair) || cJSON_GetArraySize(pair) != 2)
            return -1;
        if (parse_u16_item(cJSON_GetArrayItem(pair, 0), &p->u64_writes[i].off) != 0 ||
            parse_u64_item(cJSON_GetArrayItem(pair, 1), &p->u64_writes[i].val) != 0)
            return -1;
    }

    const cJSON *u32_arr = cJSON_GetObjectItemCaseSensitive(obj, "u32");
    if (u32_arr) {
        if (!cJSON_IsArray(u32_arr))
            return -1;
        int n32 = cJSON_GetArraySize(u32_arr);
        if (n32 < 0 || (unsigned)n32 > CAP_LAYOUT_MAX_U32)
            return -1;
        p->u32_count = (uint8_t)n32;
        for (int i = 0; i < n32; i++) {
            const cJSON *pair = cJSON_GetArrayItem(u32_arr, i);
            if (!cJSON_IsArray(pair) || cJSON_GetArraySize(pair) != 2)
                return -1;
            if (parse_u16_item(cJSON_GetArrayItem(pair, 0), &p->u32_writes[i].off) != 0 ||
                parse_u32_item(cJSON_GetArrayItem(pair, 1), &p->u32_writes[i].val) != 0)
                return -1;
        }
    }

    const cJSON *u8_arr = cJSON_GetObjectItemCaseSensitive(obj, "u8");
    if (u8_arr) {
        if (!cJSON_IsArray(u8_arr))
            return -1;
        int n8 = cJSON_GetArraySize(u8_arr);
        if (n8 < 0 || (unsigned)n8 > CAP_LAYOUT_MAX_U8)
            return -1;
        p->u8_count = (uint8_t)n8;
        for (int i = 0; i < n8; i++) {
            const cJSON *pair = cJSON_GetArrayItem(u8_arr, i);
            if (!cJSON_IsArray(pair) || cJSON_GetArraySize(pair) != 2)
                return -1;
            if (parse_u16_item(cJSON_GetArrayItem(pair, 0), &p->u8_writes[i].off) != 0 ||
                parse_u8_item(cJSON_GetArrayItem(pair, 1), &p->u8_writes[i].val) != 0)
                return -1;
        }
    }

    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(obj, "fields");
    if (!cJSON_IsObject(fields))
        return -1;
    if (parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "selector"), &p->selector_off) != 0 ||
        parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "fps_flag"), &p->fps_flag_off) != 0 ||
        parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "fps_x10"), &p->fps_x10_off) != 0 ||
        parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "output_mode"), &p->output_mode_off) != 0)
        return -1;

    const cJSON *bcap = cJSON_GetObjectItemCaseSensitive(fields, "bitrate_cap");
    if (bcap) {
        if (parse_u16_item(bcap, &p->bitrate_cap_off) != 0)
            return -1;
    }

    const cJSON *rate_mode = cJSON_GetObjectItemCaseSensitive(fields, "rate_mode");
    if (!cJSON_IsString(rate_mode) || !rate_mode->valuestring)
        return -1;
    if (strcmp(rate_mode->valuestring, "bitrate") == 0) {
        if (parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "bitrate_target"), &p->rate_off[0]) != 0 ||
            parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "bitrate_max"), &p->rate_off[1]) != 0 ||
            parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "bitrate_frame"), &p->rate_off[2]) != 0)
            return -1;
    } else if (strcmp(rate_mode->valuestring, "qp") == 0) {
        p->flags |= CAP_LAYOUT_QP_MODE;
        if (parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "qp_min"), &p->rate_off[0]) != 0 ||
            parse_u16_item(cJSON_GetObjectItemCaseSensitive(fields, "qp_max"), &p->rate_off[1]) != 0)
            return -1;
        p->rate_off[2] = 0;
    } else {
        return -1;
    }

    return cap_layout_validate(p);
}

int capture_layouts_parse_json(const char *json, size_t len,
                               cap_layout_profile *out, uint32_t max_profiles,
                               uint32_t *out_count)
{
    if (!json || len == 0 || len > CAP_LAYOUTS_MAX_JSON || !out || !out_count || max_profiles == 0)
        return -1;
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }
    int rc = -1;
    uint32_t schema = 0;
    const cJSON *profiles = cJSON_GetObjectItemCaseSensitive(root, "profiles");
    if (parse_u32_item(cJSON_GetObjectItemCaseSensitive(root, "schema"), &schema) != 0 ||
        schema != CAP_LAYOUTS_VERSION || !cJSON_IsArray(profiles))
        goto done;

    int n = cJSON_GetArraySize(profiles);
    if (n <= 0 || (uint32_t)n > CAP_LAYOUTS_MAX_PROFILES || (uint32_t)n > max_profiles)
        goto done;

    const cJSON *count_field = cJSON_GetObjectItemCaseSensitive(root, "count");
    if (count_field) {
        uint32_t declared = 0;
        if (parse_u32_item(count_field, &declared) != 0 || declared != (uint32_t)n)
            goto done;
    }

    for (int i = 0; i < n; i++) {
        if (parse_profile(cJSON_GetArrayItem(profiles, i), &out[i]) != 0)
            goto done;
        // Reject overlapping firmware ranges within the same codec so profile lookup is unambiguous.
        for (int j = 0; j < i; j++) {
            if ((out[i].flags & CAP_LAYOUT_HEVC) != (out[j].flags & CAP_LAYOUT_HEVC))
                continue;
            if (out[i].fw_min <= out[j].fw_max && out[j].fw_min <= out[i].fw_max)
                goto done;
        }
    }

    *out_count = (uint32_t)n;
    rc = 0;
done:
    cJSON_Delete(root);
    return rc;
}

int capture_layouts_write_bin(const char *path,
                              const cap_layout_profile *profiles, uint32_t count)
{
    if (!path || !path[0] || !profiles || count == 0 || count > CAP_LAYOUTS_MAX_PROFILES)
        return -1;
    uint8_t *buf = malloc(CAP_LAYOUT_FILE_MAX_BYTES);
    if (!buf)
        return -1;
    size_t len = 0;
    if (cap_layout_pack_file(buf, CAP_LAYOUT_FILE_MAX_BYTES, profiles, count, &len) != 0) {
        free(buf);
        return -1;
    }
    char tmp[300];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        free(buf);
        return -1;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) {
        free(buf);
        return -1;
    }
    struct stat st;
    int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    size_t off = 0;
    while (ok && off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            ok = 0;
            break;
        }
        off += (size_t)w;
    }
    if (ok && fsync(fd) != 0)
        ok = 0;
    close(fd);
    free(buf);
    if (ok && rename(tmp, path) == 0)
        return 0;
    unlink(tmp);
    return -1;
}

static void cache_hevc_ranges_locked(const cap_layout_profile *profiles, uint32_t count)
{
    hevc_range_count = 0;
    for (uint32_t i = 0; i < count && hevc_range_count < CAP_LAYOUTS_MAX_PROFILES; i++) {
        if (profiles[i].flags & CAP_LAYOUT_HEVC) {
            hevc_ranges[hevc_range_count].fw_min = profiles[i].fw_min;
            hevc_ranges[hevc_range_count].fw_max = profiles[i].fw_max;
            hevc_range_count++;
        }
    }
    hevc_ranges_loaded = 1;
}

static void load_hevc_ranges_from_disk(const char *path)
{
    uint32_t count;
    cap_layout_profile *profiles = capture_layouts_read(path, &count);
    if (profiles) {
        pthread_mutex_lock(&mu);
        if (!hevc_ranges_loaded)
            cache_hevc_ranges_locked(profiles, count);
        pthread_mutex_unlock(&mu);
    }
    free(profiles);
}

// The layouts.json shipped in the app: how many profiles, 0 when there is no usable file. Without
// the ones for this firmware where the helper's own record is measured: that proven path stays.
static uint32_t read_shipped(cap_layout_profile out[CAP_LAYOUTS_MAX_PROFILES], time_t *changed)
{
    uint32_t n = 0;
    size_t len = 0;
    struct stat st;
    char *json = malloc(CAP_LAYOUTS_MAX_JSON + 1);
    FILE *f = json ? fopen(app_asset(CAP_LAYOUTS_ASSET), "rb") : NULL;
    if (f) {
        *changed = fstat(fileno(f), &st) == 0 ? st.st_mtime : 0;
        len = fread(json, 1, CAP_LAYOUTS_MAX_JSON + 1, f); // one more than allowed: the parser refuses it
        fclose(f);
    }
    if (capture_layouts_parse_json(json, len, out, CAP_LAYOUTS_MAX_PROFILES, &n) != 0) {
        LOG("capture-layouts: no usable layouts in the app");
        n = 0;
    }
    free(json);
    const uint32_t fw = capture_firmware();
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n; i++) {
        const int proven = (out[i].flags & CAP_LAYOUT_HEVC) ? cap_hardware_h265(fw) : cap_layout_measured(fw);
        if (!proven || fw < out[i].fw_min || fw > out[i].fw_max)
            out[kept++] = out[i];
    }
    return kept;
}

// Where to (CAP_LAYOUTS_MAX_PROFILES long) has nothing for this console's firmware, takes it from
// more, for this firmware only: ranges in one file must not overlap. Profiles added.
static uint32_t fill_gaps(cap_layout_profile *to, uint32_t *count, const cap_layout_profile *more, uint32_t n)
{
    const uint32_t fw = capture_firmware(), before = *count;
    for (int hevc = 0; fw && hevc < 2; hevc++) {
        const cap_layout_profile *p = cap_layout_find(more, n, fw, hevc);
        if (!p || cap_layout_find(to, *count, fw, hevc) || *count == CAP_LAYOUTS_MAX_PROFILES)
            continue;
        to[*count] = *p;
        to[*count].fw_min = to[*count].fw_max = fw;
        ++*count;
    }
    return *count - before;
}

// At start, before any download, so that Go Live needs no network. The saved file wins unless the
// app's is newer: an app update may correct a layout.
static void install_shipped(const char *path)
{
    uint32_t have = 0, own = 0;
    time_t changed = 0;
    struct stat st;
    cap_layout_profile *shipped = calloc(CAP_LAYOUTS_MAX_PROFILES, sizeof *shipped);
    errno = 0;
    cap_layout_profile *saved = capture_layouts_read(path, &have); // CAP_LAYOUTS_MAX_PROFILES long
    if (!saved && errno == ENOMEM) // may well be a good file: not overwritten
        ;
    else if (shipped && (own = read_shipped(shipped, &changed)) > 0) {
        const int newer = !saved || stat(path, &st) != 0 || changed > st.st_mtime;
        const uint32_t added = newer ? fill_gaps(shipped, &own, saved, have) : fill_gaps(saved, &have, shipped, own);
        const cap_layout_profile *use = newer ? shipped : saved;
        const uint32_t count = newer ? own : have;
        if ((newer || added) && capture_layouts_write_bin(path, use, count) == 0) {
            LOG("capture-layouts: took the app's layouts, %u profiles", count);
            pthread_mutex_lock(&mu);
            cache_hevc_ranges_locked(use, count);
            pthread_mutex_unlock(&mu);
        } else if (newer || added)
            LOG("capture-layouts: failed to write %s", path);
    }
    free(saved);
    free(shipped);
}

static int run_fetch_locked(void)
{
    char url[512];
    char path[256];
    capture_layouts_fetcher fn = custom_fetcher ? custom_fetcher : default_fetch;
    snprintf(url, sizeof url, "%s", source_url);
    snprintf(path, sizeof path, "%s", bin_file);
    last_attempt_s = mono_sec();
    pthread_mutex_unlock(&mu);

    char *body = NULL;
    size_t body_len = 0;
    int rc = -1;
    cap_layout_profile *profiles = NULL;
    uint32_t count = 0;
    if (fn(url, &body, &body_len) == 0 && body && body_len > 0) {
        profiles = calloc(CAP_LAYOUTS_MAX_PROFILES, sizeof *profiles);
        if (profiles &&
            capture_layouts_parse_json(body, body_len, profiles, CAP_LAYOUTS_MAX_PROFILES, &count) == 0) {
            cap_layout_profile *shipped = calloc(CAP_LAYOUTS_MAX_PROFILES, sizeof *shipped);
            time_t changed;
            if (shipped)
                fill_gaps(profiles, &count, shipped, read_shipped(shipped, &changed));
            free(shipped);
            // Outside mu: Go Live's start and stop take it. in_flight keeps this the only writer.
            rc = capture_layouts_write_bin(path, profiles, count);
            if (rc == 0)
                LOG("capture-layouts: updated from GitHub, %u profiles", count);
            else
                LOG("capture-layouts: failed to write %s", path);
        } else {
            LOG("capture-layouts: invalid layouts.json from %s", url);
        }
    } else {
        LOG("capture-layouts: fetch failed from %s (using cached/built-in layouts)", url);
    }
    free(body);

    pthread_mutex_lock(&mu);
    if (rc == 0 && profiles) {
        last_success_s = mono_sec();
        cache_hevc_ranges_locked(profiles, count);
    }
    free(profiles);
    return rc;
}

static void *refresh_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&mu);
    (void)run_fetch_locked();
    in_flight = 0;
    pthread_mutex_unlock(&mu);
    return NULL;
}

static void spawn_refresh_locked(void)
{
    if (in_flight)
        return;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    in_flight = 1;
    pthread_t t;
    if (pthread_create(&t, &attr, refresh_thread, NULL) != 0)
        in_flight = 0;
    pthread_attr_destroy(&attr);
}

void capture_layouts_init(const char *path)
{
    pthread_mutex_lock(&mu);
    if (path && path[0])
        snprintf(bin_file, sizeof bin_file, "%s", path);
    char tmp[300];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", bin_file) < (int)sizeof tmp)
        unlink(tmp);
    pthread_mutex_unlock(&mu);
    install_shipped(bin_file); // nothing else runs yet
    if (bc_encoder_download_skip()) return;
    pthread_mutex_lock(&mu);
    spawn_refresh_locked();
    pthread_mutex_unlock(&mu);
}

void capture_layouts_refresh_async(void)
{
    if (bc_encoder_download_skip()) return;
    pthread_mutex_lock(&mu);
    uint64_t now = mono_sec();
    int attempt_ready = (last_attempt_s == 0) || (now - last_attempt_s >= CAP_LAYOUTS_RETRY_TTL_S);
    int stale = (last_success_s == 0) || (now - last_success_s >= CAP_LAYOUTS_OK_TTL_S);
    if (attempt_ready && stale)
        spawn_refresh_locked();
    pthread_mutex_unlock(&mu);
}

int capture_layouts_sync_now(void)
{
    pthread_mutex_lock(&mu);
    if (in_flight) {
        pthread_mutex_unlock(&mu);
        return -1;
    }
    in_flight = 1;
    int rc = run_fetch_locked();
    in_flight = 0;
    pthread_mutex_unlock(&mu);
    return rc;
}

int capture_layouts_has_hevc(uint32_t fw)
{
    if (!fw)
        return 0;
    char path[256];
    int need_load = 0;
    pthread_mutex_lock(&mu);
    if (!hevc_ranges_loaded) {
        snprintf(path, sizeof path, "%s", bin_file);
        need_load = 1;
    }
    pthread_mutex_unlock(&mu);
    if (need_load)
        load_hevc_ranges_from_disk(path);

    int found = 0;
    pthread_mutex_lock(&mu);
    for (uint32_t i = 0; i < hevc_range_count; i++) {
        if (fw >= hevc_ranges[i].fw_min && fw <= hevc_ranges[i].fw_max) {
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&mu);
    return found;
}

void capture_layouts_set_test_hooks(const char *path, const char *url,
                                    capture_layouts_fetcher fetcher)
{
    pthread_mutex_lock(&mu);
    snprintf(bin_file, sizeof bin_file, "%s", path && path[0] ? path : CAP_LAYOUTS_BIN_FILE);
    snprintf(source_url, sizeof source_url, "%s", url && url[0] ? url : CAP_LAYOUTS_DEFAULT_URL);
    custom_fetcher = fetcher;
    last_attempt_s = 0;
    last_success_s = 0;
    hevc_range_count = 0;
    hevc_ranges_loaded = 0;
    pthread_mutex_unlock(&mu);
}
