/*
 * soft_i2c.c - bit-banged I2C masters on open-drain GPIOs with pull-ups.
 * Writing 1 releases a line, so the same pin can be read back as an input.
 * Extended from the Lab 3 single-bus version: two buses, a mutex per bus, raw
 * read/write transactions (AHT10) and bus recovery.
 */
#include "soft_i2c.h"

#include "FreeRTOS.h"
#include "board_pins.h"
#include "semphr.h"
#include "task.h"

typedef struct {
  GPIO_TypeDef *scl_port;
  uint16_t scl_pin;
  GPIO_TypeDef *sda_port;
  uint16_t sda_pin;
  SemaphoreHandle_t mutex;
  uint32_t errors;
} bus_t;

static bus_t buses[SOFT_I2C_COUNT] = {
  {I2C2_SCL_PORT, I2C2_SCL_PIN, I2C2_SDA_PORT, I2C2_SDA_PIN, NULL, 0},
  {I2C3_SCL_PORT, I2C3_SCL_PIN, I2C3_SDA_PORT, I2C3_SDA_PIN, NULL, 0},
};

static void i2c_wait(void)
{
  for (volatile int i = 0; i < 120; i++) {   /* ~100 kHz at 168 MHz (same as Lab 3) */
  }
}
static void scl(const bus_t *b, int level)
{
  HAL_GPIO_WritePin(b->scl_port, b->scl_pin, level ? GPIO_PIN_SET : GPIO_PIN_RESET);
  i2c_wait();
}
static void sda(const bus_t *b, int level)
{
  HAL_GPIO_WritePin(b->sda_port, b->sda_pin, level ? GPIO_PIN_SET : GPIO_PIN_RESET);
  i2c_wait();
}
static int sda_read(const bus_t *b) { return HAL_GPIO_ReadPin(b->sda_port, b->sda_pin) == GPIO_PIN_SET; }

static void start(const bus_t *b) { sda(b, 1); scl(b, 1); sda(b, 0); scl(b, 0); }
static void stop(const bus_t *b)  { sda(b, 0); scl(b, 1); sda(b, 1); }

static int write_byte(const bus_t *b, uint8_t byte)
{
  for (int i = 7; i >= 0; i--) {
    sda(b, (byte >> i) & 1);
    scl(b, 1);
    scl(b, 0);
  }
  sda(b, 1);                    /* release SDA for the acknowledge bit */
  scl(b, 1);
  int ack = !sda_read(b);
  scl(b, 0);
  return ack;
}

static uint8_t read_byte(const bus_t *b, int ack)
{
  uint8_t byte = 0;
  sda(b, 1);
  for (int i = 7; i >= 0; i--) {
    scl(b, 1);
    byte |= (uint8_t)(sda_read(b) << i);
    scl(b, 0);
  }
  sda(b, ack ? 0 : 1);          /* ACK every byte except the last */
  scl(b, 1);
  scl(b, 0);
  sda(b, 1);
  return byte;
}

static bus_t *lock(soft_i2c_bus_t bus)
{
  bus_t *b = &buses[bus];
  if (b->mutex && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreTake(b->mutex, portMAX_DELAY);
  return b;
}
static int unlock(bus_t *b, int ok)
{
  if (!ok)
    b->errors++;
  if (b->mutex && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreGive(b->mutex);
  return ok;
}

void soft_i2c_init(void)
{
  for (int i = 0; i < SOFT_I2C_COUNT; i++) {
    bus_t *b = &buses[i];
    GPIO_InitTypeDef g = {0};
    HAL_GPIO_WritePin(b->scl_port, b->scl_pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(b->sda_port, b->sda_pin, GPIO_PIN_SET);
    g.Mode = GPIO_MODE_OUTPUT_OD;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Pin = b->scl_pin;
    HAL_GPIO_Init(b->scl_port, &g);
    g.Pin = b->sda_pin;
    HAL_GPIO_Init(b->sda_port, &g);
    if (b->mutex == NULL)
      b->mutex = xSemaphoreCreateMutex();
    soft_i2c_recover((soft_i2c_bus_t)i);
  }
}

void soft_i2c_recover(soft_i2c_bus_t bus)
{
  const bus_t *b = &buses[bus];
  sda(b, 1);
  for (int i = 0; i < 9 && !sda_read(b); i++) {
    scl(b, 0);
    scl(b, 1);
  }
  stop(b);
}

int soft_i2c_probe(soft_i2c_bus_t bus, uint8_t addr7)
{
  bus_t *b = lock(bus);
  start(b);
  int ok = write_byte(b, (uint8_t)(addr7 << 1));
  stop(b);
  /* a missing device is an answer, not a bus error */
  if (b->mutex && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreGive(b->mutex);
  return ok;
}

int soft_i2c_write_reg(soft_i2c_bus_t bus, uint8_t addr7, uint8_t reg, uint8_t value)
{
  bus_t *b = lock(bus);
  start(b);
  int ok = write_byte(b, (uint8_t)(addr7 << 1)) && write_byte(b, reg) && write_byte(b, value);
  stop(b);
  return unlock(b, ok);
}

int soft_i2c_read_regs(soft_i2c_bus_t bus, uint8_t addr7, uint8_t reg, uint8_t *buf, size_t len)
{
  bus_t *b = lock(bus);
  start(b);
  int ok = write_byte(b, (uint8_t)(addr7 << 1)) && write_byte(b, reg);
  if (ok) {
    start(b);                   /* repeated start, then read */
    ok = write_byte(b, (uint8_t)((addr7 << 1) | 1));
    for (size_t i = 0; ok && i < len; i++)
      buf[i] = read_byte(b, i + 1 < len);
  }
  stop(b);
  return unlock(b, ok);
}

int soft_i2c_write(soft_i2c_bus_t bus, uint8_t addr7, const uint8_t *data, size_t len)
{
  bus_t *b = lock(bus);
  start(b);
  int ok = write_byte(b, (uint8_t)(addr7 << 1));
  for (size_t i = 0; ok && i < len; i++)
    ok = write_byte(b, data[i]);
  stop(b);
  return unlock(b, ok);
}

int soft_i2c_read(soft_i2c_bus_t bus, uint8_t addr7, uint8_t *buf, size_t len)
{
  bus_t *b = lock(bus);
  start(b);
  int ok = write_byte(b, (uint8_t)((addr7 << 1) | 1));
  for (size_t i = 0; ok && i < len; i++)
    buf[i] = read_byte(b, i + 1 < len);
  stop(b);
  return unlock(b, ok);
}

uint32_t soft_i2c_errors(soft_i2c_bus_t bus) { return buses[bus].errors; }
