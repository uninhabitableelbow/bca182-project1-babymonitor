/* newlib_lock.c - malloc is used by newlib-nano's float printf from several tasks: make it task-safe.
 * (errno and printf buffers are per task through configUSE_NEWLIB_REENTRANT.) */
#include <reent.h>

#include "FreeRTOS.h"
#include "task.h"

void __malloc_lock(struct _reent *r)
{
  (void)r;
  if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    vTaskSuspendAll();
}

void __malloc_unlock(struct _reent *r)
{
  (void)r;
  if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    xTaskResumeAll();
}
