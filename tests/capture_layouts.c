// SPDX-License-Identifier: AGPL-3.0-or-later
// Host unit tests for capture_layout_def.h, capture/layouts.json, and src/capture_layouts.c.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "capture_layout_def.h"
#include "capture_layouts.h"

// Stubs for http_get_url and log_msg so this test links cleanly without TLS/mbedTLS.
#include "http.h"
#include "log.h"
int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit,
                 http_sink sink, void *user)
{
    (void)url; (void)allowed; (void)limit; (void)sink; (void)user;
    return -1;
}
static int skip_download;
int bc_encoder_download_skip(void) { return skip_download; }
static uint32_t console_fw = 0x14420001u;
uint32_t capture_firmware(void) { return console_fw; }
static const char *shipped = "/nonexistent"; // the layouts.json in the app
const char *app_asset(const char *name) { assert(!strcmp(name, "capture-layouts.json")); return shipped; }
void log_printf(const char *fmt, ...) { (void)fmt; }

// Reference legacy build_config() for byte-for-byte equivalence checks against capture/layouts.json.
static void ref_put32(uint8_t *p, size_t at, uint32_t n) { memcpy(p + at, &n, 4); }
static void ref_put64(uint8_t *p, size_t at, uint64_t n) { memcpy(p + at, &n, 8); }
static size_t ref_build_config(uint8_t *p, int shift, uint32_t mode,
                               uint32_t selector, uint32_t fps_flag, uint32_t bitrate, uint32_t fps)
{
    if (shift == -0xb0) {
        static const struct { size_t at; uint64_t size; } h0403[] = {
            {0x00, 0x230}, {0x08, 0x28}, {0x30, 0x48}, {0x38, 0x18}, {0x50, 0x10},
            {0x78, 0x18}, {0x90, 0x68}, {0x98, 0x20}, {0xb8, 0x18}, {0xd0, 0x10},
            {0xe0, 0x18}, {0x148, 0xe8}, {0x150, 0x40}, {0x190, 0x88}, {0x220, 0x10}
        };
        memset(p, 0, CAP_RECORD_CAPACITY);
        for (unsigned i = 0; i < sizeof h0403 / sizeof *h0403; i++)
            ref_put64(p, h0403[i].at, h0403[i].size);
        ref_put32(p, 0x14, 2); ref_put32(p, 0x18, selector); ref_put32(p, 0x1c, fps_flag);
        ref_put32(p, 0x28, 180); ref_put32(p, 0x84, fps * 10);
        ref_put32(p, 0xa0, bitrate); ref_put32(p, 0xa4, bitrate);
        ref_put32(p, 0xa8, (uint32_t)((uint64_t)bitrate * 1001 / (fps * 1000u)));
        ref_put32(p, 0x218, mode); ref_put32(p, 0x21c, 2);
        ref_put32(p, 0x228, 1); p[0x22c] = 1;
        return 0x230;
    }
    static const struct { size_t at; uint64_t size; } headers[] = {
        {0, 0x2e0}, {8, 0x28}, {0x30, 0x58}, {0x38, 0x18}, {0x50, 0x10}, {0x88, 0x30},
        {0xb8, 0xe0}, {0xc0, 0x20}, {0xe0, 0x20}, {0x100, 0x20}, {0x120, 0x18},
        {0x1e8, 0xf8}, {0x1f0, 0x28}, {0x218, 0x88}, {0x2a8, 0x10}
    };
    memset(p, 0, CAP_RECORD_CAPACITY);
    for (unsigned i = 0; i < sizeof headers / sizeof *headers; i++) {
        size_t at = headers[i].at;
        if (shift < 0 && at > 0xb8 && at < 0x198) continue;
        ref_put64(p, at >= 0x198 ? (size_t)((ptrdiff_t)at + shift) : at,
                  at == 0 || at == 0xb8 ? (uint64_t)((int)headers[i].size + shift) : headers[i].size);
    }
    ref_put32(p, 0x14, 2); ref_put32(p, 0x18, selector); ref_put32(p, 0x1c, fps_flag);
    ref_put32(p, 0x28, 180); ref_put32(p, 0x94, fps * 10);
    if (shift >= 0) {
        ref_put32(p, 0xc8, bitrate); ref_put32(p, 0xcc, bitrate);
        ref_put32(p, 0xd0, (uint32_t)((uint64_t)bitrate * 1001 / (fps * 1000u)));
    } else {
        uint32_t qp = bitrate >= 20000000u ? 21 : bitrate >= 12000000u ? 24 : bitrate >= 8000000u ? 27 : 30;
        size_t at = shift == -0x20 ? 0xac : 0xc4;
        ref_put32(p, at, qp); ref_put32(p, at + 4, qp + 4);
    }
    ref_put32(p, (size_t)(0x2a0 + shift), mode); ref_put32(p, (size_t)(0x2a4 + shift), 2);
    ref_put32(p, (size_t)(0x2b0 + shift), 1); p[0x2b4 + shift] = 1;
    return (size_t)(0x2e0 + shift);
}

