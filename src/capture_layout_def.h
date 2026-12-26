// SPDX-License-Identifier: MIT
// Shared declarative capture layout contract between the core (src/capture_layouts.c, AGPL)
// and the capture helper (capture/src/helper.c, GPL-3.0-only). Header-only, dependency-free,
// and explicitly little-endian serialized so layout files never depend on struct padding.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define CAP_LAYOUTS_BIN_FILE "/data/dcord/capture-layouts.bin"
#define CAP_LAYOUTS_MAGIC 0x59414C43u // "CLAY" little-endian
#define CAP_LAYOUTS_VERSION 2u
#define CAP_LAYOUTS_MAX_PROFILES 64u

#define CAP_RECORD_CAPACITY 0x300u
#define CAP_READ_DESC_MAX 0x100u
#define CAP_HEADERS_MAX 0x300u
#define CAP_MEM_REQ_MAX 0x100u

#define CAP_LAYOUT_ID_LEN 24u
#define CAP_LAYOUT_MAX_U64 24u
#define CAP_LAYOUT_MAX_U32 24u
#define CAP_LAYOUT_MAX_U8 12u

#define CAP_LAYOUT_VERIFIED (1u << 0)
#define CAP_LAYOUT_QP_MODE (1u << 1)
#define CAP_LAYOUT_HEVC (1u << 2)
#define CAP_LAYOUT_READ2 (1u << 3)
#define CAP_LAYOUT_VALID_FLAGS (CAP_LAYOUT_VERIFIED | CAP_LAYOUT_QP_MODE | CAP_LAYOUT_HEVC | CAP_LAYOUT_READ2)

#define CAP_LAYOUT_HEADER_WIRE_BYTES 16u
#define CAP_LAYOUT_PROFILE_WIRE_BYTES 498u
#define CAP_LAYOUT_FILE_MAX_BYTES (CAP_LAYOUT_HEADER_WIRE_BYTES + CAP_LAYOUTS_MAX_PROFILES * CAP_LAYOUT_PROFILE_WIRE_BYTES)

typedef struct {
    uint16_t off;
    uint64_t val;
} cap_layout_u64;

typedef struct {
    uint16_t off;
    uint32_t val;
} cap_layout_u32;

typedef struct {
    uint16_t off;
    uint8_t val;
} cap_layout_u8;

typedef struct {
    char id[CAP_LAYOUT_ID_LEN];
    uint32_t fw_min;
    uint32_t fw_max;
    uint32_t flags;
    uint16_t config_size;
    uint16_t read_desc_size;
    uint16_t headers_size;
    uint16_t headers_offsets[3];
    uint16_t selector_off;
    uint16_t fps_flag_off;
    uint16_t fps_x10_off;
    uint16_t output_mode_off;
    uint16_t rate_off[3];      // bitrate: [target, max, frame]; QP: [qp_min, qp_max, 0]
    uint16_t mem_req_size;     // 0 = no reserve_memory; else request buffer size (e.g. 0x90 on FW13, 0x80 on FW4.03)
    uint16_t mem_hdr2_size;    // Header 2 bytes copied from record+0x30 into request+0x30
    uint16_t mem_hdr5_off;     // Header 5 offset in record (0x50 bytes: size, flag=1, mem_a, mem_b)
    uint16_t fill_ff_off;      // optional 0xff fill start offset (e.g. 0x220 on FW13 HEVC)
    uint16_t fill_ff_len;      // 0 = none; else length of 0xff fill applied before explicit writes
    uint16_t bitrate_cap_off;  // 0 = none; else u32 set to (selector == 4 ? 0x60000 : 0x40000)
    uint8_t u64_count;
    uint8_t u32_count;
    uint8_t u8_count;
    cap_layout_u64 u64_writes[CAP_LAYOUT_MAX_U64];
    cap_layout_u32 u32_writes[CAP_LAYOUT_MAX_U32];
    cap_layout_u8 u8_writes[CAP_LAYOUT_MAX_U8];
} cap_layout_profile;

