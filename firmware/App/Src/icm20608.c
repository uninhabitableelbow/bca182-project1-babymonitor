/*
 * icm20608.c - ICM20608 driver (register map: TDK ICM-20608-G datasheet).
 * Lab 3 driver moved to the shared soft-I2C bus API; filter set for 50 Hz sampling.
 */
#include "icm20608.h"

#include <math.h>

#include "FreeRTOS.h"
#include "board_pins.h"
#include "soft_i2c.h"
#include "task.h"

#define REG_SMPLRT_DIV     0x19
#define REG_CONFIG         0x1A
#define REG_GYRO_CONFIG    0x1B
#define REG_ACCEL_CONFIG   0x1C
#define REG_ACCEL_CONFIG2  0x1D
#define REG_ACCEL_XOUT_H   0x3B
#define REG_PWR_MGMT_1     0x6B
#define REG_PWR_MGMT_2     0x6C
#define REG_WHO_AM_I       0x75

static uint8_t addr;
static int16_t gyro_bias[3];
static int bias_settled;
/* 0.02 rad/s = 1.15 dps = 18.8 LSB at 16.4 LSB/dps: the stillness limit for (re)estimating the bias */
#define BIAS_STILL_RAD   0.02f
#define BIAS_STILL_COUNTS (BIAS_STILL_RAD * 57.29578f * IMU_GYRO_LSB_PER_DPS)

int icm20608_bias_settled(void) { return bias_settled; }

/* Called with every converted 50 Hz sample. Over each 1 s block, if the gyro (already bias-corrected)
 * spreads less than 0.02 rad/s per axis and |a| less than 0.01 g, the board is at rest: its mean gyro
 * reading is residual bias. Fold it in (fully the first time, then 25 % per still second). */
void icm20608_track_bias(const imu_sample_t *s)
{
  static float sg[3], qg[3], sa, qa;
  static int n;
  float g[3] = {s->gx, s->gy, s->gz};
  float a = sqrtf(s->ax * s->ax + s->ay * s->ay + s->az * s->az);
  for (int k = 0; k < 3; k++) {
    sg[k] += g[k];
    qg[k] += g[k] * g[k];
  }
  sa += a;
  qa += a * a;
  if (++n < 50)
    return;
  int still = 1;
  float mean[3];
  for (int k = 0; k < 3; k++) {
    mean[k] = sg[k] / n;
    still &= (qg[k] / n - mean[k] * mean[k]) < BIAS_STILL_RAD * BIAS_STILL_RAD;
  }
  float am = sa / n;
  still &= (qa / n - am * am) < 0.01f * 0.01f;
  if (still) {
    float gain = bias_settled ? 0.25f : 1.0f;
    for (int k = 0; k < 3; k++)
      gyro_bias[k] = (int16_t)(gyro_bias[k] + lrintf(gain * mean[k] * 57.29578f * IMU_GYRO_LSB_PER_DPS));
    bias_settled = 1;
  }
  n = 0;
  sa = qa = 0.0f;
  for (int k = 0; k < 3; k++)
    sg[k] = qg[k] = 0.0f;
}

uint8_t icm20608_address(void) { return addr; }
void icm20608_gyro_bias(int16_t out[3]) { out[0] = gyro_bias[0]; out[1] = gyro_bias[1]; out[2] = gyro_bias[2]; }

int icm20608_init(uint8_t *who_am_i)
{
  addr = 0;
  if (soft_i2c_probe(SOFT_I2C2, ICM20608_ADDR_A))
    addr = ICM20608_ADDR_A;
  else if (soft_i2c_probe(SOFT_I2C2, ICM20608_ADDR_B))
    addr = ICM20608_ADDR_B;
  if (addr == 0)
    return 0;

  int ok = soft_i2c_write_reg(SOFT_I2C2, addr, REG_PWR_MGMT_1, 0x80);   /* device reset */
  vTaskDelay(pdMS_TO_TICKS(100));
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_PWR_MGMT_1, 0x01);      /* wake, best clock */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_PWR_MGMT_2, 0x00);      /* all axes on */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_SMPLRT_DIV, 9);         /* 1 kHz / 10 = 100 Hz */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_CONFIG, 0x04);          /* gyro DLPF 20 Hz */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_GYRO_CONFIG, 0x18);     /* +-2000 dps */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_ACCEL_CONFIG, 0x10);    /* +-8 g */
  ok &= soft_i2c_write_reg(SOFT_I2C2, addr, REG_ACCEL_CONFIG2, 0x04);   /* accel DLPF 21.2 Hz */
  ok &= soft_i2c_read_regs(SOFT_I2C2, addr, REG_WHO_AM_I, who_am_i, 1);
  vTaskDelay(pdMS_TO_TICKS(50));
  return ok;
}

int icm20608_calibrate_gyro(int n)
{
  int32_t sum[3] = {0, 0, 0};
  int64_t sq[3] = {0, 0, 0};
  int got = 0;
  uint8_t raw[14];
  for (int i = 0; i < n; i++) {
    if (soft_i2c_read_regs(SOFT_I2C2, addr, REG_ACCEL_XOUT_H, raw, sizeof raw)) {
      for (int k = 0; k < 3; k++) {
        int32_t v = imu_be16(&raw[8 + 2 * k]);
        sum[k] += v;
        sq[k] += (int64_t)v * v;
      }
      got++;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  /* Only trust the average if the board was still: per-axis spread below BIAS_STILL_COUNTS. If it was
   * being moved (e.g. plugged in by hand), keep the bias at 0 and let icm20608_track_bias() find it
   * the first time the board rests. A moving calibration once put a 0.53 rad/s offset into the data. */
  int still = got > 0;
  for (int k = 0; k < 3 && still; k++) {
    float mean = (float)sum[k] / got;
    float var = (float)sq[k] / got - mean * mean;
    still = var < BIAS_STILL_COUNTS * BIAS_STILL_COUNTS;
  }
  for (int k = 0; k < 3; k++)
    gyro_bias[k] = still ? (int16_t)(sum[k] / got) : 0;
  bias_settled = still;
  return still ? got : -got;
}

int icm20608_read(imu_sample_t *out, float *temp_c)
{
  uint8_t raw[14];
  if (addr == 0 || !soft_i2c_read_regs(SOFT_I2C2, addr, REG_ACCEL_XOUT_H, raw, sizeof raw))
    return 0;
  /* A stuck bus or a sensor in reset reads as all 0x00 or all 0xFF: reject it, never use it as data */
  int all00 = 1, allff = 1;
  for (unsigned i = 0; i < sizeof raw; i++) {
    all00 &= raw[i] == 0x00;
    allff &= raw[i] == 0xFF;
  }
  if (all00 || allff)
    return 0;
  *out = imu_convert(raw, gyro_bias);
  if (temp_c)
    *temp_c = imu_be16(&raw[6]) / 326.8f + 25.0f;   /* datasheet: 326.8 LSB/degC, 0 = 25 degC */
  return 1;
}
