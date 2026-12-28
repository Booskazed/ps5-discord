// SPDX-License-Identifier: AGPL-3.0-or-later
// One incoming video: RTP packets in any order, repaired by RTX, out as whole access units.
// No sockets, threads or clock: the caller passes the time. DAVE decryption comes after this,
// because it covers whole frames.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define VRX_SLOTS 2048u  // packets, a power of two: about 2 s at 9 Mbit/s
#define VRX_PAYLOAD 1460
#define VRX_REORDER_MS 10 // a gap younger than this may only be reordering; grows to what the line shows
#define VRX_REORDER_MAX_MS 60
#define VRX_EARLY 256     // before the first frame, packets this far back are still welcome
#define VRX_WAIT_MS 400   // give a lost packet up after this, and ask for a keyframe
#define VRX_NACK_TRIES 8
#define VRX_QUICK_TRIES 3 // the first requests follow each other quickly: one may get lost too, and waiting for its answer
#define VRX_QUICK_MS 30   // costs a whole way there and back. A sender leaves out a repeat it has just answered.
#define VRX_EXT_TURN 4    // Discord's fixed number for the header note urn:3gpp:video-orientation
#define VRX_NOTES 8       // header notes of one packet that are remembered for the log

typedef enum { VRX_H264, VRX_H265, VRX_VP8, VRX_AV1 } vrx_codec;

typedef struct {
    int64_t seq;       // extended; valid when used
    int64_t missed_ms; // first noticed missing
    int64_t first_asked_ms, asked_ms;
    uint32_t ts;
    uint16_t len;
    uint8_t have, marker, tries, used;
    uint8_t turn;              // as this packet says, 0..3; 0xff: it says nothing
    uint16_t notes[VRX_NOTES]; // its header notes, number << 8 | length; 0 ends them
    uint8_t payload[VRX_PAYLOAD];
} vrx_slot;

typedef struct {
    unsigned packets, twice, asked, repaired, repaired_late, given_up;
    unsigned frames, keyframes, bad_frames;
} vrx_counts;

typedef struct {
    vrx_codec codec;
    int started, want_key;
    int64_t next, newest;    // the oldest packet still needed, the newest seen
    int rtt_ms, reorder_ms;
    int plain_repair; // the sender repeats packets as they were (no RTX): set after video_rx_init
    vrx_counts n;
    int last_packets; // of the frame video_rx_get gave last, for the log
    int turn;         // of that frame: quarters it is to be turned clockwise to stand upright
    uint16_t notes[VRX_NOTES]; // of that frame's last packet, for the log
    struct { // the newest repair, for the log
        uint16_t seq;
        uint8_t tries;
        int first_ms, last_ms, came_ms; // after it was missed: the first and the last request, and the packet
    } repair;
    vrx_slot slot[VRX_SLOTS];
} video_rx;

void video_rx_init(video_rx *r, vrx_codec codec);
// A plain (transport-opened) RTP packet of the video SSRC, or with rtx=1 of its RTX SSRC. 0 when malformed.
int video_rx_put(video_rx *r, const uint8_t *rtp, size_t n, int rtx, int64_t now_ms);
// The header note of that number in a plain RTP packet, and its length. NULL without one.
const uint8_t *video_rx_note(const uint8_t *rtp, size_t n, unsigned number, size_t *len);
// The next whole frame, as the decoder and DAVE want it (Annex B with 4-byte start codes for H.264 and
// H.265). Returns its length, 0 when none is ready. Call until 0.
size_t video_rx_get(video_rx *r, uint8_t *out, size_t cap, uint32_t *ts, int *key, int64_t now_ms);
// Sequence numbers to ask again now.
size_t video_rx_nacks(video_rx *r, uint16_t *out, size_t cap, int64_t now_ms);
// The decoder or DAVE refused a frame: nothing until the next keyframe.
void video_rx_broken(video_rx *r);
// Plain compound RTCP: an empty receiver report, NACKs for seqs (sorted) and a PLI. Returns its length.
size_t video_rx_rtcp(uint8_t *out, size_t cap, uint32_t self, uint32_t media, const uint16_t *seqs, size_t n, int pli);

// What a watcher does with one picture around video_rx: a sender that begins anew, reports, and when to ask for what.
#define VIN_STALL_MS 3000 // no frame for so long: ask for a whole one
#define VIN_REPORT_MS 1000
#define VIN_KEY_ASK_MS 500 // the first wait between two keyframe requests; doubles up to VIN_KEY_ASK_MAX_MS
#define VIN_KEY_ASK_MAX_MS 5000
#define VIN_ASK_MAX 1300 // bytes video_in_ask may need
typedef struct {
    video_rx rx;
    uint32_t ssrc; // the sender's number now, 0 before the first packet
    int64_t first_seq, last_expected, last_got; // for the receiver reports
    int64_t seen_ms, next_pli, next_report;
    int pli_wait;
    unsigned plis;
} video_in;
void video_in_init(video_in *v, vrx_codec codec, int64_t now_ms);
// An opened packet of the picture `ssrc`, or with rtx=1 of its repair stream. 1 when it closed a gap by a repeat.
int video_in_put(video_in *v, uint32_t ssrc, const uint8_t *rtp, size_t n, int rtx, int64_t now_ms);
// A frame was good (decrypted, handed on).
void video_in_good(video_in *v, int64_t now_ms);
// Plain RTCP that is due now: a report, missing packets, a keyframe request. 0 when nothing is.
size_t video_in_ask(video_in *v, uint32_t self, uint8_t *out, size_t cap, int64_t now_ms);
