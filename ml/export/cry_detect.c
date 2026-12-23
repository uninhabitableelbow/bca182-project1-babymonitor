/* Baby-cry detector: 512-point FFT -> 32 log bands -> small depthwise CNN. See ml/NOTES.md. Own code, no third-party parts. */
#define CRY_DETECT_IMPL
#include "cry_detect.h"
#include <math.h>
#include <string.h>

/* in-place radix-2 FFT of 256 complex points (re,im pairs) */
static void fft256(float *z)
{
    unsigned i, j = 0, len, k;
    for (i = 1; i < 256; i++) {
        unsigned bit = 128;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float r = z[2 * i], m = z[2 * i + 1];
            z[2 * i] = z[2 * j]; z[2 * i + 1] = z[2 * j + 1];
            z[2 * j] = r; z[2 * j + 1] = m;
        }
    }
    for (len = 2; len <= 256; len <<= 1) {
        unsigned half = len >> 1, step = 512 / len;
        for (k = 0; k < half; k++) {
            float wr = cry_cos[k * step], wi = -cry_sin[k * step];
            for (i = k; i < 256; i += len) {
                float *p = z + 2 * i, *q = z + 2 * (i + half);
                float r = q[0] * wr - q[1] * wi, m = q[0] * wi + q[1] * wr;
                q[0] = p[0] - r; q[1] = p[1] - m;
                p[0] += r; p[1] += m;
            }
        }
    }
}

static void frame_features(cry_state_t *s)
{
    float *z = s->a, sum = 0.0f;
    const float *w = cry_fb_w;
    int16_t *dst = s->hist[s->head];
    int i, b;
    for (i = 0; i < CRY_N; i++) {
        /* Hann window from the cosine table: 0.5 - 0.5 cos(2 pi i / 512) */
        float c = i < 256 ? cry_cos[i] : -cry_cos[i - 256];
        z[i] = (float)s->pcm[i] * (1.0f / 32768.0f) * (0.5f - 0.5f * c);
    }
    fft256(z);
    for (b = 0; b < CRY_BANDS; b++) {
        float e = 0.0f, l;
        int k = cry_fb_first[b], n = cry_fb_len[b];
        while (n--) { /* unpack bin k (1..255) of the real FFT */
            float ar = z[2 * k], ai = z[2 * k + 1], br = z[2 * (256 - k)], bi = -z[2 * (256 - k) + 1];
            float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi), dr = 0.5f * (ar - br), di = 0.5f * (ai - bi);
            float c = cry_cos[k], q = cry_sin[k];
            /* X = E + e^{-jw} * (D / j) ; D/j = (di, -dr) */
            float re = er + c * di - q * dr, im = ei - c * dr - q * di;
            e += (re * re + im * im) * *w++;
            k++;
        }
        e *= CRY_POWER_SCALE;
        sum += e * cry_band_bins[b];
        l = logf(e + cry_eps[b]) * 1024.0f;
        l = l > 32767.0f ? 32767.0f : l < -32768.0f ? -32768.0f : l;
        dst[b] = (int16_t)(l < 0 ? l - 0.5f : l + 0.5f);
    }
    s->level_sum += sum;
    s->head = (uint16_t)((s->head + 1) % CRY_FRAMES);
}

static void depthwise(const float *in, int T, int F, int C, int st, float *out, const float *w, const float *bias)
{
    int t, f, c, i, j, T2 = (T + st - 1) / st, F2 = (F + st - 1) / st;
    for (t = 0; t < T2; t++)
        for (f = 0; f < F2; f++) {
            float *o = out + (t * F2 + f) * C;
            for (c = 0; c < C; c++) o[c] = bias[c];
            for (i = 0; i < 3; i++) {
                int y = t * st + i - 1;
                if (y < 0 || y >= T) continue;
                for (j = 0; j < 3; j++) {
                    int x = f * st + j - 1;
                    const float *p, *k = w + (i * 3 + j) * C;
                    if (x < 0 || x >= F) continue;
                    p = in + (y * F + x) * C;
                    for (c = 0; c < C; c++) o[c] += p[c] * k[c];
                }
            }
            for (c = 0; c < C; c++) if (o[c] < 0) o[c] = 0;
        }
}

static void pointwise(const float *in, int n, int C, int D, float *out, const float *w, const float *bias)
{
    int i, c, d;
    for (i = 0; i < n; i++, in += C) {
        const float *k = w;
        for (d = 0; d < D; d++) {
            float v = bias[d];
            for (c = 0; c < C; c++) v += in[c] * *k++;
            *out++ = v > 0 ? v : 0;
        }
    }
}

