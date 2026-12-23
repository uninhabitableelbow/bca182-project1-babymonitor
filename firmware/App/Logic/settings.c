#include "settings.h"

#include <string.h>

#define MAGIC 0x5E771E57u
#define SLOTS (2u * FLASH_SECTOR / 64u)

typedef struct {   /* ordered so that there is no padding */
  uint64_t last_n;
  uint32_t magic, seq, boot;
  char last_cid[20];
  float lim[5];
  uint16_t spare, crc;
} rec_t;
_Static_assert(sizeof(rec_t) == 64, "settings record must be 64 bytes");

static int valid(const rec_t *r) { return r->magic == MAGIC && r->crc == crc16_ccitt(r, offsetof(rec_t, crc)); }

int settings_load(settings_store_t *st, const flash_ops_t *ops, uint32_t start, settings_t *s)
{
  rec_t r;
  st->ops = ops;
  st->start = start;
  st->slot = 0;
  st->seq = 0;
  for (uint32_t i = 0; i < SLOTS; i++) {
    if (!ops->read(start + i * 64u, &r, sizeof r))
      return 0;
    if (!valid(&r) || r.seq <= st->seq)
      continue;
    st->seq = r.seq;
    st->slot = (i + 1u) % SLOTS;
    s->boot = r.boot;
    s->last_n = r.last_n;
    memcpy(s->last_cid, r.last_cid, sizeof s->last_cid);
    s->last_cid[sizeof s->last_cid - 1] = '\0';
    limits_t l;
    memcpy(&l, r.lim, sizeof l);
    if (limits_valid(&l))
      s->limits = l;
  }
  return 1;
}

int settings_save(settings_store_t *st, const settings_t *s)
{
  rec_t r, check;
  memset(&r, 0, sizeof r);
  r.magic = MAGIC;
  r.seq = st->seq + 1u;
  r.boot = s->boot;
  r.last_n = s->last_n;
  memcpy(r.last_cid, s->last_cid, sizeof r.last_cid);
  memcpy(r.lim, &s->limits, sizeof r.lim);
  r.crc = crc16_ccitt(&r, offsetof(rec_t, crc));
  /* A slot damaged by a power loss fails the read-back: try the next one. */
  for (int tries = 0; tries < 3; tries++) {
    uint32_t a = st->start + st->slot * 64u;
    if (a % FLASH_SECTOR == 0 && !st->ops->erase(a))
      return 0;
    st->slot = (st->slot + 1u) % SLOTS;
    if (st->ops->write(a, &r, sizeof r) && st->ops->read(a, &check, sizeof check) &&
        memcmp(&check, &r, sizeof r) == 0) {
      st->seq++;
      return 1;
    }
  }
  return 0;
}
