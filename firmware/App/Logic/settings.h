/*
 * settings.h - values that must survive a reset: boot counter, last command number and alert limits.
 * 64-byte records appended to two flash sectors in turn; the newest valid record wins, so a power loss
 * while writing keeps the previous values.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include "flashlog.h"
#include "alert_limits.h"

typedef struct {
  uint32_t boot;
  uint64_t last_n;
  char last_cid[20];   /* only the start of the cid is kept: it is only used to spot a repeated delivery */
  limits_t limits;
} settings_t;

typedef struct {
  const flash_ops_t *ops;
  uint32_t start, slot, seq;
} settings_store_t;

/* Loads the newest record; *s keeps its defaults when there is none. Returns 0 only on a flash error. */
int settings_load(settings_store_t *st, const flash_ops_t *ops, uint32_t start, settings_t *s);
int settings_save(settings_store_t *st, const settings_t *s);

#endif
