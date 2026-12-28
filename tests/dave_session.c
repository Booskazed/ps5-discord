// Host check of the real libdave, with two members in one MLS group: an external sender
// adds B to A's pending group, A commits, B joins by welcome, and an Opus-sized frame is
// encrypted by A and decrypted by B. Built only when libdave is present (see Makefile).
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <dave/dave.h>
#include <opus.h>

#include "dave/external_sender_wrapper.h"
#include "../src/voice_audio.c"

static int reported;

// The engine logs through log_printf; this check keeps quiet.
void log_printf(const char *fmt, ...)
{
    (void)fmt;
}

// The engine reports UMM to voice.c; this packet-only check does not link it.
void voice_set_system_mute(int muted) { (void)muted; }
void voice_console_unmuted(int32_t user) { (void)user; }

// The engine's relay pick reaches into the overlay; not linked here.
unsigned voice_call_id(void) { return 0; }
void notify_call_audio(const char *text) { (void)text; }
int overlay_reload(void) { return -1; }
const char *overlay_state(void) { return "off"; }

static void on_failure(const char *source, const char *reason, void *user)
{
    (void)user;
    reported++;
    printf("  libdave reported (%s): %s\n", source, reason);
}

// One frame through the call engine; the other side must read it. 0: nothing was sent.
static int engine_frame(int fd, DAVEDecryptorHandle dec, DAVESessionHandle to, const char *user)
{
    static uint8_t mark;
    uint8_t frame[40], pkt[VAU_MAX_PKT], plain[VAU_MAX_PKT];
    memset(frame, ++mark, sizeof frame);
    if (dave_dirty)
        refresh_keys();
    if (!send_opus(frame, sizeof frame)) {
        assert(recv(fd, pkt, sizeof pkt, MSG_DONTWAIT) < 0);
        return 0;
    }
    ssize_t n = recv(fd, pkt, sizeof pkt, MSG_DONTWAIT);
    assert(n > 0);
    size_t m = voice_gcm_open(key, pkt, (size_t)n, plain, sizeof plain);
    assert(m > 12);
    DAVEKeyRatchetHandle r = daveSessionGetKeyRatchet(to, user);
    assert(r);
    daveDecryptorTransitionToKeyRatchet(dec, r);
    daveKeyRatchetDestroy(r);
    m = vau_open_packet(dec, key, pkt, (size_t)n, plain, sizeof plain, NULL, NULL);
    assert(m == sizeof frame && !memcmp(plain, frame, m));
    return 1;
}

static void add_member(DAVEExternalSenderHandle ext, uint32_t epoch, DAVESessionHandle who, uint8_t **proposal, size_t *n)
{
    uint8_t *kp = NULL;
    size_t kp_len = 0;
    daveSessionGetMarshalledKeyPackage(who, &kp, &kp_len);
    assert(kp && kp_len);
    daveExternalSenderProposeAdd(ext, epoch, kp, kp_len, proposal, n);
    assert(*proposal && *n);
    daveFree(kp);
}

