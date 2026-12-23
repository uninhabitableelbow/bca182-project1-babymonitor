/*
 * motion.h - tilt and movement of the DEVICE from 50 Hz accelerometer/gyro samples.
 * It says nothing about the infant. The reference direction is the first second at rest.
 */
#ifndef MOTION_H
#define MOTION_H

#include <stdint.h>

typedef struct {
  float ref[3];     /* gravity direction at the reference position */
  float lp[3];      /* low-pass filtered acceleration, g */
  uint8_t have_ref, started, moved;
  uint16_t still;   /* samples in a row without movement */
  float tilt_deg;
} motion_t;

void motion_init(motion_t *m);
void motion_update(motion_t *m, const float acc_g[3], const float gyro_rad_s[3]);
void motion_set_reference(motion_t *m);   /* current direction becomes 0 degrees */

#endif
