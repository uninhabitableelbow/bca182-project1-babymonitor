/* icm20608.h - on-board ICM20608 6-axis IMU on soft I2C2 (PF1/PF0). */
#ifndef ICM20608_H
#define ICM20608_H

#include <stdint.h>

#include "imu_convert.h"

/* Finds the sensor (0x68 or 0x69), resets and configures it: +-8 g, +-2000 dps,
 * 20 Hz digital low-pass (anti-aliasing for 50 Hz sampling), 100 Hz internal rate.
 * Returns 1 on success and reports WHO_AM_I (0xAF for the ICM-20608-G). */
int icm20608_init(uint8_t *who_am_i);

/* Averages the gyro over n readings and stores the bias if the board was still. Returns the readings
 * used, or minus that count if the board moved (bias left at 0 for icm20608_track_bias to set). */
int icm20608_calibrate_gyro(int n);

/* One reading in g and rad/s; also the die temperature in degC if temp_c != NULL. Returns 1 on success. */
int icm20608_read(imu_sample_t *out, float *temp_c);

uint8_t icm20608_address(void);
void icm20608_gyro_bias(int16_t out[3]);
/* Running bias correction: call with every sample; re-estimates the bias whenever the board rests. */
void icm20608_track_bias(const imu_sample_t *s);
int icm20608_bias_settled(void);   /* 1 once the bias came from a still period */

#endif