// A call of two (a and b) as the engine sees it: news about the group, a third member (c), a
// dropped and resumed connection, and a new group.
static void engine_call(DAVEExternalSenderHandle ext, DAVESessionHandle a, DAVESessionHandle b, DAVESessionHandle c,
                        DAVESessionHandle fresh, const char *const user[3])
{
    const char *ids[] = {user[0], user[1], user[2]};
    const uint8_t transport[32] = {7};
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) == 0);
    DAVEDecryptorHandle dec = daveDecryptorCreate(), dec_c = daveDecryptorCreate(); // b's and c's
    assert(dec && dec_c);
    daveDecryptorTransitionToPassthroughMode(dec, false);
    daveDecryptorTransitionToPassthroughMode(dec_c, false);
    vau_attach(sv[0], transport, 77, user[0], 1);
    assert(engine_frame(sv[1], dec, b, user[0]) == 0); // no group yet
    vau_dave_state(a, 1, 1, 1);
    assert(engine_frame(sv[1], dec, b, user[0]) == 1);
    vau_dave_state(a, 1, 1, 1); // op 21 or 22
    assert(engine_frame(sv[1], dec, b, user[0]) == 1);

    uint8_t *proposal = NULL, *both = NULL, *commit = NULL, *welcome = NULL;
    size_t proposal_len = 0, both_len = 0, commit_len = 0, welcome_len = 0;
    add_member(ext, 1, c, &proposal, &proposal_len);
    daveSessionProcessProposals(a, proposal, proposal_len, ids, 3, &both, &both_len);
    assert(both && both_len);
    vau_dave_state(a, 1, 1, 2); // our own commit is out
    assert(engine_frame(sv[1], dec, b, user[0]) == 1);

    uint8_t *unused = NULL;
    size_t unused_len = 0;
    daveSessionProcessProposals(b, proposal, proposal_len, ids, 3, &unused, &unused_len);
    daveExternalSenderSplitCommitWelcome(ext, both, both_len, &commit, &commit_len, &welcome, &welcome_len);
    assert(commit && welcome);
    DAVECommitResultHandle ra = daveSessionProcessCommit(a, commit, commit_len);
    DAVECommitResultHandle rb = daveSessionProcessCommit(b, commit, commit_len);
    DAVEWelcomeResultHandle rc = daveSessionProcessWelcome(c, welcome, welcome_len, ids, 3);
    assert(ra && rb && rc && !daveCommitResultIsFailed(ra) && !daveCommitResultIsFailed(rb));
    vau_dave_state(a, 1, 1, 3); // the third member is in
    assert(engine_frame(sv[1], dec, b, user[0]) == 1);
    vau_dave_state(a, 1, 1, 3);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 1);

    // The connection drops and is resumed.
    vau_dave_state(NULL, 1, 0, 3);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 0);
    vau_detach();
    assert(!daveEncryptorHasKeyRatchet(encryptor));
    vau_attach(sv[0], transport, 77, user[0], 1);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 0);
    vau_dave_state(a, 1, 1, 3);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 1);

    // A new group, not complete yet: nothing goes out.
    vau_dave_state(NULL, 1, 0, 4);
    vau_dave_state(fresh, 1, 1, 5);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 0);

    vau_detach();
    vau_attach(sv[0], transport, 78, user[0], 1); // another ssrc
    vau_dave_state(a, 1, 1, 6);
    assert(engine_frame(sv[1], dec_c, c, user[0]) == 1);
    vau_detach();
    daveFree(proposal); daveFree(both); daveFree(unused); daveFree(commit); daveFree(welcome);
    daveCommitResultDestroy(ra); daveCommitResultDestroy(rb); daveWelcomeResultDestroy(rc);
    daveDecryptorDestroy(dec);
    daveDecryptorDestroy(dec_c);
    daveEncryptorDestroy(encryptor);
    encryptor = NULL;
    close(sv[0]); close(sv[1]);
    printf("dave ok: the call engine, a third member, a resumed connection and a new group\n");
}

