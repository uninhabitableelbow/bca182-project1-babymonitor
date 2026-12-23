#include "flashlog.h"

#include <string.h>

#define MAGIC   0xBAB1u
#define PER_SEC (FLASH_SECTOR / (uint32_t)sizeof(logrec_t))

_Static_assert(sizeof(logrec_t) == 32, "record must be 32 bytes");

uint16_t crc16_ccitt(const void *data, size_t n)
{
  const uint8_t *p = data;
  uint16_t crc = 0xFFFF;
  while (n--) {
    crc ^= (uint16_t)(*p++ << 8);
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

void logrec_finish(logrec_t *r, uint32_t seq, int pending)
{
  r->magic = MAGIC;
  r->seq = seq;
  r->crc = crc16_ccitt(r, offsetof(logrec_t, crc));
  r->pad = 0xFF;
  r->sent = pending ? 0xFF : 0x00;
}

static int valid(const logrec_t *r) { return r->magic == MAGIC && r->crc == crc16_ccitt(r, offsetof(logrec_t, crc)); }

static int blank(const logrec_t *r)
{
  const uint8_t *p = (const uint8_t *)r;
  for (size_t i = 0; i < sizeof *r; i++)
    if (p[i] != 0xFF)
      return 0;
  return 1;
}

uint32_t flashlog_capacity(const flashlog_t *f) { return f->sectors * PER_SEC; }
static uint32_t addr_of(const flashlog_t *f, uint32_t i) { return f->start + i * (uint32_t)sizeof(logrec_t); }
static uint32_t next(const flashlog_t *f, uint32_t i) { return i + 1u >= flashlog_capacity(f) ? 0u : i + 1u; }
static int get(const flashlog_t *f, uint32_t i, logrec_t *r) { return f->ops->read(addr_of(f, i), r, sizeof *r); }

int flashlog_mount(flashlog_t *f, const flash_ops_t *ops, uint32_t start, uint32_t sectors)
{
  logrec_t r;
  uint32_t best = 0, best_seq = 0, oldest = 0, oldest_seq = 0, cap;
  memset(f, 0, sizeof *f);
  f->ops = ops;
  f->start = start;
  f->sectors = sectors;
  cap = flashlog_capacity(f);
  for (uint32_t i = 0; i < cap; i++) {   /* a full scan also counts the pending records */
    if (!get(f, i, &r))
      return 0;
    if (!valid(&r))
      continue;
    if (r.seq >= best_seq) {
      best_seq = r.seq;
      best = i;
    }
    if (r.sent == 0xFF && (f->pending++ == 0 || r.seq < oldest_seq)) {
      oldest_seq = r.seq;
      oldest = i;
    }
  }
  f->next_seq = best_seq + 1u;
  if (best_seq == 0)
    return 1;   /* empty or foreign region: start at sector 0, which append() erases */
  f->head = next(f, best);
  /* A write cut off by a power loss leaves a slot that is neither valid nor blank: skip to a blank one
   * or to the next sector start. */
  while (f->head % PER_SEC != 0) {
    if (!get(f, f->head, &r))
      return 0;
    if (blank(&r))
      break;
    f->head = next(f, f->head);
  }
  /* Exactly the oldest pending record: a second search through the ring would take 0.7 s on the board. */
  f->tail = f->pending ? oldest : f->head;
  return 1;
}

int flashlog_append(flashlog_t *f, logrec_t *r, int pending)
{
  logrec_t check;
  if (f->head % PER_SEC == 0) {
    uint32_t sec = f->head / PER_SEC;
    uint32_t gone = 0;
    for (uint32_t i = 0; i < PER_SEC && f->pending; i++)
      if (get(f, f->head + i, &check) && valid(&check) && check.sent == 0xFF)
        gone++;
    if (!f->ops->erase(addr_of(f, f->head)))
      return 0;
    f->pending -= gone;
    f->lost += gone;
    if (f->tail / PER_SEC == sec)
      f->tail = f->pending ? (sec + 1u) % f->sectors * PER_SEC : f->head;
  }
  logrec_finish(r, f->next_seq, pending);
  uint32_t at = f->head;
  if (!f->ops->write(addr_of(f, at), r, sizeof *r) || !get(f, at, &check) || memcmp(&check, r, sizeof check) != 0) {
    f->head = next(f, at);   /* leave the bad slot behind */
    return 0;
  }
  f->next_seq++;
  f->head = next(f, at);
  if (pending)
    f->pending++;
  return 1;
}

int flashlog_next_pending(flashlog_t *f, logrec_t *r, uint32_t *index)
{
  uint32_t cap = flashlog_capacity(f);
  if (f->pending == 0) {
    f->tail = f->head;
    return 0;
  }
  for (uint32_t n = 0; n < cap; n++) {
    if (!get(f, f->tail, r))
      return 0;
    if (valid(r) && r->sent == 0xFF) {
      *index = f->tail;
      return 1;
    }
    f->tail = next(f, f->tail);
  }
  f->pending = 0;   /* the counter was wrong: nothing is pending */
  return 0;
}

int flashlog_mark_sent(flashlog_t *f, uint32_t index)
{
  logrec_t r;
  const uint8_t zero = 0;
  if (!get(f, index, &r) || !valid(&r) || r.sent != 0xFF)
    return 0;
  if (!f->ops->write(addr_of(f, index) + offsetof(logrec_t, sent), &zero, 1))
    return 0;
  if (f->pending)
    f->pending--;
  return 1;
}

int flashlog_get_back(const flashlog_t *f, uint32_t back, logrec_t *r)
{
  uint32_t cap = flashlog_capacity(f), i = f->head, unused = 0;
  for (uint32_t n = 0; n < cap && unused < PER_SEC; n++) {   /* a whole sector without records: the end */
    i = i ? i - 1u : cap - 1u;
    if (!get(f, i, r))
      return 0;
    if (!valid(r)) {
      unused++;
      continue;
    }
    unused = 0;
    if (back-- == 0)
      return 1;
  }
  return 0;
}

int flashlog_erase_all(flashlog_t *f)
{
  int ok = 1;
  for (uint32_t s = 0; s < f->sectors && ok; s++)
    ok = f->ops->erase(f->start + s * FLASH_SECTOR);
  f->head = f->tail = 0;
  f->pending = 0;
  return ok;
}
