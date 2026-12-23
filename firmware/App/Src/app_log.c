/* app_log.c - see app_log.h. Also owns the USART1 interrupt (RX for the console, TX for the log). */
#include "app_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "stream_buffer.h"
#include "task.h"
#include "usart.h"

#define RING          2048u   /* power of two */
#define URGENT_PRIO   30u

static SemaphoreHandle_t log_mutex;
static StreamBufferHandle_t rx_stream;
static uint8_t ring[RING];
static volatile uint32_t head, tail;   /* free-running; head: tasks (under the mutex), tail: interrupt */
static volatile uint32_t dropped;
static volatile uint8_t started, raw_mode;

void app_log_init(void)
{
  log_mutex = xSemaphoreCreateMutex();
  rx_stream = xStreamBufferCreate(256, 1);
}

void app_log_start(void)
{
  HAL_NVIC_SetPriority(USART1_IRQn, 7, 0);
  HAL_NVIC_EnableIRQ(USART1_IRQn);
  USART1->CR1 |= USART_CR1_RXNEIE;
  started = 1;
}

uint32_t app_log_dropped(void) { return dropped; }
size_t app_log_read(void *buf, size_t len) { return xStreamBufferReceive(rx_stream, buf, len, portMAX_DELAY); }

void USART1_IRQHandler(void)
{
  BaseType_t woken = pdFALSE;
  uint32_t sr = USART1->SR;
  if (sr & (USART_SR_RXNE | USART_SR_ORE)) {
    uint8_t c = (uint8_t)USART1->DR;   /* reading DR also clears ORE */
    if (rx_stream)
      xStreamBufferSendFromISR(rx_stream, &c, 1, &woken);
  }
  if ((USART1->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
    if (tail != head) {
      USART1->DR = ring[tail % RING];
      tail++;
    } else {
      USART1->CR1 &= ~USART_CR1_TXEIE;
    }
  }
  portYIELD_FROM_ISR(woken);
}

static void uart_polled(const void *data, size_t len)
{
  HAL_UART_Transmit(&huart1, (const uint8_t *)data, (uint16_t)len, 500);
}

static void tx_kick(void)
{
  taskENTER_CRITICAL();
  USART1->CR1 |= USART_CR1_TXEIE;
  taskEXIT_CRITICAL();
}

void app_log_raw(const char *text, int len)
{
  if (!started || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
    uart_polled(text, (size_t)len);
    return;
  }
  int urgent = uxTaskPriorityGet(NULL) >= URGENT_PRIO;
  if (raw_mode || xSemaphoreTake(log_mutex, urgent ? pdMS_TO_TICKS(5) : portMAX_DELAY) != pdTRUE) {
    taskENTER_CRITICAL();
    dropped++;
    taskEXIT_CRITICAL();
    return;
  }
  if (urgent && RING - (head - tail) < (uint32_t)len) {
    dropped++;
  } else {
    while (len > 0) {
      while (head - tail >= RING)
        vTaskDelay(2);
      uint32_t n = RING - (head - tail), to_end = RING - head % RING;
      if (n > (uint32_t)len) n = (uint32_t)len;
      if (n > to_end) n = to_end;
      memcpy(&ring[head % RING], text, n);
      head += n;
      text += n;
      len -= (int)n;
      tx_kick();
    }
  }
  xSemaphoreGive(log_mutex);
}

void app_log(const char *fmt, ...)
{
  char line[224];
  int n = snprintf(line, sizeof line, "[%7lu] ", (unsigned long)xTaskGetTickCount());
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
  va_end(ap);
  strcat(line, "\r\n");
  app_log_raw(line, (int)strlen(line));
}

/* newlib's printf ends up here (overrides the weak _write in syscalls.c). */
int _write(int file, char *ptr, int len)
{
  (void)file;
  app_log_raw(ptr, len);
  return len;
}

void app_log_panic(const char *text)
{
  USART1->CR1 &= ~USART_CR1_TXEIE;
  uart_polled("\r\n!!! ", 6);
  uart_polled(text, strlen(text));
  uart_polled("\r\n", 2);
}

void app_log_raw_mode(int on, uint32_t baud)
{
  if (on) {
    raw_mode = 1;
    xSemaphoreTake(log_mutex, portMAX_DELAY);   /* waits for a line that is being copied */
  }
  while (head != tail || !(USART1->SR & USART_SR_TC))
    vTaskDelay(1);
  USART1->BRR = (HAL_RCC_GetPCLK2Freq() + baud / 2u) / baud;
  if (!on) {
    raw_mode = 0;
    xSemaphoreGive(log_mutex);
  }
}

void app_log_raw_write(const void *data, size_t len) { uart_polled(data, len); }
