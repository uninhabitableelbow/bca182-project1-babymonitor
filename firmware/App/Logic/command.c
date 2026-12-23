/* command.c - see command.h */
#include "command.h"

#include <string.h>

#include "json_msg.h"

#define TS_MIN 1735689600u   /* 2025-01-01: anything older is not a real clock */
#define TS_MAX 4102444799u   /* 2099-12-31, the last year the RTC can hold */

void limits_defaults(limits_t *l)
{
  l->temp_lo = 18.0f;
  l->temp_hi = 32.0f;
  l->rh_lo = 30.0f;
  l->rh_hi = 85.0f;
  l->cry_thr = 0.6f;
}

int limits_valid(const limits_t *l)
{
  return l->temp_lo >= -10.0f && l->temp_hi <= 60.0f && l->temp_hi - l->temp_lo >= 2.0f && l->rh_lo >= 0.0f &&
         l->rh_hi <= 100.0f && l->rh_hi - l->rh_lo >= 5.0f && l->cry_thr >= 0.05f && l->cry_thr <= 0.99f;
}

static int cid_ok(const jfield_t *f)
{
  if (!f || f->type != J_STRING || f->val_len == 0 || f->val_len > 32)
    return 0;
  for (unsigned i = 0; i < f->val_len; i++) {
    char c = f->val[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'))
      return 0;
  }
  return 1;
}

/* A timestamp may be written as an integer or as a float (the backend uses Python). */
static int get_ts(const jfield_t *f, uint32_t *ts)
{
  if (!f || f->type != J_NUMBER)
    return 0;
  jfield_t t = *f;
  const char *dot = memchr(f->val, '.', f->val_len);
  if (dot)
    t.val_len = (uint16_t)(dot - f->val);
  uint64_t v;
  if (!json_u64(&t, &v) || v > 0xFFFFFFFFu)
    return 0;
  *ts = (uint32_t)v;
  return 1;
}

int command_parse(const char *json, size_t len, const limits_t *current, command_t *out, const char **err)
{
  jfield_t f[J_MAX_FIELDS];
  uint64_t v;
  int n = json_parse(json, len, f, J_MAX_FIELDS);
  memset(out, 0, sizeof *out);
  *err = "";
  if (n < 0)
    return 0;
  const jfield_t *cid = json_find(f, n, "cid");
  if (!cid_ok(cid) || !json_u64(json_find(f, n, "n"), &out->n) || out->n == 0)
    return 0;
  memcpy(out->cid, cid->val, cid->val_len);

  if (!json_u64(json_find(f, n, "v"), &v) || v != 1) {
    *err = "bad version";
    return 1;
  }
  int has_ts = get_ts(json_find(f, n, "ts"), &out->ts);
  const jfield_t *cmd = json_find(f, n, "cmd");
  if (json_str_eq(cmd, "ack")) {
    out->kind = CMD_ACK;
  } else if (json_str_eq(cmd, "test")) {
    out->kind = CMD_TEST;
  } else if (json_str_eq(cmd, "mute")) {
    if (!json_u64(json_find(f, n, "seconds"), &v) || v > 3600) {
      *err = "seconds must be 0-3600";
      return 1;
    }
    out->seconds = (uint32_t)v;
    out->kind = CMD_MUTE;
  } else if (json_str_eq(cmd, "time")) {
    if (!has_ts || out->ts < TS_MIN || out->ts > TS_MAX) {
      *err = "bad ts";
      return 1;
    }
    out->kind = CMD_TIME;
  } else if (json_str_eq(cmd, "set_limits")) {
    static const char *const keys[] = {"temp_lo", "temp_hi", "rh_lo", "rh_hi", "cry_thr"};
    out->limits = *current;
    float *dst[] = {&out->limits.temp_lo, &out->limits.temp_hi, &out->limits.rh_lo, &out->limits.rh_hi,
                    &out->limits.cry_thr};
    int given = 0;
    for (int i = 0; i < 5; i++) {
      const jfield_t *x = json_find(f, n, keys[i]);
      if (!x)
        continue;
      if (!json_float(x, dst[i])) {
        *err = "limit is not a number";
        return 1;
      }
      given++;
    }
    if (!given || !limits_valid(&out->limits)) {
      *err = given ? "limits out of range" : "no limits given";
      return 1;
    }
    out->kind = CMD_SET_LIMITS;
  } else {
    *err = "unknown cmd";
  }
  return 1;
}

seq_check_t command_check_n(uint64_t last_n, const char *last_cid, const command_t *c)
{
  if (c->n > last_n)
    return SEQ_NEW;
  return (c->n == last_n && last_cid[0] && strncmp(last_cid, c->cid, 19) == 0) ? SEQ_DUPLICATE : SEQ_REPLAY;
}