// Built-in candidates tried by the helper. The cached winner only reorders them.
// Bump the relevant revision for changes inside helper.c's private record builders.
#define CAP_AVC_REVISION 1
#define CAP_HEVC_REVISION 1
#define CAP_SHIFT_FW_0403 (-0xb0)
#define CAP_AVC_SHIFTS {0, 8, -0x18, -0x20, 0x10, -8, -0x10, 0x18, 0x20, -0x28, -0x30, -0x38, -0x40, CAP_SHIFT_FW_0403}

static inline int cap_layout_shift(uint32_t fw)
{
    if (fw >= 0x04000000u && fw < 0x05000000u) return CAP_SHIFT_FW_0403;
    if (fw < 0x10000000u) return -0x20;
    if (fw < 0x11000000u) return -0x18;
    return fw >= 0x13400000u ? 8 : 0;
}

static inline int cap_layout_measured(uint32_t fw)
{
    fw &= 0xffff0000u;
    return fw == 0x13000000u || fw == 0x10200000u || fw == 0x04030000u;
}

static inline const cap_layout_profile *cap_layout_find(const cap_layout_profile *profiles,
                                                       uint32_t count, uint32_t fw, int h265)
{
    if (!fw) return NULL;
    uint32_t want = h265 ? CAP_LAYOUT_HEVC : 0u;
    for (uint32_t i = 0; i < count; i++)
        if ((profiles[i].flags & CAP_LAYOUT_HEVC) == want &&
            fw >= profiles[i].fw_min && fw <= profiles[i].fw_max)
            return &profiles[i];
    return NULL;
}

static inline void cap_le_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void cap_le_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline void cap_le_put64(uint8_t *p, uint64_t v)
{
    cap_le_put32(p, (uint32_t)v);
    cap_le_put32(p + 4, (uint32_t)(v >> 32));
}
static inline uint16_t cap_le_get16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t cap_le_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t cap_le_get64(const uint8_t *p)
{
    return (uint64_t)cap_le_get32(p) | ((uint64_t)cap_le_get32(p + 4) << 32);
}

static inline uint32_t cap_layout_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static inline int cap_layout_validate(const cap_layout_profile *p)
{
    if (!p) return -1;
    // id must be non-empty and NUL-terminated within CAP_LAYOUT_ID_LEN.
    size_t id_len = 0;
    while (id_len < CAP_LAYOUT_ID_LEN && p->id[id_len]) id_len++;
    if (id_len == 0 || id_len >= CAP_LAYOUT_ID_LEN) return -1;
    if (p->fw_min == 0 || p->fw_min > p->fw_max) return -1;
    if (p->flags & ~CAP_LAYOUT_VALID_FLAGS) return -1;
    if (!(p->flags & CAP_LAYOUT_HEVC) && ((p->flags & CAP_LAYOUT_READ2) || p->mem_req_size != 0)) return -1;
    if (p->config_size < 0x30u || p->config_size > CAP_RECORD_CAPACITY) return -1;
    if (p->read_desc_size < 8u || p->read_desc_size > CAP_READ_DESC_MAX) return -1;
    if (p->headers_size < 0x1a8u || p->headers_size > CAP_HEADERS_MAX) return -1;
    for (unsigned i = 0; i < 3; i++) {
        if ((uint32_t)p->headers_offsets[i] + 8u + 0x80u > (uint32_t)p->headers_size) return -1;
    }
    if (p->selector_off < 8u || (uint32_t)p->selector_off + 4u > p->config_size) return -1;
    if (p->fps_flag_off < 8u || (uint32_t)p->fps_flag_off + 4u > p->config_size) return -1;
    if (p->fps_x10_off < 8u || (uint32_t)p->fps_x10_off + 4u > p->config_size) return -1;
    if (p->output_mode_off < 8u || (uint32_t)p->output_mode_off + 4u > p->config_size) return -1;
    if (p->flags & CAP_LAYOUT_QP_MODE) {
        if (p->rate_off[0] < 8u || (uint32_t)p->rate_off[0] + 4u > p->config_size) return -1;
        if (p->rate_off[1] < 8u || (uint32_t)p->rate_off[1] + 4u > p->config_size) return -1;
        if (p->rate_off[2] != 0) return -1;
    } else {
        for (unsigned i = 0; i < 3; i++)
            if (p->rate_off[i] < 8u || (uint32_t)p->rate_off[i] + 4u > p->config_size) return -1;
    }
    if (p->mem_req_size != 0) {
        if (p->mem_req_size < 0x38u || p->mem_req_size > CAP_MEM_REQ_MAX) return -1;
        if (p->mem_hdr2_size == 0 || 0x30u + (uint32_t)p->mem_hdr2_size > (uint32_t)p->mem_req_size) return -1;
        if (0x30u + (uint32_t)p->mem_hdr2_size > (uint32_t)p->config_size) return -1;
        if (p->mem_hdr5_off < 8u || (uint32_t)p->mem_hdr5_off + 0x50u > (uint32_t)p->config_size) return -1;
    } else if (p->mem_hdr2_size != 0 || p->mem_hdr5_off != 0) {
        return -1;
    }
    if (p->fill_ff_len != 0) {
        if (p->fill_ff_off < 8u || (uint32_t)p->fill_ff_off + (uint32_t)p->fill_ff_len > (uint32_t)p->config_size) return -1;
    } else if (p->fill_ff_off != 0) {
        return -1;
    }
    if (p->bitrate_cap_off != 0 && (p->bitrate_cap_off < 8u || (uint32_t)p->bitrate_cap_off + 4u > (uint32_t)p->config_size)) return -1;
    if (p->u64_count > CAP_LAYOUT_MAX_U64 || p->u32_count > CAP_LAYOUT_MAX_U32 ||
        p->u8_count > CAP_LAYOUT_MAX_U8) return -1;
    int saw_root_size = 0;
    for (unsigned i = 0; i < p->u64_count; i++) {
        if ((uint32_t)p->u64_writes[i].off + 8u > p->config_size) return -1;
        if (p->u64_writes[i].off == 0) {
            if (p->u64_writes[i].val != p->config_size) return -1;
            saw_root_size = 1;
        } else if (p->u64_writes[i].off < 8u) {
            return -1;
        }
    }
    if (!saw_root_size) return -1;
    for (unsigned i = 0; i < p->u32_count; i++)
        if (p->u32_writes[i].off < 8u || (uint32_t)p->u32_writes[i].off + 4u > p->config_size) return -1;
    for (unsigned i = 0; i < p->u8_count; i++)
        if (p->u8_writes[i].off < 8u || (uint32_t)p->u8_writes[i].off + 1u > p->config_size) return -1;
    return 0;
}

