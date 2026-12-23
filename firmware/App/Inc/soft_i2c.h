/*
 * soft_i2c.h - bit-banged I2C masters (the RT-Spark sensors sit on pins without a hardware I2C
 * function, so RT-Thread drives them as "soft I2C" too).
 *
 *   SOFT_I2C2: SCL PF1 / SDA PF0 - ICM20608, AP3216C, ES8388
 *   SOFT_I2C3: SCL PE0 / SDA PE1 - AHT10
 *
 * Each bus has a FreeRTOS mutex, so different tasks can share it. Every call holds the
 * bus for one complete transaction.
 */
#ifndef SOFT_I2C_H
#define SOFT_I2C_H

#include <stddef.h>
#include <stdint.h>

typedef enum { SOFT_I2C2 = 0, SOFT_I2C3 = 1, SOFT_I2C_COUNT } soft_i2c_bus_t;

void soft_i2c_init(void);   /* configures the pins and creates the mutexes (before the scheduler) */

/* All return 1 on success (every byte acknowledged), 0 otherwise. */
int soft_i2c_probe(soft_i2c_bus_t bus, uint8_t addr7);
int soft_i2c_write_reg(soft_i2c_bus_t bus, uint8_t addr7, uint8_t reg, uint8_t value);
int soft_i2c_read_regs(soft_i2c_bus_t bus, uint8_t addr7, uint8_t reg, uint8_t *buf, size_t len);
int soft_i2c_write(soft_i2c_bus_t bus, uint8_t addr7, const uint8_t *data, size_t len);
int soft_i2c_read(soft_i2c_bus_t bus, uint8_t addr7, uint8_t *buf, size_t len);

/* Recovery: clocks SCL until a stuck slave releases SDA, then sends STOP. */
void soft_i2c_recover(soft_i2c_bus_t bus);

/* Error counters (NACKs) for the diagnostics page. */
uint32_t soft_i2c_errors(soft_i2c_bus_t bus);

#endif