int main(void)
{
    const uint64_t group = 1234567890123ull;
    const char *user_a = "1234123412341234", *user_b = "5678567856785678";
    const char *ids[] = {user_a, user_b};
    assert(daveMaxSupportedProtocolVersion() >= 1);

    DAVEExternalSenderHandle ext = daveExternalSenderCreate(group);
    DAVESessionHandle a = daveSessionCreate(NULL, "", on_failure, NULL);
    DAVESessionHandle b = daveSessionCreate(NULL, "", on_failure, NULL);
    assert(ext && a && b);

    uint8_t *ext_bytes = NULL;
    size_t ext_len = 0;
    daveExternalSenderGetMarshalledExternalSender(ext, &ext_bytes, &ext_len);
    assert(ext_bytes && ext_len > 0);
    daveSessionSetExternalSender(a, ext_bytes, ext_len);
    daveSessionSetExternalSender(b, ext_bytes, ext_len);
    daveFree(ext_bytes);
    daveSessionInit(a, 1, group, user_a);
    daveSessionInit(b, 1, group, user_b);

    uint8_t *kp_b = NULL;
    size_t kp_b_len = 0;
    daveSessionGetMarshalledKeyPackage(b, &kp_b, &kp_b_len);
    assert(kp_b && kp_b_len > 0 && kp_b[0] == 0);
    uint8_t *proposal = NULL;
    size_t proposal_len = 0;
    daveExternalSenderProposeAdd(ext, 0, kp_b, kp_b_len, &proposal, &proposal_len);
    assert(proposal && proposal_len > 0);
    daveFree(kp_b);

    uint8_t *commit_welcome = NULL;
    size_t cw_len = 0;
    daveSessionProcessProposals(a, proposal, proposal_len, ids, 2, &commit_welcome, &cw_len);
    assert(commit_welcome && cw_len > 0);
    daveFree(proposal);

    uint8_t *commit = NULL, *welcome = NULL;
    size_t commit_len = 0, welcome_len = 0;
    daveExternalSenderSplitCommitWelcome(ext, commit_welcome, cw_len, &commit, &commit_len, &welcome,
                                         &welcome_len);
    assert(commit && welcome);
    daveFree(commit_welcome);

    DAVECommitResultHandle cr = daveSessionProcessCommit(a, commit, commit_len);
    assert(cr && !daveCommitResultIsFailed(cr));
    DAVEWelcomeResultHandle wr = daveSessionProcessWelcome(b, welcome, welcome_len, ids, 2);
    assert(wr);
    daveFree(commit);
    daveFree(welcome);

    DAVEKeyRatchetHandle ratchet_a = daveSessionGetKeyRatchet(a, user_a);
    DAVEKeyRatchetHandle ratchet_b = daveSessionGetKeyRatchet(b, user_a);
    assert(ratchet_a && ratchet_b);
    DAVEEncryptorHandle enc = daveEncryptorCreate();
    DAVEDecryptorHandle dec = daveDecryptorCreate();
    daveEncryptorAssignSsrcToCodec(enc, 0, DAVE_CODEC_OPUS);
    daveEncryptorSetPassthroughMode(enc, false);
    daveEncryptorSetKeyRatchet(enc, ratchet_a);
    daveDecryptorTransitionToPassthroughMode(dec, false);
    daveDecryptorTransitionToKeyRatchet(dec, ratchet_b);

    uint8_t frame[80], sealed[256], plain[256];
    for (size_t i = 0; i < sizeof frame; i++)
        frame[i] = (uint8_t)(i * 3 + 1);
    size_t n = 0, m = 0;
    assert(daveEncryptorEncrypt(enc, DAVE_MEDIA_TYPE_AUDIO, 0, frame, sizeof frame, sealed, sizeof sealed, &n) ==
           DAVE_ENCRYPTOR_RESULT_CODE_SUCCESS);
    assert(n > sizeof frame && memcmp(sealed, frame, sizeof frame) != 0);
    assert(daveDecryptorDecrypt(dec, DAVE_MEDIA_TYPE_AUDIO, sealed, n, plain, sizeof plain, &m) ==
           DAVE_DECRYPTOR_RESULT_CODE_SUCCESS);
    assert(m == sizeof frame && memcmp(plain, frame, sizeof frame) == 0);

    printf("dave ok: two members, frame %zu -> %zu encrypted -> %zu decrypted, failures reported %d\n",
           sizeof frame, n, m, reported);

    // The media leg as the engine runs it: mic PCM -> Opus -> DAVE -> RTP -> GCM, then GCM open
    // -> DAVE decrypt -> Opus decode. Ten 20 ms frames of a square tone; later frames must match.
    OpusEncoder *oe = vau_encoder_new();
    OpusDecoder *od = vau_decoder_new();
    assert(oe && od);
    uint8_t key[32];
    for (int i = 0; i < 32; i++)
        key[i] = (uint8_t)(i * 11 + 5);
    double in_e = 0, out_e = 0;
    for (int f = 0; f < 10; f++) {
        int16_t pcm[VAU_FRAME], dec_pcm[2 * VAU_FRAME];
        uint8_t opus[VAU_MAX_PKT], pkt[VAU_MAX_PKT], back[VAU_MAX_PKT];
        for (int i = 0; i < VAU_FRAME; i++)
            pcm[i] = (f * VAU_FRAME + i) % 100 < 50 ? 6000 : -6000;
        int k = opus_encode(oe, pcm, VAU_FRAME, opus, sizeof opus);
        assert(k > 0);
        size_t len = vau_build_packet(enc, key, 0, (uint16_t)f, (uint32_t)(f * VAU_FRAME), (uint32_t)(f + 1),
                                      opus, (size_t)k, pkt, sizeof pkt);
        assert(len > 0);
        size_t got = vau_open_packet(dec, key, pkt, len, back, sizeof back, NULL, NULL);
        assert(got == (size_t)k && memcmp(back, opus, got) == 0);
        assert(opus_decode(od, back, (opus_int32)got, dec_pcm, VAU_FRAME, 0) == VAU_FRAME);
        if (f >= 5)
            for (int i = 0; i < VAU_FRAME; i++) {
                in_e += (double)pcm[i] * pcm[i];
                out_e += (double)dec_pcm[2 * i] * dec_pcm[2 * i];
            }
    }
    double ratio = out_e / in_e;
    assert(ratio > 0.5 && ratio < 2.0);
    printf("media ok: 10 frames through Opus, DAVE, RTP and GCM, energy ratio %.2f\n", ratio);
    opus_encoder_destroy(oe);
    opus_decoder_destroy(od);

    const char *const users[] = {user_a, user_b, "9999888877776666"};
    DAVESessionHandle c = daveSessionCreate(NULL, "", on_failure, NULL), fresh = daveSessionCreate(NULL, "", on_failure, NULL);
    assert(c && fresh);
    daveExternalSenderGetMarshalledExternalSender(ext, &ext_bytes, &ext_len);
    daveSessionSetExternalSender(c, ext_bytes, ext_len);
    daveFree(ext_bytes);
    daveSessionInit(c, 1, group, users[2]);
    daveSessionInit(fresh, 1, group, user_a);
    engine_call(ext, a, b, c, fresh, users);
    daveSessionDestroy(c);
    daveSessionDestroy(fresh);
    daveCommitResultDestroy(cr);
    daveWelcomeResultDestroy(wr);
    daveKeyRatchetDestroy(ratchet_a);
    daveKeyRatchetDestroy(ratchet_b);
    daveDecryptorDestroy(dec);
    daveEncryptorDestroy(enc);
    daveSessionDestroy(a);
    daveSessionDestroy(b);
    daveExternalSenderDestroy(ext);
    return 0;
}