static inline void cap_layout_pack_profile(uint8_t out[CAP_LAYOUT_PROFILE_WIRE_BYTES],
                                           const cap_layout_profile *p)
{
    uint8_t *w = out;
    memset(out, 0, CAP_LAYOUT_PROFILE_WIRE_BYTES);
    memcpy(w, p->id, CAP_LAYOUT_ID_LEN); w += CAP_LAYOUT_ID_LEN;
    cap_le_put32(w, p->fw_min); w += 4;
    cap_le_put32(w, p->fw_max); w += 4;
    cap_le_put32(w, p->flags); w += 4;
    cap_le_put16(w, p->config_size); w += 2;
    cap_le_put16(w, p->read_desc_size); w += 2;
    cap_le_put16(w, p->headers_size); w += 2;
    for (unsigned i = 0; i < 3; i++) { cap_le_put16(w, p->headers_offsets[i]); w += 2; }
    cap_le_put16(w, p->selector_off); w += 2;
    cap_le_put16(w, p->fps_flag_off); w += 2;
    cap_le_put16(w, p->fps_x10_off); w += 2;
    cap_le_put16(w, p->output_mode_off); w += 2;
    for (unsigned i = 0; i < 3; i++) { cap_le_put16(w, p->rate_off[i]); w += 2; }
    cap_le_put16(w, p->mem_req_size); w += 2;
    cap_le_put16(w, p->mem_hdr2_size); w += 2;
    cap_le_put16(w, p->mem_hdr5_off); w += 2;
    cap_le_put16(w, p->fill_ff_off); w += 2;
    cap_le_put16(w, p->fill_ff_len); w += 2;
    cap_le_put16(w, p->bitrate_cap_off); w += 2;
    *w++ = p->u64_count;
    *w++ = p->u32_count;
    *w++ = p->u8_count;
    *w++ = 0;
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U64; i++) {
        if (i < p->u64_count) {
            cap_le_put16(w, p->u64_writes[i].off);
            cap_le_put64(w + 2, p->u64_writes[i].val);
        }
        w += 10;
    }
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U32; i++) {
        if (i < p->u32_count) {
            cap_le_put16(w, p->u32_writes[i].off);
            cap_le_put32(w + 2, p->u32_writes[i].val);
        }
        w += 6;
    }
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U8; i++) {
        if (i < p->u8_count) {
            cap_le_put16(w, p->u8_writes[i].off);
            w[2] = p->u8_writes[i].val;
        }
        w += 3;
    }
}

