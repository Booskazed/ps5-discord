// SPDX-License-Identifier: Apache-2.0
// LocalVQE v1.4: the adaptive filter, then the mask network. 256 samples of 16 kHz in and out; the answer is 256 samples late.
#include "daf_frontend.h"
#include "native_engine.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#ifndef AEC_MIX
#define AEC_MIX 0.6f // share of the sound before the mask that stays in while the voice is there; saves its quiet parts
#endif
#ifndef AEC_OPEN
#define AEC_OPEN 100.f // the voice counts as there when the mask lets more than 1/100 of the energy through
#endif
// 0: a number that is none (NaN, infinite). By its bits, as -ffast-math knows neither.
static bool numbers(const float *x, size_t n)
{
    uint32_t top = 0;
    for (size_t i = 0; i < n; i++) { uint32_t v; memcpy(&v, x + i, 4); v &= 0x7f800000; top = v > top ? v : top; }
    return top != 0x7f800000;
}
struct aec { daf_frontend fe; native_engine ne; float mw[512], rw[512], ola[512], mix; };
static bool load(const char *path, localvqe_model &m)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    // Sizes are trusted from here on, so only the one file this was made for: its length and FNV-1a sum.
    uint64_t sum = 0xcbf29ce484222325, size = 0; unsigned char block[4096];
    for (size_t got; (got = fread(block, 1, sizeof block, f)) > 0; size += got) for (size_t i = 0; i < got; i++) sum = (sum ^ block[i]) * 0x100000001b3;
    if (size != 2913770 || sum != 0xf860e6d2eff91c35) { fclose(f); return false; }
    rewind(f);
    auto num = [&](void *p, size_t n) { return fread(p, 4, n, f) == n; };
    auto &h = m.hparams; char magic[4]; int n = 0;
    bool ok = num(magic, 1) && !memcmp(magic, "LVQ1", 4) && num(&h.n_freq_bins, 5) && num(&h.power_law_c, 1);
    for (auto *c : {&h.mic_channels, &h.far_channels})
        if ((ok = ok && num(&n, 1) && n > 0 && n < 16)) { c->resize(n); ok = num(c->data(), n); }
    ok = ok && num(&n, 1) && n > 0 && n < 1000;
    for (int i = 0; ok && i < n; i++) {
        int l[2]; char name[128];
        ok = num(l, 2) && l[0] > 0 && l[0] < 128 && l[1] > 0 && l[1] < 1 << 20 && fread(name, 1, l[0], f) == (size_t)l[0];
        if (ok) { auto &d = m.tensors[std::string(name, l[0])].data; d.resize(l[1]); ok = num(d.data(), l[1]); }
    }
    fclose(f);
    return ok;
}
extern "C" int aec_step(aec *a, const float *mic, const float *ref, float *out);
extern "C" void aec_reset(aec *a) { daf_reset(a->fe); ne_reset(a->ne); memset(a->mw, 0, sizeof a->mw); memset(a->rw, 0, sizeof a->rw); memset(a->ola, 0, sizeof a->ola); a->mix = 0; }
extern "C" aec *aec_open(const char *path)
{
    // Vectors cannot say that there is no memory, they end the program. So ask first, for more
    // than twice what all of them take: the rest of the program goes on taking some meanwhile.
    void *volatile room = malloc(24 << 20); // volatile: a compiler takes malloc and free away together
    if (!room) return nullptr;
    free(room);
    localvqe_model m; aec *a = new (std::nothrow) aec;
    if (!a || !load(path, m) || !daf_init_npy(a->fe, m) || !ne_init(a->ne, m)) { delete a; return nullptr; }
    // Its scratch vectors come with the first steps: now, while the memory is surely there.
    aec_reset(a);
    float mic[256], out[256]; unsigned r = 1;
    for (int k = 0; k < 40; k++) { for (float &x : mic) r = r * 1103515245 + 12345, x = ((r >> 16) % 2000) / 8000.f - .125f; aec_step(a, mic, mic, out); }
    aec_reset(a); return a;
}
extern "C" int aec_step(aec *a, const float *mic, const float *ref, float *out)
{
    float o[512];
    memmove(a->mw, a->mw + 256, 1024); memmove(a->rw, a->rw + 256, 1024);
    daf_process(a->fe, mic, ref, 256, a->mw + 256, a->rw + 256);
    ne_process_frame(a->ne, a->mw, a->rw, o);
    for (int i = 0; i < 512; i++) a->ola[i] += o[i];
    // The mask lets almost nothing through while only echo is heard: then the share goes to 0. Up at once, down in about 100 ms.
    float before = 1e-9f, after = 0;
    for (int i = 0; i < 256; i++) before += a->mw[i] * a->mw[i], after += a->ola[i] * a->ola[i];
    const float want = AEC_MIX * fminf(1, AEC_OPEN * after / before), from = a->mix;
    a->mix = want > from ? want : from + 0.15f * (want - from);
    for (int i = 0; i < 256; i++) out[i] = a->ola[i] + (from + (a->mix - from) * (i + 1) / 256) * (a->mw[i] - a->ola[i]);
    memmove(a->ola, a->ola + 256, 1024); memset(a->ola + 256, 0, 1024);
    bool ok = numbers(out, 256) && numbers(a->ola, 512);
    for (const auto *v : {&a->fe.Hr, &a->fe.Hi, &a->fe.P, &a->fe.hg, &a->fe.hb, &a->fe.hp, &a->ne.s4d_hr, &a->ne.s4d_hi}) // what stays
        ok = ok && numbers(v->data(), v->size());
    return ok;
}
extern "C" int aec_shift(aec *a) { return a->fe.cur_shift; }
extern "C" void aec_close(aec *a) { delete a; }
