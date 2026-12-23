/*
 * aht10.c - AHT10 / AHT2x driver (ASAIR datasheets). The RT-Spark BSP names the part
 * "AHT21" but uses the AHT10 package, so both initialisation commands are tried:
 * 0xBE (AHT2x) first, then 0xE1 (AHT10). Measurement: 0xAC 0x33 0x00, ~80 ms, 6 bytes.
 */
#include "aht10.h"

#include "FreeRTOS.h"
#include "board_pins.h"
#include "soft_i2c.h"
#include "task.h"

#define STATUS_BUSY 0x80
#define STATUS_CAL  0x08

static const char *variant = "?";

const char *aht10_variant(void) { return variant; }

static int read_status(uint8_t *st) { return soft_i2c_read(SOFT_I2C3, AHT10_ADDR, st, 1); }

int aht10_init(void)
{
  vTaskDelay(pdMS_TO_TICKS(40));   /* power-up time */
  if (!soft_i2c_probe(SOFT_I2C3, AHT10_ADDR))
    return 0;
  uint8_t st = 0;
  if (read_status(&st) && (st & STATUS_CAL)) {
    variant = "AHT2x";   /* AHT2x are calibrated at the factory and report it at once */
    return 1;
  }
  static const uint8_t init_2x[] = {0xBE, 0x08, 0x00};
  static const uint8_t init_10[] = {0xE1, 0x08, 0x00};
  if (soft_i2c_write(SOFT_I2C3, AHT10_ADDR, init_2x, sizeof init_2x)) {
    vTaskDelay(pdMS_TO_TICKS(20));
    if (read_status(&st) && (st & STATUS_CAL)) {
      variant = "AHT2x";
      return 1;
    }
  }
  if (soft_i2c_write(SOFT_I2C3, AHT10_ADDR, init_10, sizeof init_10)) {
    vTaskDelay(pdMS_TO_TICKS(450));
    if (read_status(&st) && (st & STATUS_CAL)) {
      variant = "AHT10";
      return 1;
    }
  }
  return 0;
}

int aht10_measure(float *temp_c, float *rh)
{
  static const uint8_t trigger[] = {0xAC, 0x33, 0x00};
  if (!soft_i2c_write(SOFT_I2C3, AHT10_ADDR, trigger, sizeof trigger))
    return 0;
  uint8_t d[6];
  for (int tries = 0; tries < 5; tries++) {
    vTaskDelay(pdMS_TO_TICKS(tries == 0 ? 80 : 20));
    if (!soft_i2c_read(SOFT_I2C3, AHT10_ADDR, d, sizeof d))
      return 0;
    if (!(d[0] & STATUS_BUSY)) {
      uint32_t h = ((uint32_t)d[1] << 12) | ((uint32_t)d[2] << 4) | (d[3] >> 4);
      uint32_t t = (((uint32_t)d[3] & 0x0F) << 16) | ((uint32_t)d[4] << 8) | d[5];
      *rh = (float)h * 100.0f / 1048576.0f;
      *temp_c = (float)t * 200.0f / 1048576.0f - 50.0f;
      return 1;
    }
  }
  return 0;   /* still busy after ~160 ms */
}
