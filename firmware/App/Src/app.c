/*
 * app.c - creates the shared objects and tasks; shared status, watchdog, RTOS hooks, boot diagnostics.
 * See app.h for the task table. Started from the Lab 4 firmware of the same author.
 */
#include "app.h"

#include <string.h>

#include "FreeRTOS.h"
#include "app_log.h"
#include "queue.h"
#include "soft_i2c.h"
#include "spi_bus.h"
#include "stats.h"
#include "stm32f4xx_hal.h"
#include "task.h"
#include "task_audio.h"

app_status_t g_status;

/* FreeRTOS heap in the 64 KB CCM RAM (configAPPLICATION_ALLOCATED_HEAP = 1). The heap holds
 * the task stacks and kernel objects only: no DMA buffer is ever allocated from it. */
uint8_t ucHeap[configTOTAL_HEAP_SIZE] __attribute__((section(".ccmbss"), aligned(8)));

/* ------------------------------------------------------------------- task table ---- */
typedef struct {
  TaskFunction_t fn;
  const char *name;
  uint16_t stack_words;
  UBaseType_t prio;
  TaskHandle_t *handle;
} task_def_t;

static const task_def_t tasks[] = {
  {task_audio,   "audio",   384,  47, NULL},
  {task_imu,     "imu",     640,  45, NULL},
  {task_alarm,   "alarm",   768,  38, NULL},
  {task_cry,     "cry",     768, 30, NULL},
  {task_env,     "env",     768,  26, NULL},
  {task_console, "console", 1024, 22, NULL},
  {task_logger,  "logger",  768,  20, NULL},
  {task_net,     "net",     1024, 18, NULL},
};

/* ------------------------------------------------------------------- reset cause ---- */
static int reset_cause;
int app_reset_cause(void) { return reset_cause; }

const char *app_reset_cause_name(void)
{
  static const char *const n[] = {"unknown", "power-on", "reset pin / ST-LINK", "software", "WATCHDOG", "brown-out"};
  return n[reset_cause];
}

static void read_reset_cause(void)
{
  uint32_t csr = RCC->CSR;
  if (csr & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF)) reset_cause = 4;
  else if (csr & RCC_CSR_SFTRSTF) reset_cause = 3;
  else if (csr & RCC_CSR_PORRSTF) reset_cause = 1;
  else if (csr & RCC_CSR_BORRSTF) reset_cause = 5;
  else if (csr & RCC_CSR_PINRSTF) reset_cause = 2;
  RCC->CSR |= RCC_CSR_RMVF;
}

/* --------------------------------------------------------------------- watchdog ---- */
static volatile uint32_t heartbeats;

void app_heartbeat(uint32_t bit)
{
  taskENTER_CRITICAL();
  heartbeats |= bit;
  taskEXIT_CRITICAL();
}

/* Called by the alarm task once per second: feeds the IWDG only if every critical task checked in. */
void app_watchdog_service(void)
{
  taskENTER_CRITICAL();
  uint32_t hb = heartbeats;
  heartbeats = 0;
  taskEXIT_CRITICAL();
  if ((hb & HB_ALL) == HB_ALL)
    IWDG->KR = 0xAAAA;
}

static void watchdog_start(void)
{
  DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;   /* do not reset while halted in the debugger */
  IWDG->KR = 0x5555;
  IWDG->PR = 4;        /* LSI 32 kHz / 64 = 500 Hz */
  IWDG->RLR = 2000;    /* 4 s */
  IWDG->KR = 0xAAAA;
  IWDG->KR = 0xCCCC;
}

/* ------------------------------------------------------------------- shared state ---- */
/* A critical section of a few microseconds, not a mutex: a mutex would pass the priority of the audio task (47)
 * on to a slow task, and FreeRTOS takes it back only when that task holds no mutex at all (see NOTES.md, 9a). */
void app_lock(void)
{
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    taskENTER_CRITICAL();
}
void app_unlock(void)
{
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    taskEXIT_CRITICAL();
}
void app_status_snapshot(app_status_t *out)
{
  app_lock();
  *out = g_status;
  app_unlock();
}

/* ------------------------------------------------------------- boot trace ---- */
extern UART_HandleTypeDef huart1;

void app_boot_mark(const char *text)
{
  HAL_UART_Transmit(&huart1, (const uint8_t *)text, (uint16_t)strlen(text), 100);
  HAL_UART_Transmit(&huart1, (const uint8_t *)"\r\n", 2, 100);
}

