#include "audio_level.h"

#include <math.h>
#include <string.h>

/* 2nd-order Butterworth high-pass, 220 Hz at 15997 Hz (RBJ audio EQ cookbook formulas) */
#define B0 0.94072657f
#define B1 (-1.88145314f)
#define A1 (-1.87793670f)
#define A2 0.88496957f

#define FLAT_SPAN 2        /* a working ADC always shows more than 2 LSB of noise */
#define CORR_LIMIT (-0.2f) /* the microphone gives about -0.96; unrelated noise gives about 0 */

void audio_level_init(audio_level_t *l)
{
  memset(l, 0, sizeof *l);
  l->rms_dbfs = l->raw_dbfs = l->avg_dbfs = l->floor_dbfs = -96.0f;
}

static float to_db(float mean_square)
{
  return mean_square > 0.25f ? 10.0f * log10f(mean_square / 1073741824.0f) : -96.0f;
}

void audio_level_block(audio_level_t *l, const int16_t *x, int16_t *out, size_t n)
{
  if (n == 0)
    return;
  int64_t sl = 0, sr = 0, sll = 0, srr = 0, slr = 0;
  int32_t lo = 32767, hi = -32768;
  float hp = 0.0f;
  for (size_t i = 0; i < n; i++) {
    int32_t L = x[2 * i], R = x[2 * i + 1], m = (L - R) / 2;
    sl += L;
    sr += R;
    sll += L * L;
    srr += R * R;
    slr += L * R;
    if (L < lo) lo = L;
    if (L > hi) hi = L;
    if (R < lo) lo = R;
    if (R > hi) hi = R;
    if (L >= 32767 || L <= -32768 || R >= 32767 || R <= -32768) l->clipped++;
    out[i] = (int16_t)m;
    float v = (float)m, y = B0 * v + B1 * l->x1 + B0 * l->x2 - A1 * l->y1 - A2 * l->y2;
    l->x2 = l->x1;
    l->x1 = v;
    l->y2 = l->y1;
    l->y1 = y;
    hp += y * y;
  }
  float k = 1.0f / (float)n, ml = (float)sl * k, mr = (float)sr * k;
  float vl = (float)sll * k - ml * ml, vr = (float)srr * k - mr * mr, cov = (float)slr * k - ml * mr;
  l->rms_dbfs = to_db(hp * k);
  l->raw_dbfs = to_db((vl + vr - 2.0f * cov) * 0.25f);   /* variance of (L - R) / 2 */
  l->flat_blocks = hi - lo <= FLAT_SPAN ? l->flat_blocks + 1u : 0u;
  float corr = vl > 0.0f && vr > 0.0f ? cov / sqrtf(vl * vr) : 0.0f;
  if (!l->started) {
    l->started = 1;
    l->lr_corr = corr;
    l->avg_dbfs = l->floor_dbfs = l->rms_dbfs;
  }
  l->lr_corr += 0.06f * (corr - l->lr_corr);
  l->odd_blocks = l->lr_corr > CORR_LIMIT ? l->odd_blocks + 1u : 0u;
  l->avg_dbfs += 0.06f * (l->rms_dbfs - l->avg_dbfs);
  l->floor_dbfs += (l->avg_dbfs < l->floor_dbfs ? 0.05f : 0.0005f) * (l->avg_dbfs - l->floor_dbfs);
}

float cry_apply_threshold(float p, float thr, float model_thr)
{
  if (p <= 0.0f || thr <= 0.0f || thr >= 1.0f)
    return p;
  if (p >= 1.0f)
    return 1.0f;
  return p <= thr ? p * model_thr / thr : model_thr + (p - thr) * (1.0f - model_thr) / (1.0f - thr);
}
