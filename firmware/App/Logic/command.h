/* command.h - checks a cmd message from the backend after its HMAC was verified (docs/contract.md). */
#ifndef COMMAND_H
#define COMMAND_H

#include <stddef.h>
#include <stdint.h>

#include "alert_limits.h"

typedef enum { CMD_INVALID = 0, CMD_ACK, CMD_MUTE, CMD_TEST, CMD_SET_LIMITS, CMD_TIME } cmd_kind_t;

typedef struct {
  char cid[33];
  uint64_t n;
  uint32_t ts;            /* "ts" of the message, 0 if missing */
  cmd_kind_t kind;
  uint32_t seconds;       /* mute */
  limits_t limits;        /* set_limits: the current limits with the given fields replaced */
} command_t;

/* Returns 1 if the message has a usable cid and n (so it can be answered), else 0 (drop it).
 * *err is "" when the command is valid, otherwise a short reason for cmd_ack. */
int command_parse(const char *json, size_t len, const limits_t *current, command_t *out, const char **err);

typedef enum { SEQ_NEW = 0, SEQ_DUPLICATE, SEQ_REPLAY } seq_check_t;
/* n must be greater than the stored n. The same n with the same cid (first 19 characters, as kept in flash)
 * is a repeated delivery (QoS 1). */
seq_check_t command_check_n(uint64_t last_n, const char *last_cid, const command_t *c);

#endif
