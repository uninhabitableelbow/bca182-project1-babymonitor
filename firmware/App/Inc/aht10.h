/* aht10.h - AHT10/AHT21 temperature + humidity sensor on soft I2C3 (PE0/PE1), address 0x38. */
#ifndef AHT10_H
#define AHT10_H

int aht10_init(void);                          /* 1 on success (sensor answered and is calibrated) */
int aht10_measure(float *temp_c, float *rh);   /* blocks ~80 ms (task delay); 1 on success */
const char *aht10_variant(void);               /* "AHT10" or "AHT2x" (which init command worked) */

#endif
