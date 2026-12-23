/* STUB, NOT A CLASSIFIER - see cry_detect.h in this folder. */
#include <math.h>
#include <string.h>

#include "cry_detect.h"

void cry_init(cry_state_t *s) { memset(s, 0, sizeof *s); }

int cry_push(cry_state_t *s, const int16_t *pcm, size_t n, cry_result_t *out)
{
  for (size_t i = 0; i < n; i++)
    s->energy += (double)pcm[i] * pcm[i];
  s->samples += (uint32_t)n;
  if (s->samples < 16000u)
    return 0;
  out->p_cry = 0.0f;
  out->level_dbfs = 10.0f * log10f((float)(s->energy / s->samples) / 1073741824.0f + 1e-10f);
  out->window = ++s->window;
  s->samples = 0;
  s->energy = 0;
  return 1;
}

void cry_confirm_init(cry_confirm_t *c) { memset(c, 0, sizeof *c); }
int cry_confirm_update(cry_confirm_t *c, float p) { (void)c; (void)p; return 0; }
