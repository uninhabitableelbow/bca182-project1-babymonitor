#include "motion.h"

#include <math.h>
#include <string.h>

#define STILL_FOR_REF 50u     /* 1 s */
#define STILL_FOR_REST 100u   /* 2 s without movement -> moved = 0 */
#define ACC_STEP_G    0.12f   /* sample against its low-pass */
#define GYRO_RAD_S    0.35f   /* 20 deg/s */

void motion_init(motion_t *m) { memset(m, 0, sizeof *m); }

void motion_set_reference(motion_t *m)
{
  memcpy(m->ref, m->lp, sizeof m->ref);
  m->have_ref = 1;
  m->tilt_deg = 0.0f;
}

void motion_update(motion_t *m, const float a[3], const float g[3])
{
  if (!m->started) {
    memcpy(m->lp, a, sizeof m->lp);
    m->started = 1;
  }
  float d2 = 0.0f, g2 = 0.0f;
  for (int i = 0; i < 3; i++) {
    float d = a[i] - m->lp[i];
    d2 += d * d;
    g2 += g[i] * g[i];
    m->lp[i] += 0.1f * d;     /* time constant about 0.2 s */
  }
  if (d2 > ACC_STEP_G * ACC_STEP_G || g2 > GYRO_RAD_S * GYRO_RAD_S) {
    m->still = 0;
    if (m->have_ref)
      m->moved = 1;
  } else if (m->still < 0xFFFFu) {
    m->still++;
  }
  if (m->still >= STILL_FOR_REST)
    m->moved = 0;
  if (!m->have_ref) {
    if (m->still >= STILL_FOR_REF)
      motion_set_reference(m);
    return;
  }
  float dot = 0.0f, n1 = 0.0f, n2 = 0.0f;
  for (int i = 0; i < 3; i++) {
    dot += m->lp[i] * m->ref[i];
    n1 += m->lp[i] * m->lp[i];
    n2 += m->ref[i] * m->ref[i];
  }
  float n = sqrtf(n1 * n2);
  if (n > 1e-3f) {
    float c = dot / n;
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    m->tilt_deg = acosf(c) * 57.29578f;
  }
}
