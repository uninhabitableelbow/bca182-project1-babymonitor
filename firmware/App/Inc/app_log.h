/*
 * app_log.h - console output on USART1 (ST-LINK virtual COM port, 115200 8N1).
 * After app_log_start() a line is copied into a ring buffer and sent by the USART1 interrupt, so a task never
 * waits for the UART. Tasks with priority >= 30 drop the line if the buffer is full; slower tasks wait.
 */
#ifndef APP_LOG_H
#define APP_LOG_H

#include <stddef.h>
#include <stdint.h>

void app_log_init(void);
void app_log_start(void);   /* interrupt-driven from here on; call before the scheduler starts */
/* "[ticks] text\r\n" */
void app_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void app_log_raw(const char *text, int len);
/* For fault handlers: no mutex, no formatting. */
void app_log_panic(const char *text);
uint32_t app_log_dropped(void);
size_t app_log_read(void *buf, size_t len);   /* console input; waits for at least one byte */
/* Raw mode for micdump: everything else written to the log is thrown away meanwhile. */
void app_log_raw_mode(int on, uint32_t baud);
void app_log_raw_write(const void *data, size_t len);

#endif
