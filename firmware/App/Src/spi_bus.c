/*
 * spi_bus.c - who may use SPI2 (Wi-Fi module and flash). A binary semaphore WITHOUT priority inheritance, on purpose:
 * the flash code holds other mutexes around it, and FreeRTOS 10.3.1 gives an inherited priority back only when a task
 * holds no mutex at all. With a mutex the net task (18) once kept the Wi-Fi priority (40) for 0.7 s.
 * The price: the Wi-Fi driver may wait for one flash command (max 260 bytes) of a task that is itself preempted,
 * mostly by one classifier run (17 ms).
 */
#include "spi_bus.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

static SemaphoreHandle_t bus;

void spi_bus_init(void)
{
  if (bus == NULL) {
    bus = xSemaphoreCreateBinary();
    xSemaphoreGive(bus);
  }
}

void spi_bus_lock(void)
{
  if (bus && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreTake(bus, portMAX_DELAY);
}

void spi_bus_unlock(void)
{
  if (bus && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreGive(bus);
}