static inline int cap_layout_unpack_profile(const uint8_t in[CAP_LAYOUT_PROFILE_WIRE_BYTES],
                                            cap_layout_profile *p)
{
    const uint8_t *r = in;
    memset(p, 0, sizeof *p);
    memcpy(p->id, r, CAP_LAYOUT_ID_LEN); r += CAP_LAYOUT_ID_LEN;
    p->fw_min = cap_le_get32(r); r += 4;
    p->fw_max = cap_le_get32(r); r += 4;
    p->flags = cap_le_get32(r); r += 4;
    p->config_size = cap_le_get16(r); r += 2;
    p->read_desc_size = cap_le_get16(r); r += 2;
    p->headers_size = cap_le_get16(r); r += 2;
    for (unsigned i = 0; i < 3; i++) { p->headers_offsets[i] = cap_le_get16(r); r += 2; }
    p->selector_off = cap_le_get16(r); r += 2;
    p->fps_flag_off = cap_le_get16(r); r += 2;
    p->fps_x10_off = cap_le_get16(r); r += 2;
    p->output_mode_off = cap_le_get16(r); r += 2;
    for (unsigned i = 0; i < 3; i++) { p->rate_off[i] = cap_le_get16(r); r += 2; }
    p->mem_req_size = cap_le_get16(r); r += 2;
    p->mem_hdr2_size = cap_le_get16(r); r += 2;
    p->mem_hdr5_off = cap_le_get16(r); r += 2;
    p->fill_ff_off = cap_le_get16(r); r += 2;
    p->fill_ff_len = cap_le_get16(r); r += 2;
    p->bitrate_cap_off = cap_le_get16(r); r += 2;
    p->u64_count = *r++;
    p->u32_count = *r++;
    p->u8_count = *r++;
    uint8_t reserved = *r++;
    if (reserved != 0) return -1;
    if (p->u64_count > CAP_LAYOUT_MAX_U64 || p->u32_count > CAP_LAYOUT_MAX_U32 ||
        p->u8_count > CAP_LAYOUT_MAX_U8) return -1;
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U64; i++) {
        if (i < p->u64_count) {
            p->u64_writes[i].off = cap_le_get16(r);
            p->u64_writes[i].val = cap_le_get64(r + 2);
        }
        r += 10;
    }
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U32; i++) {
        if (i < p->u32_count) {
            p->u32_writes[i].off = cap_le_get16(r);
            p->u32_writes[i].val = cap_le_get32(r + 2);
        }
        r += 6;
    }
    for (unsigned i = 0; i < CAP_LAYOUT_MAX_U8; i++) {
        if (i < p->u8_count) {
            p->u8_writes[i].off = cap_le_get16(r);
            p->u8_writes[i].val = r[2];
        }
        r += 3;
    }
    return cap_layout_validate(p);
}

static inline int cap_layout_pack_file(uint8_t *out, size_t cap,
                                       const cap_layout_profile *profiles, uint32_t count,
                                       size_t *out_len)
{
    if (!out || !profiles || !out_len || count == 0 || count > CAP_LAYOUTS_MAX_PROFILES) return -1;
    size_t body = (size_t)count * CAP_LAYOUT_PROFILE_WIRE_BYTES;
    size_t total = CAP_LAYOUT_HEADER_WIRE_BYTES + body;
    if (cap < total) return -1;
    for (uint32_t i = 0; i < count; i++) {
        if (cap_layout_validate(&profiles[i]) != 0) return -1;
        cap_layout_pack_profile(out + CAP_LAYOUT_HEADER_WIRE_BYTES + (size_t)i * CAP_LAYOUT_PROFILE_WIRE_BYTES,
                                &profiles[i]);
    }
    uint32_t crc = cap_layout_crc32(out + CAP_LAYOUT_HEADER_WIRE_BYTES, body);
    cap_le_put32(out + 0, CAP_LAYOUTS_MAGIC);
    cap_le_put32(out + 4, CAP_LAYOUTS_VERSION);
    cap_le_put32(out + 8, count);
    cap_le_put32(out + 12, crc);
    *out_len = total;
    return 0;
}

