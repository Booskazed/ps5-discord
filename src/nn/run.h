// SPDX-License-Identifier: Apache-2.0
// One DPDFNet size: include after the net file. 480 samples in, 480 out, 20 ms of window delay.
#define H 480
#define N 960
typedef struct { float r, i; } cx;
static cx tw[N];
static float win[N], *state, *state0, x_[N], ola[N], *W;
static void fft(cx *o, const cx *x, int n, int st)
{
    if (n == 1) { *o = *x; return; }
    const int p = n % 4 == 0 ? 4 : n % 3 == 0 ? 3 : 5, m = n / p;
    for (int k = 0; k < p; k++) fft(o + k * m, x + k * st, m, st * p);
    for (int j = 0; j < m; j++) {
        cx t[5];
        for (int k = 0; k < p; k++) { const cx w = tw[(j * k * st) % N], a = o[k * m + j]; t[k] = (cx){a.r * w.r - a.i * w.i, a.r * w.i + a.i * w.r}; }
        for (int q = 0; q < p; q++) {
            cx s = t[0];
            for (int k = 1; k < p; k++) { const cx w = tw[(q * k * (N / p)) % N]; s.r += t[k].r * w.r - t[k].i * w.i; s.i += t[k].r * w.i + t[k].i * w.r; }
            o[q * m + j] = s;
        }
    }
}
static int load(const char *path, float *to, size_t n)
{
    FILE *f = fopen(path, "rb");
    const int ok = f && fread(to, 4, n, f) == n;
    if (f) fclose(f);
    return ok;
}
int NAME(open)(const char *weights, const char *start)
{
    // One block for everything, only now: nobody pays for it who never uses it.
    const size_t most = sizeof *M / 4 + SCRATCH + SCRATCH2 + 2 * ((NET_STATE + 15) / 16 * 16);
    free(W);
    if (posix_memalign((void **)&W, 64, (NET_WEIGHTS + 15ul + most) * 4)) { W = NULL; return 0; }
    float *at = W + (NET_WEIGHTS + 15) / 16 * 16;
    M = (void *)at; at += sizeof *M / 4;
    scratch = at; at += SCRATCH;
    scratch2 = at; at += SCRATCH2;
    state = at; at += (NET_STATE + 15) / 16 * 16;
    state0 = at;
    memset(M, 0, most * 4);
    if (!load(weights, W, NET_WEIGHTS) || !load(start, state0, NET_STATE)) { free(W); W = NULL; return 0; }
    for (int i = 0; i < N; i++) {
        const double s = sin(M_PI * (i + .5) / N);
        win[i] = (float)sin(M_PI / 2 * s * s);
        tw[i] = (cx){(float)cos(2 * M_PI * i / N), (float)-sin(2 * M_PI * i / N)};
    }
    return 1;
}
void NAME(reset)(void) { memcpy(state, state0, NET_STATE * 4); memset(x_, 0, sizeof x_); memset(ola, 0, sizeof ola); }
// 0: a number that is none (NaN, infinite), and nothing good comes until the next reset. By its bits, as -ffast-math knows neither.
static int numbers(const float *x, size_t n)
{
    uint32_t top = 0;
    for (size_t i = 0; i < n; i++) { uint32_t v; memcpy(&v, x + i, 4); v &= 0x7f800000; top = v > top ? v : top; }
    return top != 0x7f800000;
}
int NAME(step)(const int16_t *in, int16_t *out)
{
    static cx a[N], b[N];
    static float s[2 * H + 2], e[2 * H + 2];
    memmove(x_, x_ + H, H * 4);
    for (int i = 0; i < H; i++) x_[H + i] = in[i] / 32768.f;
    for (int i = 0; i < N; i++) a[i] = (cx){x_[i] * win[i], 0};
    fft(b, a, N, 1);
    for (int i = 0; i <= H; i++) s[2 * i] = b[i].r, s[2 * i + 1] = b[i].i;
    net_run(W, s, state, e, state);
    a[0] = (cx){e[0], 0}; a[H] = (cx){e[2 * H], 0};
    for (int i = 1; i < H; i++) { a[i] = (cx){e[2 * i], -e[2 * i + 1]}; a[N - i] = (cx){e[2 * i], e[2 * i + 1]}; }
    fft(b, a, N, 1);
    for (int i = 0; i < N; i++) ola[i] += b[i].r / N * win[i];
    for (int i = 0; i < H; i++) { const float v = ola[i] * 32768; out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v)); }
    memmove(ola, ola + H, H * 4); memset(ola + H, 0, H * 4);
    return numbers(s, 2 * H + 2) && numbers(e, 2 * H + 2) && numbers(state, NET_STATE);
}
