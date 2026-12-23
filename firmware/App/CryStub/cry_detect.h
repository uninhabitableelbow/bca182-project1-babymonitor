/*
 * STUB, NOT A CLASSIFIER. Same API as ml/export/cry_detect.h (docs/contract.md) so that the firmware can be
 * built and its timing paths exercised before the trained model exists. p_cry is always 0: it never detects.
 * Used only when the build flag CRY_MODEL_STUB=1 is set.
 */
#ifndef CRY_DETECT_H
#define CRY_DETECT_H

#include <stddef.h>
#include <stdint.h>

typedef struct { float p_cry; float level_dbfs; uint32_t window; } cry_result_t;
typedef struct { uint32_t samples, window; double energy; } cry_state_t;
typedef struct { uint8_t unused; } cry_confirm_t;

void cry_init(cry_state_t *s);
int cry_push(cry_state_t *s, const int16_t *pcm, size_t n, cry_result_t *out);
void cry_confirm_init(cry_confirm_t *c);
int cry_confirm_update(cry_confirm_t *c, float p);

#endif
