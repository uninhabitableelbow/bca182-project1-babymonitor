/* Baby-cry detector for BCA182 Project 1. Portable C99, float32, no malloc. API fixed by docs/contract.md.
 * Input: 16 kHz mono int16, any chunk size. A result every 0.512 s from the last 2.048 s.
 * Not a medical or safety device. */
#ifndef CRY_DETECT_H
#define CRY_DETECT_H
#include <stddef.h>
#include <stdint.h>
#include "cry_model_data.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float p_cry;       /* 0..1 */
    float level_dbfs;  /* sound level in the last 0.512 s, about 290-3600 Hz only (mains hum is left out) */
    uint32_t window;   /* result counter, starts at 1 */
} cry_result_t;

typedef struct {
    /* scratch first: valid only inside cry_push */
    float a[CRY_T1 * CRY_F1 * CRY_C1];
    float b[CRY_T2 * CRY_F2 * CRY_C2];
    int16_t hist[CRY_FRAMES][CRY_BANDS]; /* ring of log band energies, 1/1024 units */
    int16_t pcm[CRY_N];
    float level_sum;
    uint32_t window;
    uint16_t fill, head, since;
} cry_state_t;

void cry_init(cry_state_t *s);
int cry_push(cry_state_t *s, const int16_t *pcm, size_t n, cry_result_t *out); /* returns 1 when a new window result is ready.
   Push at most 8192 samples per call: if one call completes several windows only the last result is returned. */

/* Event confirmation. thr may be changed after cry_confirm_init (set_limits cry_thr). */
typedef struct {
    float thr;
    uint32_t hits;
    uint8_t on, low;
} cry_confirm_t;
void cry_confirm_init(cry_confirm_t *c);
int cry_confirm_update(cry_confirm_t *c, float p); /* 0 none, 1 possible, 2 crying */

#ifdef __cplusplus
}
#endif
#endif
