/*
 * ap3216c.c - AP3216C driver (register map: Lite-On/Dyna-Image AP3216C datasheet,
 * init sequence as in RT-Thread's ap3216c package: SW reset, then ALS+PS mode).
 */
#include "ap3216c.h"

#include "FreeRTOS.h"
#include "board_pins.h"
#include "soft_i2c.h"
#include "task.h"

#define REG_SYS_CONFIG  0x00
#define REG_IR_DATA_L   0x0A
#define REG_ALS_CONFIG  0x10
#define MODE_ALS_PS     0x03
#define MODE_SW_RESET   0x04

int ap3216c_init(void)
{
  if (!soft_i2c_probe(SOFT_I2C2, AP3216C_ADDR))
    return 0;
  int ok = soft_i2c_write_reg(SOFT_I2C2, AP3216C_ADDR, REG_SYS_CONFIG, MODE_SW_RESET);
  vTaskDelay(pdMS_TO_TICKS(20));
  ok &= soft_i2c_write_reg(SOFT_I2C2, AP3216C_ADDR, REG_ALS_CONFIG, 0x00);   /* range 20661 lux */
  ok &= soft_i2c_write_reg(SOFT_I2C2, AP3216C_ADDR, REG_SYS_CONFIG, MODE_ALS_PS);
  uint8_t mode = 0;
  ok &= soft_i2c_read_regs(SOFT_I2C2, AP3216C_ADDR, REG_SYS_CONFIG, &mode, 1);
  vTaskDelay(pdMS_TO_TICKS(120));   /* first ALS+PS conversion */
  return ok && mode == MODE_ALS_PS;
}

int ap3216c_read(ap3216c_reading_t *out)
{
  uint8_t d[6];   /* 0x0A IR_L, 0x0B IR_H, 0x0C ALS_L, 0x0D ALS_H, 0x0E PS_L, 0x0F PS_H */
  /* One register per transfer: the AP3216C does not auto-increment the register address in a burst
   * read (a 6-byte burst returned 0 in every low byte), so read 0x0A..0x0F one at a time like the BSP. */
  for (unsigned i = 0; i < sizeof d; i++)
    if (!soft_i2c_read_regs(SOFT_I2C2, AP3216C_ADDR, (uint8_t)(REG_IR_DATA_L + i), &d[i], 1))
      return 0;
  out->ir = (uint16_t)(((uint16_t)d[1] << 2) | (d[0] & 0x03));
  out->lux = (float)(((uint16_t)d[3] << 8) | d[2]) * 0.35f;
  out->ps = (uint16_t)((((uint16_t)d[5] & 0x3F) << 4) | (d[4] & 0x0F));
  out->ps_valid = !((d[4] & 0x40) || (d[5] & 0x40));   /* IR_OF: too much ambient IR */
  return 1;
}
