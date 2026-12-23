/* w25q.c - W25Qxx driver (standard SPI commands from the Winbond datasheet). */
#include "w25q.h"

#include "FreeRTOS.h"
#include "bsp.h"
#include "main.h"
#include "semphr.h"
#include "spi.h"
#include "spi_bus.h"
#include "task.h"

#define CMD_WREN   0x06
#define CMD_RDSR1  0x05
#define CMD_READ   0x03
#define CMD_PP     0x02
#define CMD_SE     0x20
#define CMD_JEDEC  0x9F
#define CMD_WAKE   0xAB

static uint32_t jedec, size_bytes;

/* Several tasks use the flash (event log, settings): a command sequence such as write enable + program + wait
 * must not be interleaved with another one, or the chip ignores the second write. */
static SemaphoreHandle_t op_mutex;
static void op_lock(void) { xSemaphoreTake(op_mutex, portMAX_DELAY); }
static int op_unlock(int ok)
{
  xSemaphoreGive(op_mutex);
  return ok;
}

static void cs(int active) { HAL_GPIO_WritePin(FLASH_CS_GPIO_Port, FLASH_CS_Pin, active ? GPIO_PIN_RESET : GPIO_PIN_SET); }

static int xfer(const uint8_t *tx, uint8_t *rx, uint16_t n)
{
  static const uint8_t zeros[16] = {0};
  if (tx && rx)
    return HAL_SPI_TransmitReceive(&hspi2, (uint8_t *)tx, rx, n, 100) == HAL_OK;
  if (tx)
    return HAL_SPI_Transmit(&hspi2, (uint8_t *)tx, n, 100) == HAL_OK;
  int ok = 1;
  while (ok && n) {   /* receive by clocking out zeros */
    uint16_t k = n > sizeof zeros ? sizeof zeros : n;
    ok = HAL_SPI_TransmitReceive(&hspi2, (uint8_t *)zeros, rx, k, 100) == HAL_OK;
    rx += k;
    n -= k;
  }
  return ok;
}

/* One complete command under the bus lock. */
static int command(const uint8_t *hdr, uint16_t hlen, const uint8_t *tx, uint8_t *rx, uint16_t dlen)
{
  spi_bus_lock();
  cs(1);
  int ok = xfer(hdr, NULL, hlen);
  if (ok && dlen)
    ok = tx ? xfer(tx, NULL, dlen) : xfer(NULL, rx, dlen);
  cs(0);
  spi_bus_unlock();
  return ok;
}

static int status(uint8_t *sr)
{
  uint8_t c = CMD_RDSR1;
  return command(&c, 1, NULL, sr, 1);
}

static int wait_ready(uint32_t timeout_ms)
{
  TickType_t start = xTaskGetTickCount();
  uint8_t sr = 1;
  while (status(&sr) && (sr & 1)) {
    if (xTaskGetTickCount() - start > pdMS_TO_TICKS(timeout_ms))
      return 0;
    vTaskDelay(1);
  }
  return !(sr & 1);
}

static int write_enable(void)
{
  uint8_t c = CMD_WREN;
  return command(&c, 1, NULL, NULL, 0);
}

int w25q_init(void)
{
  uint8_t c = CMD_WAKE, id[3] = {0};
  if (op_mutex == NULL)
    op_mutex = xSemaphoreCreateMutex();
  command(&c, 1, NULL, NULL, 0);
  bsp_delay_us(5);   /* tRES1 after release from power-down */
  c = CMD_JEDEC;
  if (!command(&c, 1, NULL, id, 3))
    return 0;
  jedec = ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
  if (id[0] == 0x00 || id[0] == 0xFF)
    return 0;
  size_bytes = (id[2] >= 0x10 && id[2] <= 0x1A) ? (1u << id[2]) : 0;
  return size_bytes != 0;
}

uint32_t w25q_jedec_id(void) { return jedec; }
uint32_t w25q_size(void) { return size_bytes; }

int w25q_read(uint32_t addr, void *buf, size_t len)
{
  uint8_t h[4] = {CMD_READ, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
  op_lock();
  return op_unlock(command(h, 4, NULL, (uint8_t *)buf, (uint16_t)len));
}

int w25q_write_page(uint32_t addr, const void *buf, size_t len)
{
  if (len == 0 || len > W25Q_PAGE || (addr % W25Q_PAGE) + len > W25Q_PAGE)
    return 0;
  uint8_t h[4] = {CMD_PP, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
  op_lock();
  return op_unlock(write_enable() && command(h, 4, (const uint8_t *)buf, NULL, (uint16_t)len) && wait_ready(20));
}

int w25q_erase_sector(uint32_t addr)
{
  uint8_t h[4] = {CMD_SE, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
  op_lock();
  return op_unlock(write_enable() && command(h, 4, NULL, NULL, 0) && wait_ready(600));
}
