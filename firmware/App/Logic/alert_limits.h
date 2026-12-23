/*
 * alert_limits.h - alert limits, changeable with the set_limits command and kept in flash.
 * The defaults are classroom values for a warm climate, not medical advice.
 */
#ifndef ALERT_LIMITS_H
#define ALERT_LIMITS_H

typedef struct {
  float temp_lo, temp_hi;   /* degC */
  float rh_lo, rh_hi;       /* %RH */
  float cry_thr;            /* cry probability threshold, 0.05..0.99 */
} limits_t;

void limits_defaults(limits_t *l);
int limits_valid(const limits_t *l);   /* ranges ok and lo < hi with room for the hysteresis */

#endif