static inline int cap_layout_unpack_file(const uint8_t *in, size_t len,
                                         cap_layout_profile *profiles, uint32_t max_profiles,
                                         uint32_t *out_count)
{
    if (!in || !profiles || !out_count || len < CAP_LAYOUT_HEADER_WIRE_BYTES) return -1;
    uint32_t magic = cap_le_get32(in + 0);
    uint32_t version = cap_le_get32(in + 4);
    uint32_t count = cap_le_get32(in + 8);
    uint32_t want_crc = cap_le_get32(in + 12);
    if (magic != CAP_LAYOUTS_MAGIC || version != CAP_LAYOUTS_VERSION) return -1;
    if (count == 0 || count > CAP_LAYOUTS_MAX_PROFILES || count > max_profiles) return -1;
    size_t body = (size_t)count * CAP_LAYOUT_PROFILE_WIRE_BYTES;
    if (len != CAP_LAYOUT_HEADER_WIRE_BYTES + body) return -1;
    if (cap_layout_crc32(in + CAP_LAYOUT_HEADER_WIRE_BYTES, body) != want_crc) return -1;
    for (uint32_t i = 0; i < count; i++) {
        if (cap_layout_unpack_profile(in + CAP_LAYOUT_HEADER_WIRE_BYTES + (size_t)i * CAP_LAYOUT_PROFILE_WIRE_BYTES,
                                      &profiles[i]) != 0)
            return -1;
    }
    *out_count = count;
    return 0;
}

static inline size_t cap_layout_build_record(uint8_t *record, size_t cap,
                                             const cap_layout_profile *p,
                                             uint32_t mode, uint32_t selector,
                                             uint32_t fps_flag, uint32_t bitrate, uint32_t fps)
{
    if (!record || !p || cap < CAP_RECORD_CAPACITY || cap_layout_validate(p) != 0 || fps == 0)
        return 0;
    memset(record, 0, CAP_RECORD_CAPACITY);
    if (p->fill_ff_len > 0)
        memset(record + p->fill_ff_off, 0xff, p->fill_ff_len);
    for (unsigned i = 0; i < p->u64_count; i++)
        cap_le_put64(record + p->u64_writes[i].off, p->u64_writes[i].val);
    for (unsigned i = 0; i < p->u32_count; i++)
        cap_le_put32(record + p->u32_writes[i].off, p->u32_writes[i].val);
    for (unsigned i = 0; i < p->u8_count; i++)
        record[p->u8_writes[i].off] = p->u8_writes[i].val;
    cap_le_put32(record + p->selector_off, selector);
    cap_le_put32(record + p->fps_flag_off, fps_flag);
    cap_le_put32(record + p->fps_x10_off, fps * 10u);
    if (p->flags & CAP_LAYOUT_QP_MODE) {
        // HEVC 8-bit SDR stops at QP 24/28 (ProsperoSunshine issue 50: 21/25 drops capture on 10.20).
        const int hevc_sdr = (p->flags & CAP_LAYOUT_HEVC) != 0;
        uint32_t qp = (bitrate >= 20000000u && !hevc_sdr) ? 21u : bitrate >= 12000000u ? 24u : bitrate >= 8000000u ? 27u : 30u;
        cap_le_put32(record + p->rate_off[0], qp);
        cap_le_put32(record + p->rate_off[1], qp + 4u);
    } else {
        cap_le_put32(record + p->rate_off[0], bitrate);
        cap_le_put32(record + p->rate_off[1], bitrate);
        cap_le_put32(record + p->rate_off[2], (uint32_t)((uint64_t)bitrate * 1001u / (fps * 1000u)));
    }
    if (p->bitrate_cap_off > 0)
        cap_le_put32(record + p->bitrate_cap_off, selector == 4u ? 0x60000u : 0x40000u);
    cap_le_put32(record + p->output_mode_off, mode);
    return p->config_size;
}