static void put_hex(const char *name, uint32_t v)
{
  char b[24];
  static const char hx[] = "0123456789ABCDEF";
  size_t n = strlen(name);
  memcpy(b, name, n);
  b[n++] = '=';
  for (int i = 7; i >= 0; i--)
    b[n++] = hx[(v >> (i * 4)) & 0xFu];
  b[n++] = ' ';
  HAL_UART_Transmit(&huart1, (const uint8_t *)b, (uint16_t)n, 100);
}

extern volatile uint32_t g_boot_fail[3];
extern volatile uint32_t g_boot_stage;

void app_boot_report_previous(void)
{
  if (g_boot_fail[0] == 0xB007FA11u) {
    static const char *const stage[] = {"?", "HAL_Init", "clock setup", "peripheral init", "bsp/rtc/RTOS init", "running"};
    uint32_t s = g_boot_fail[1] < 6 ? g_boot_fail[1] : 0;
    app_boot_mark(g_boot_fail[2] ? "!!! previous boot: HARDFAULT during" : "!!! previous boot: Error_Handler during");
    app_boot_mark(stage[s]);
    if (g_boot_fail[2])
      put_hex("PC", g_boot_fail[2]);
    app_boot_mark("");
  }
  g_boot_fail[0] = 0;
}

/* Called from HardFault_Handler with the stacked exception frame (r0 r1 r2 r3 r12 lr pc xpsr). */
void app_fault_dump(const uint32_t *frame)
{
  app_boot_mark("\r\n!!! HARDFAULT");
  put_hex("PC", frame[6]);
  put_hex("LR", frame[5]);
  put_hex("CFSR", SCB->CFSR);
  put_hex("HFSR", SCB->HFSR);
  put_hex("BFAR", SCB->BFAR);
  put_hex("MMFAR", SCB->MMFAR);
  app_boot_mark("");
  g_boot_fail[0] = 0xB007FA11u;   /* reported by the next boot */
  g_boot_fail[1] = g_boot_stage;
  g_boot_fail[2] = frame[6] ? frame[6] : 1u;
  for (int k = 0; k < 12; k++) {    /* red LED blinks ~3 s, then reset (the IWDG may not be running yet) */
    HAL_GPIO_TogglePin(GPIOF, GPIO_PIN_12);
    for (volatile uint32_t i = 0; i < 2000000u; i++) {
    }
  }
  NVIC_SystemReset();
}

/* ------------------------------------------------------------------------ init ---- */
void app_init(void)
{
  app_boot_mark("boot: app_init");
  read_reset_cause();
  app_log_init();
  spi_bus_init();
  soft_i2c_init();
  stats_init();
  store_init_queue();
  alarm_module_init();
  audio_init_queues();
  g_status.wifi_wanted = 1;
  /* until the first check, assume good: the alarm rules need 2 s of failure before they report a fault */
  g_status.aht_ok = g_status.als_ok = g_status.imu_ok = 1;
  app_boot_mark("boot: queues ok");

  for (unsigned i = 0; i < sizeof tasks / sizeof tasks[0]; i++) {
    const task_def_t *t = &tasks[i];
    if (xTaskCreate(t->fn, t->name, t->stack_words, NULL, t->prio, t->handle) != pdPASS)
      app_log("FATAL: could not create task %s (heap free %u)", t->name, (unsigned)xPortGetFreeHeapSize());
  }
  app_boot_mark("boot: tasks created");
  g_boot_stage = 5;
  app_log("Baby monitor %s, reset cause: %s", DEVICE_FW_VERSION, app_reset_cause_name());
  app_log("Classroom prototype. Not a medical or safety device.");
  app_log_start();
  watchdog_start();
}

/* ------------------------------------------------------------------- RTOS hooks ---- */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  (void)xTask;
  taskDISABLE_INTERRUPTS();
  app_log_panic("STACK OVERFLOW - waiting for the watchdog reset. Task:");
  app_log_panic(pcTaskName);
  for (;;) {
  }
}

void vApplicationMallocFailedHook(void)
{
  app_log("FreeRTOS heap exhausted (free %u bytes)", (unsigned)xPortGetFreeHeapSize());
}

void app_assert_failed(const char *file, int line)
{
  (void)line;
  taskDISABLE_INTERRUPTS();
  app_log_panic("configASSERT failed - waiting for the watchdog reset. File:");
  app_log_panic(file);
  for (;;) {
  }
}
