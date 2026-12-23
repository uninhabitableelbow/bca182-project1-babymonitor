/* events.h - event types: the names in docs/contract.md, then types that stay in the board's own log. */
#ifndef EVENTS_H
#define EVENTS_H

#include <stdint.h>

typedef enum {
  EV_NONE = 0,
  /* sent to the backend (contract names) */
  EV_CRY_START, EV_CRY_END, EV_TEMP_HIGH, EV_TEMP_LOW, EV_HUM_HIGH, EV_HUM_LOW, EV_DARK, EV_LIGHT, EV_MOVED,
  EV_SENSOR_FAULT, EV_SENSOR_OK, EV_ACK_LOCAL, EV_BOOT, EV_TEST,
  EV_LAST_REMOTE = EV_TEST,
  /* local log only */
  EV_NET_UP, EV_NET_DOWN, EV_MUTE, EV_COMMAND, EV_FAULT_INJECT, EV_CLOCK_SET, EV_LIMITS,
  EV_COUNT
} ev_type_t;

const char *ev_name(uint8_t type);
static inline int ev_is_remote(uint8_t type) { return type > EV_NONE && type <= EV_LAST_REMOTE; }

/* Contract "faults" bits (docs/contract.md). */
#define FLT_AHT      (1u << 0)
#define FLT_ALS      (1u << 1)
#define FLT_IMU      (1u << 2)
#define FLT_MIC      (1u << 3)
#define FLT_FLASH    (1u << 4)
#define FLT_CLOCK    (1u << 5)
#define FLT_OVERRUN  (1u << 6)
#define FLT_BITS     7
/* The bits that put the device in the fault state and create sensor_fault / sensor_ok events.
 * "Clock not set" is only reported: it does not make any reading wrong. */
#define FLT_SERIOUS  (FLT_AHT | FLT_ALS | FLT_IMU | FLT_MIC | FLT_FLASH | FLT_OVERRUN)

#endif
