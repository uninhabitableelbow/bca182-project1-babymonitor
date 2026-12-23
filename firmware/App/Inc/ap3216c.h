/* ap3216c.h - AP3216C ambient light + proximity (+IR) sensor on soft I2C2, address 0x1E. */
#ifndef AP3216C_H
#define AP3216C_H

#include <stdint.h>

typedef struct {
  float lux;          /* ambient light, 0.35 lux/count on the default 20661 lux range */
  uint16_t ps;        /* proximity, 10-bit raw (0 = nothing near, 1023 = very close) */
  uint16_t ir;        /* IR channel, 10-bit raw */
  uint8_t ps_valid;   /* 0 when the IR overflow flag says the PS value is unusable */
} ap3216c_reading_t;

int ap3216c_init(void);   /* SW reset, then ALS+PS continuous mode. 1 on success */
int ap3216c_read(ap3216c_reading_t *out);   /* 1 on success; values update every ~112 ms */

#endif