static float infer(cry_state_t *s)
{
    int t, f, c, i, j;
    int32_t total = 0;
    float mean, z, *a = s->a, *b = s->b;
    for (t = 0; t < CRY_FRAMES; t++) for (f = 0; f < CRY_BANDS; f++) total += s->hist[t][f];
    mean = (float)total / (float)(CRY_FRAMES * CRY_BANDS);
    /* conv1: 5x5, stride 4 in time and 2 in frequency, padding 2 */
    for (t = 0; t < CRY_T1; t++)
        for (f = 0; f < CRY_F1; f++) {
            float *o = a + (t * CRY_F1 + f) * CRY_C1;
            for (c = 0; c < CRY_C1; c++) o[c] = cry_c1_b[c];
            for (i = 0; i < 5; i++) {
                int y = t * 4 + i - 2;
                const int16_t *h;
                if (y < 0 || y >= CRY_FRAMES) continue;
                h = s->hist[(s->head + y) % CRY_FRAMES];
                for (j = 0; j < 5; j++) {
                    int x = f * 2 + j - 2;
                    const float *k = cry_c1_w + (i * 5 + j) * CRY_C1;
                    float v;
                    if (x < 0 || x >= CRY_BANDS) continue;
                    v = ((float)h[x] - mean) * (0.5f / 1024.0f);
                    for (c = 0; c < CRY_C1; c++) o[c] += v * k[c];
                }
            }
            for (c = 0; c < CRY_C1; c++) if (o[c] < 0) o[c] = 0;
        }
    depthwise(a, CRY_T1, CRY_F1, CRY_C1, 2, b, cry_d1_w, cry_d1_b);                         /* b: T2 x F2 x C1 */
    pointwise(b, CRY_T2 * CRY_F2, CRY_C1, CRY_C2, a, cry_p1_w, cry_p1_b);                   /* a: T2 x F2 x C2 */
    depthwise(a, CRY_T2, CRY_F2, CRY_C2, 2, b, cry_d2_w, cry_d2_b);                         /* b: T3 x F3 x C2 */
    pointwise(b, CRY_T3 * CRY_F3, CRY_C2, CRY_C3, a, cry_p2_w, cry_p2_b);                   /* a: T3 x F3 x C3 */
    depthwise(a, CRY_T3, CRY_F3, CRY_C3, 1, b, cry_d3_w, cry_d3_b);
    pointwise(b, CRY_T3 * CRY_F3, CRY_C3, CRY_C3, a, cry_p3_w, cry_p3_b);
    z = cry_fc_b;
    for (c = 0; c < CRY_C3; c++) {
        float sum = 0, mx = 0; /* values are >= 0 after ReLU */
        for (i = 0; i < CRY_T3 * CRY_F3; i++) {
            float v = a[i * CRY_C3 + c];
            sum += v;
            if (v > mx) mx = v;
        }
        z += cry_fc_w[c] * sum * (1.0f / (CRY_T3 * CRY_F3)) + cry_fc_w[CRY_C3 + c] * mx;
    }
    z = z > 30.0f ? 30.0f : z < -30.0f ? -30.0f : z;
    return 1.0f / (1.0f + expf(-z));
}

void cry_init(cry_state_t *s)
{
    int t, b;
    memset(s, 0, sizeof *s);
    for (t = 0; t < CRY_FRAMES; t++)
        for (b = 0; b < CRY_BANDS; b++) s->hist[t][b] = (int16_t)(logf(cry_eps[b]) * 1024.0f - 0.5f);
}

int cry_push(cry_state_t *s, const int16_t *pcm, size_t n, cry_result_t *out)
{
    int ready = 0;
    while (n) {
        size_t k = (size_t)(CRY_N - s->fill);
        if (k > n) k = n;
        memcpy(s->pcm + s->fill, pcm, k * sizeof *pcm);
        pcm += k; n -= k; s->fill = (uint16_t)(s->fill + k);
        if (s->fill < CRY_N) break;
        s->fill = 0;
        frame_features(s);
        if (++s->since == CRY_STRIDE) {
            s->since = 0;
            out->level_dbfs = 10.0f * log10f(s->level_sum / CRY_STRIDE + 1e-12f);
            s->level_sum = 0;
            out->p_cry = infer(s);
            out->window = ++s->window;
            ready = 1;
        }
    }
    return ready;
}

void cry_confirm_init(cry_confirm_t *c)
{
    c->thr = CRY_THRESHOLD; c->hits = 0; c->on = 0; c->low = 0;
}

int cry_confirm_update(cry_confirm_t *c, float p)
{
    int hit = p >= c->thr, i, k = 0;
    c->hits = ((c->hits << 1) | (uint32_t)hit) & ((1u << CRY_CONFIRM_M) - 1u);
    c->low = hit ? 0 : (uint8_t)(c->low < 255 ? c->low + 1 : 255);
    if (c->on) {
        if (c->low >= CRY_CONFIRM_OFF) { c->on = 0; c->hits = 0; }
    } else {
        for (i = 0; i < CRY_CONFIRM_M; i++) k += (int)((c->hits >> i) & 1u);
        if (k >= CRY_CONFIRM_K) c->on = 1;
    }
    return c->on ? 2 : hit;
}
