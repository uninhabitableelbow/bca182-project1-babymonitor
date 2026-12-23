/* spi_bus.c - SPI2 bus mutex (priority inheritance, so a low-priority flash write cannot
 * block the Wi-Fi driver for longer than one transfer). */
#include "spi_bus.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

static SemaphoreHandle_t mutex;

void spi_bus_init(void)
{
  if (mutex == NULL)
    mutex = xSemaphoreCreateMutex();
}

void spi_bus_lock(void)
{
  if (mutex && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreTake(mutex, portMAX_DELAY);
}

void spi_bus_unlock(void)
{
  if (mutex && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreGive(mutex);
}
