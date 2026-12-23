/*
 * flashlog.h - event log and offline queue in one ring of NOR flash sectors (tests: test/test_storage).
 * 32-byte records. A record that the backend must get stays "pending" until flashlog_mark_sent()
 * programs its last byte from 0xFF to 0x00 (NOR flash can clear bits without an erase), so the queue
 * survives resets and power loss. When the ring is full the oldest sector is erased.
 */
#ifndef FLASHLOG_H
#define FLASHLOG_H

#include <stddef.h>
#include <stdint.h>

#define FLASH_SECTOR 4096u

typedef struct {   /* all return 1 on success */
  int (*read)(uint32_t addr, void *buf, size_t len);
  int (*write)(uint32_t addr, const void *buf, size_t len);   /* never crosses a 256-byte page */
  int (*erase)(uint32_t addr);
} flash_ops_t;

typedef struct __attribute__((packed)) {
  uint16_t magic;
  uint8_t type;          /* ev_type_t */
  uint8_t clock_set;     /* 1 = unix_s is real UTC */
  uint32_t seq;          /* record number, increases across resets */
  uint32_t unix_s;
  uint32_t uptime_ms;
  uint32_t boot, evn;    /* event id "boot-evn" */
  float value;
  uint16_t crc;          /* CRC-16/CCITT of the bytes before it */
  uint8_t pad;
  uint8_t sent;          /* 0xFF pending, 0x00 sent or local-only */
} logrec_t;

typedef struct {
  const flash_ops_t *ops;
  uint32_t start, sectors;
  uint32_t head;         /* record index for the next append */
  uint32_t tail;         /* no pending record between the oldest one and this index */
  uint32_t next_seq;
  uint32_t pending, lost;   /* waiting / overwritten before they were sent */
} flashlog_t;

int flashlog_mount(flashlog_t *f, const flash_ops_t *ops, uint32_t start, uint32_t sectors);
/* Fills magic, seq and crc. pending = 1 queues the record for the backend. */
int flashlog_append(flashlog_t *f, logrec_t *r, int pending);
/* Oldest pending record. Returns 1 and its index, or 0 if there is none (or the flash failed). */
int flashlog_next_pending(flashlog_t *f, logrec_t *r, uint32_t *index);
int flashlog_mark_sent(flashlog_t *f, uint32_t index);
/* back = 0 is the newest record. Returns 0 when there is no such record. */
int flashlog_get_back(const flashlog_t *f, uint32_t back, logrec_t *r);
int flashlog_erase_all(flashlog_t *f);
uint32_t flashlog_capacity(const flashlog_t *f);
uint16_t crc16_ccitt(const void *data, size_t n);
void logrec_finish(logrec_t *r, uint32_t seq, int pending);   /* also used by the RAM fallback */

#endif