static char *read_entire_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    assert(sz > 0);
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    buf[sz] = 0;
    *out_len = (size_t)sz;
    return buf;
}

static const cap_layout_profile *find_fw(const cap_layout_profile *ps, uint32_t n, uint32_t fw, int hevc)
{
    uint32_t want = hevc ? CAP_LAYOUT_HEVC : 0u;
    for (uint32_t i = 0; i < n; i++)
        if ((ps[i].flags & CAP_LAYOUT_HEVC) == want && fw >= ps[i].fw_min && fw <= ps[i].fw_max)
            return &ps[i];
    return NULL;
}

static const char *mock_body;
static size_t mock_len;
static int mock_calls;
static int mock_fail;
static int mock_fetch(const char *url, char **out_body, size_t *out_len)
{
    (void)url;
    mock_calls++;
    if (mock_fail) return -1;
    char *copy = malloc(mock_len + 1);
    assert(copy != NULL);
    memcpy(copy, mock_body, mock_len);
    copy[mock_len] = 0;
    *out_body = copy;
    *out_len = mock_len;
    return 0;
}

int main(void)
{
    // 1. Validate the real repo capture/layouts.json (non-overlapping ranges, valid bounds,
    //    and byte-for-byte match against legacy build_config across all firmware families).
    size_t json_len = 0;
    char *json = read_entire_file("capture/layouts.json", &json_len);
    cap_layout_profile profiles[CAP_LAYOUTS_MAX_PROFILES];
    uint32_t count = 0;
    assert(capture_layouts_parse_json(json, json_len, profiles, CAP_LAYOUTS_MAX_PROFILES, &count) == 0);
    const uint32_t count_all = count;
    assert(count >= 4);

    static const struct { uint32_t fw; int shift; uint16_t desc; int verified; } cases[] = {
        {0x04030000u, -0xb0, 0x58, 1},
        {0x09000000u, -0x20, 0x70, 0},
        {0x10200000u, -0x18, 0x70, 1},
        {0x13000040u,  0x00, 0x70, 1},
        {0x13400000u,  0x08, 0x70, 0},
        {0x14000000u,  0x08, 0x70, 0},
        {0x14100000u,  0x08, 0x70, 0},
        {0x14ffffffu,  0x08, 0x70, 0},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        const cap_layout_profile *p = find_fw(profiles, count, cases[i].fw, 0);
        assert(p != NULL);
        assert(p->read_desc_size == cases[i].desc);
        assert(((p->flags & CAP_LAYOUT_VERIFIED) != 0) == cases[i].verified);
        uint8_t got[CAP_RECORD_CAPACITY], want[CAP_RECORD_CAPACITY];
        size_t got_sz = cap_layout_build_record(got, sizeof got, p, 0x30, 4, 1, 15000000u, 60);
        size_t want_sz = ref_build_config(want, cases[i].shift, 0x30, 4, 1, 15000000u, 60);
        assert(got_sz == want_sz);
        assert(memcmp(got, want, CAP_RECORD_CAPACITY) == 0);
    }

    // 1b. Validate fw-1300-hevc in capture/layouts.json against the exact FW13 HEVC record
    //     at both 720p (selector=3 -> 0x40000) and 1080p (selector=4 -> 0x60000).
    const cap_layout_profile *hevc13 = find_fw(profiles, count, 0x13000040u, 1);
    assert(hevc13 != NULL);
    assert((hevc13->flags & (CAP_LAYOUT_HEVC | CAP_LAYOUT_VERIFIED | CAP_LAYOUT_READ2)) ==
           (CAP_LAYOUT_HEVC | CAP_LAYOUT_VERIFIED | CAP_LAYOUT_READ2));
    assert(hevc13->read_desc_size == 0x88u);
    assert(hevc13->mem_req_size == 0x90u && hevc13->mem_hdr2_size == 0x58u && hevc13->mem_hdr5_off == 0x198u);
    assert(hevc13->headers_offsets[0] == 0x120u && hevc13->headers_offsets[1] == 0x10u && hevc13->headers_offsets[2] == 0x98u);
    for (uint32_t sel = 3; sel <= 4; sel++) {
        uint8_t got[CAP_RECORD_CAPACITY], want[CAP_RECORD_CAPACITY];
        size_t got_sz = cap_layout_build_record(got, sizeof got, hevc13, 0x30, sel, 1, 15000000u, 60);
        size_t want_sz = ref_build_config(want, 0, 0x30, sel, 1, 15000000u, 60);
        ref_put32(want, 0x24, 1);
        ref_put32(want, 0x44, 1); ref_put32(want, 0x48, 1); want[0x58] = 1;
        ref_put32(want, 0x5c, 9); ref_put64(want, 0x60, 0x18); want[0x68] = 1;
        ref_put32(want, 0x98, 1); ref_put32(want, 0xd4, 35); ref_put32(want, 0xd8, 0x33);
        want[0x108] = 1; ref_put32(want, 0x10c, sel == 4 ? 0x60000u : 0x40000u);
        want[0x128] = 1; ref_put32(want, 0x12c, 0x19); ref_put64(want, 0x188, 0x10);
        want[0x190] = 1; ref_put32(want, 0x194, 1);
        memset(want + 0x220, 0xff, 0x80);
        ref_put64(want, 0x2b8, 0x10); ref_put32(want, 0x2c0, 1); ref_put32(want, 0x2c4, 0x6e);
        assert(got_sz == want_sz);
        assert(memcmp(got, want, CAP_RECORD_CAPACITY) == 0);
    }

    // 1c. Validate Full 14.xx HEVC profile (unverified until live console test, matched to 14.00 dump: +0x188 = 0x18).
    static const uint32_t hevc14_fws[] = {0x14000000u, 0x14000039u, 0x14100000u, 0x14230000u, 0x14ffffffu};
    for (unsigned i = 0; i < sizeof hevc14_fws / sizeof *hevc14_fws; i++) {
        const cap_layout_profile *hevc14 = find_fw(profiles, count, hevc14_fws[i], 1);
        assert(hevc14 != NULL);
        assert((hevc14->flags & (CAP_LAYOUT_HEVC | CAP_LAYOUT_VERIFIED | CAP_LAYOUT_READ2)) ==
               (CAP_LAYOUT_HEVC | CAP_LAYOUT_READ2));
        assert(hevc14->read_desc_size == 0x88u && hevc14->headers_size == 0x1a8u);
        assert(hevc14->mem_req_size == 0x90u && hevc14->mem_hdr2_size == 0x58u && hevc14->mem_hdr5_off == 0x1a0u);
        assert(hevc14->headers_offsets[0] == 0x120u && hevc14->headers_offsets[1] == 0x10u && hevc14->headers_offsets[2] == 0x98u);
        for (uint32_t sel = 3; sel <= 4; sel++) {
            uint8_t got[CAP_RECORD_CAPACITY], want[CAP_RECORD_CAPACITY];
            size_t got_sz = cap_layout_build_record(got, sizeof got, hevc14, 0x30, sel, 1, 15000000u, 60);
            size_t want_sz = ref_build_config(want, 8, 0x30, sel, 1, 15000000u, 60);
            ref_put32(want, 0x24, 1);
            ref_put32(want, 0x44, 1); ref_put32(want, 0x48, 1); want[0x58] = 1;
            ref_put32(want, 0x5c, 9); ref_put64(want, 0x60, 0x18); want[0x68] = 1;
            ref_put32(want, 0x98, 1); ref_put32(want, 0xd4, 35); ref_put32(want, 0xd8, 0x33);
            want[0x108] = 1; ref_put32(want, 0x10c, sel == 4 ? 0x60000u : 0x40000u);
            want[0x128] = 1; ref_put32(want, 0x12c, 0x19); ref_put64(want, 0x188, 0x18);
            want[0x190] = 1; ref_put32(want, 0x194, 1);
            memset(want + 0x228, 0xff, 0x80);
            ref_put64(want, 0x2c0, 0x10); ref_put32(want, 0x2c8, 1); ref_put32(want, 0x2cc, 0x6e);
            assert(got_sz == want_sz);
            assert(memcmp(got, want, CAP_RECORD_CAPACITY) == 0);
        }
    }

    // 1d. Validate Minimal HEVC profiles (4.03, 9.60, 10.20, 11.40/12.40, 13.60) and 8-bit HEVC QP cap (24/28).
    static const struct { uint32_t fw; int shift; uint16_t desc; int read2; } hevc_min[] = {
        {0x04030000u, -0xb0, 0x58, 0},
        {0x09600000u, -0x20, 0x88, 1},
        {0x10200000u, -0x18, 0x88, 1},
        {0x12400000u,  0x00, 0x88, 1},
        {0x13600000u,  0x08, 0x88, 1},
    };
    for (unsigned i = 0; i < sizeof hevc_min / sizeof *hevc_min; i++) {
        const cap_layout_profile *p = find_fw(profiles, count, hevc_min[i].fw, 1);
        assert(p != NULL);
        assert((p->flags & (CAP_LAYOUT_HEVC | CAP_LAYOUT_VERIFIED)) == CAP_LAYOUT_HEVC);
        assert(((p->flags & CAP_LAYOUT_READ2) != 0) == hevc_min[i].read2);
        assert(p->read_desc_size == hevc_min[i].desc && !p->mem_req_size);
        uint8_t got[CAP_RECORD_CAPACITY], want[CAP_RECORD_CAPACITY];
        size_t got_sz = cap_layout_build_record(got, sizeof got, p, 0x30, 4, 1, 25000000u, 60);
        size_t want_sz = ref_build_config(want, hevc_min[i].shift, 0x30, 4, 1, 25000000u, 60);
        ref_put32(want, 0x24, 1);
        if (hevc_min[i].shift < 0 && hevc_min[i].shift != -0xb0) {
            size_t qp_at = hevc_min[i].shift == -0x20 ? 0xac : 0xc4;
            ref_put32(want, qp_at, 24); ref_put32(want, qp_at + 4, 28); // HEVC 8-bit SDR caps at QP 24/28
        }
        assert(got_sz == want_sz && memcmp(got, want, CAP_RECORD_CAPACITY) == 0);
    }

    // 2. Binary pack / unpack round-trip + CRC32 corruption & truncation rejection.
    uint8_t wire[CAP_LAYOUT_FILE_MAX_BYTES];
    size_t wire_len = 0;
    assert(cap_layout_pack_file(wire, sizeof wire, profiles, count, &wire_len) == 0);
    cap_layout_profile unpacked[CAP_LAYOUTS_MAX_PROFILES];
    uint32_t ucount = 0;
    assert(cap_layout_unpack_file(wire, wire_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
    assert(ucount == count);
    assert(memcmp(unpacked, profiles, count * sizeof(cap_layout_profile)) == 0);

    // Corrupt a payload byte -> CRC mismatch must fail.
    wire[CAP_LAYOUT_HEADER_WIRE_BYTES + 10] ^= 0x01;
    assert(cap_layout_unpack_file(wire, wire_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) != 0);
    wire[CAP_LAYOUT_HEADER_WIRE_BYTES + 10] ^= 0x01;
    // Nothing but the root entry may touch the record's own size (bytes 0-7).
    cap_layout_profile root = profiles[0];
    assert(!cap_layout_validate(&root) && root.u8_count < CAP_LAYOUT_MAX_U8);
    root.u8_writes[root.u8_count++] = (cap_layout_u8){7, 0};
    assert(cap_layout_validate(&root));
    root = profiles[0]; root.selector_off = 4;
    assert(cap_layout_validate(&root));
    root = profiles[0]; root.u64_writes[1].off = 4;
    assert(cap_layout_validate(&root));
    // Truncated -> must fail.
    assert(cap_layout_unpack_file(wire, wire_len - 1, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) != 0);

    // 3. Reject malformed JSON inputs: wrong schema, count mismatch, overlapping ranges, OOB offset.
    const char *bad_schema = "{\"schema\":99,\"profiles\":[]}";
    assert(capture_layouts_parse_json(bad_schema, strlen(bad_schema), profiles, CAP_LAYOUTS_MAX_PROFILES, &count) != 0);
    const char *bad_count = "{\"schema\":2,\"count\":99,\"profiles\":[]}";
    assert(capture_layouts_parse_json(bad_count, strlen(bad_count), profiles, CAP_LAYOUTS_MAX_PROFILES, &count) != 0);
    const char *oob =
        "{\"schema\":2,\"profiles\":[{\"id\":\"oob\",\"fw_min\":\"0x04030000\",\"fw_max\":\"0x0403ffff\","
        "\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\",\"u64\":[[\"0x00\",\"0x230\"],[\"0x22c\",\"0x10\"]],"
        "\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}}]}";
    assert(capture_layouts_parse_json(oob, strlen(oob), profiles, CAP_LAYOUTS_MAX_PROFILES, &count) != 0);
    const char *bad_mem =
        "{\"schema\":2,\"profiles\":[{\"id\":\"badmem\",\"codec\":\"hevc\",\"fw_min\":\"0x12000000\",\"fw_max\":\"0x1200ffff\","
        "\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\",\"mem_reserve\":{\"req_size\":\"0x60\",\"hdr2_size\":\"0x48\",\"hdr5_off\":\"0xf8\"},"
        "\"u64\":[[\"0x00\",\"0x230\"]],\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}}]}";
    assert(capture_layouts_parse_json(bad_mem, strlen(bad_mem), profiles, CAP_LAYOUTS_MAX_PROFILES, &count) != 0);
    // Numbers are plain decimal or one 0x prefix and hex digits, nothing strtoull adds to that.
    static const char *const numbers[] = {"0x10", "16", "0x-1", "0x+10", "0x 10", "0x0x10", "0x", "10h", "-1", ""};
    for (unsigned i = 0; i < sizeof numbers / sizeof *numbers; i++) {
        char one[1024];
        snprintf(one, sizeof one,
            "{\"schema\":2,\"profiles\":[{\"id\":\"n\",\"fw_min\":\"0x04030000\",\"fw_max\":\"0x0403ffff\","
            "\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\",\"u64\":[[\"0x00\",\"0x230\"],[\"0x220\",\"%s\"]],"
            "\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
            "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}}]}",
            numbers[i]);
        int rc = capture_layouts_parse_json(one, strlen(one), profiles, CAP_LAYOUTS_MAX_PROFILES, &count);
        assert((rc == 0) == (i < 2));
        if (!rc) assert(profiles[0].u64_writes[1].val == 16);
    }
    const char *overlap =
        "{\"schema\":2,\"profiles\":["
        "{\"id\":\"a\",\"fw_min\":\"0x04000000\",\"fw_max\":\"0x04050000\",\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\","
        "\"u64\":[[\"0x00\",\"0x230\"]],\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}},"
        "{\"id\":\"b\",\"fw_min\":\"0x04030000\",\"fw_max\":\"0x04060000\",\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\","
        "\"u64\":[[\"0x00\",\"0x230\"]],\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}}]}";
    assert(capture_layouts_parse_json(overlap, strlen(overlap), profiles, CAP_LAYOUTS_MAX_PROFILES, &count) != 0);

    // 4. Sync fetch + atomic write to temp dir + cooldown behavior.
    char dir[] = "/tmp/cap-layouts-test-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char bin_path[256];
    snprintf(bin_path, sizeof bin_path, "%s/capture-layouts.bin", dir);
    mock_body = json;
    mock_len = json_len;
    mock_calls = 0;
    mock_fail = 0;
    capture_layouts_set_test_hooks(bin_path, "https://raw.githubusercontent.com/abhi245y/dcord/main/capture/layouts.json", mock_fetch);
    skip_download = 1;
    capture_layouts_init(bin_path);
    capture_layouts_refresh_async();
    assert(mock_calls == 0);
    skip_download = 0;
    assert(capture_layouts_sync_now() == 0);
    assert(mock_calls == 1);
    assert(capture_layouts_has_hevc(0x04030000u) == 1);
    assert(capture_layouts_has_hevc(0x09600000u) == 1);
    assert(capture_layouts_has_hevc(0x10200000u) == 1);
    assert(capture_layouts_has_hevc(0x12400000u) == 1);
    assert(capture_layouts_has_hevc(0x13000040u) == 1);
    assert(capture_layouts_has_hevc(0x13600000u) == 1);
    assert(capture_layouts_has_hevc(0x14000039u) == 1);
    assert(capture_layouts_has_hevc(0x14100000u) == 1);
    assert(capture_layouts_has_hevc(0x15000000u) == 0);
    assert(capture_layouts_has_hevc(0x08600000u) == 0);

    size_t bin_len = 0;
    char *bin_data = read_entire_file(bin_path, &bin_len);
    assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
    assert(ucount >= 4);
    free(bin_data);

    // Cooldown: immediate async refresh after success should be a no-op.
    capture_layouts_refresh_async();
    assert(mock_calls == 1);

    // Failed fetch leaves existing valid bin file intact.
    mock_fail = 1;
    assert(capture_layouts_sync_now() != 0);
    struct stat st;
    assert(stat(bin_path, &st) == 0 && st.st_size == (off_t)bin_len);

    // 5. The app's own layouts: there with no download, and only where a downloaded one says nothing.
    skip_download = 1;
    assert(unlink(bin_path) == 0);
    capture_layouts_set_test_hooks(bin_path, NULL, mock_fetch);
    capture_layouts_init(bin_path);
    assert(access(bin_path, F_OK) != 0 && !capture_layouts_has_hevc(0x14420001u)); // no file in the app
    shipped = "capture/layouts.json";
    capture_layouts_init(bin_path);
    assert(capture_layouts_has_hevc(0x14420001u) && capture_layouts_has_hevc(0x04030000u));
    bin_data = read_entire_file(bin_path, &bin_len);
    assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
    // Not the four that the helper measured itself, on any console: it may be updated to one of them.
    assert(ucount == count_all - 4 && !find_fw(unpacked, ucount, 0x13000040u, 0) && !find_fw(unpacked, ucount, 0x13000040u, 1));
    free(bin_data);
    // A download that knows one new firmware and one old one: both kept, the app fills in what this console lacks.
    static const char newer[] =
        "{\"schema\":2,\"profiles\":["
        "{\"id\":\"new-15\",\"fw_min\":\"0x15000000\",\"fw_max\":\"0x15ffffff\",\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\","
        "\"u64\":[[\"0x00\",\"0x230\"]],\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}},"
        "{\"id\":\"new-14\",\"fw_min\":\"0x14000000\",\"fw_max\":\"0x14ffffff\",\"config_size\":\"0x230\",\"read_desc_size\":\"0x58\","
        "\"u64\":[[\"0x00\",\"0x230\"]],\"fields\":{\"selector\":\"0x18\",\"fps_flag\":\"0x1c\",\"fps_x10\":\"0x84\",\"output_mode\":\"0x218\","
        "\"rate_mode\":\"bitrate\",\"bitrate_target\":\"0xa0\",\"bitrate_max\":\"0xa4\",\"bitrate_frame\":\"0xa8\"}}]}";
    mock_body = newer; mock_len = strlen(newer); mock_fail = 0;
    assert(capture_layouts_sync_now() == 0);
    for (int restart = 0; restart < 2; restart++) { // the next start changes nothing
        bin_data = read_entire_file(bin_path, &bin_len);
        assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
        free(bin_data);
        assert(ucount == 3); // and H.265 for this console, from the app
        assert(!strcmp(find_fw(unpacked, ucount, 0x15000000u, 0)->id, "new-15"));
        assert(!strcmp(find_fw(unpacked, ucount, 0x14420001u, 0)->id, "new-14"));
        assert(find_fw(unpacked, ucount, 0x14420001u, 1) && !find_fw(unpacked, ucount, 0x14400000u, 1));
        capture_layouts_init(bin_path);
    }
    // An app updated after that download: its layouts win again, the firmware only the download knew stays.
    assert(utimes(bin_path, (struct timeval[2]){{1, 0}, {1, 0}}) == 0);
    capture_layouts_init(bin_path);
    bin_data = read_entire_file(bin_path, &bin_len);
    assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
    free(bin_data);
    assert(ucount == count_all - 4 && !strcmp(find_fw(unpacked, ucount, 0x14420001u, 0)->id, "fw-1400-14ff"));
    // A console the app does not know yet keeps the downloaded layout through an app update.
    console_fw = 0x15000000u;
    assert(capture_layouts_sync_now() == 0 && utimes(bin_path, (struct timeval[2]){{1, 0}, {1, 0}}) == 0);
    capture_layouts_init(bin_path);
    bin_data = read_entire_file(bin_path, &bin_len);
    assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
    free(bin_data);
    assert(ucount == count_all - 3 && !strcmp(find_fw(unpacked, ucount, 0x15000000u, 0)->id, "new-15"));
    // A damaged file never wins, however new it is.
    FILE *bad = fopen(bin_path, "r+b");
    assert(bad && fputs("damaged", bad) >= 0 && fclose(bad) == 0);
    assert(utimes(bin_path, (struct timeval[2]){{4000000000, 0}, {4000000000, 0}}) == 0);
    // Where the helper's own record is measured, the app's file stays out of the way.
    static const struct { uint32_t fw; int avc, hevc; } own[] = {
        {0x13000040u, 0, 0}, {0x10200000u, 0, 1}, {0x04030000u, 0, 1}, {0x13600000u, 1, 1}, {0x14420001u, 1, 1}};
    for (unsigned i = 0; i < sizeof own / sizeof *own; i++) {
        console_fw = own[i].fw;
        capture_layouts_init(bin_path);
        bin_data = read_entire_file(bin_path, &bin_len);
        assert(cap_layout_unpack_file((const uint8_t *)bin_data, bin_len, unpacked, CAP_LAYOUTS_MAX_PROFILES, &ucount) == 0);
        free(bin_data);
        assert(!!find_fw(unpacked, ucount, console_fw, 0) == own[i].avc);
        assert(!!find_fw(unpacked, ucount, console_fw, 1) == own[i].hevc);
        assert(unlink(bin_path) == 0);
    }
    capture_layouts_init(bin_path);

    unlink(bin_path);
    assert(rmdir(dir) == 0);
    free(json);
    printf("PASS: capture layouts (layouts.json validation, byte-for-byte record match, CRC/bounds, atomic fetch)\n");
    return 0;
}
