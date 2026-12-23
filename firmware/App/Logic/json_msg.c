/* json_msg.c - see json_msg.h */
#include "json_msg.h"

#include <string.h>

#include "sha256.h"

/* ------------------------------------------------------------------ writer ---- */
static void put(jw_t *w, const char *s, size_t n)
{
  if (w->overflow || w->len + n >= w->cap) {   /* always keep room for the final NUL */
    w->overflow = 1;
    return;
  }
  memcpy(w->buf + w->len, s, n);
  w->len += n;
}

static void put_uint(jw_t *w, uint32_t v, int min_digits)
{
  char t[12];
  int i = (int)sizeof t;
  do {
    t[--i] = (char)('0' + v % 10u);
    v /= 10u;
    min_digits--;
  } while (v || min_digits > 0);
  put(w, t + i, sizeof t - (size_t)i);
}

static void key(jw_t *w, const char *k)
{
  if (w->fields++)
    put(w, ",", 1);
  put(w, "\"", 1);
  put(w, k, strlen(k));
  put(w, "\":", 2);
}

void jw_begin(jw_t *w, char *buf, size_t cap)
{
  memset(w, 0, sizeof *w);
  w->buf = buf;
  w->cap = cap;
  put(w, "{", 1);
}

void jw_uint(jw_t *w, const char *k, uint32_t v)
{
  key(w, k);
  put_uint(w, v, 1);
}

void jw_int(jw_t *w, const char *k, int32_t v)
{
  key(w, k);
  if (v < 0)
    put(w, "-", 1);
  put_uint(w, v < 0 ? 0u - (uint32_t)v : (uint32_t)v, 1);
}

void jw_fixed(jw_t *w, const char *k, float v, int decimals, int valid)
{
  static const uint32_t scale[] = {1, 10, 100, 1000, 10000};
  if (decimals < 0) decimals = 0;
  if (decimals > 4) decimals = 4;
  key(w, k);
  float a = v < 0.0f ? -v : v;
  if (!valid || !(a < 100000.0f)) {   /* also catches NaN */
    put(w, "null", 4);
    return;
  }
  uint32_t m = (uint32_t)((double)a * scale[decimals] + 0.5);
  if (v < 0.0f && m)
    put(w, "-", 1);
  put_uint(w, m / scale[decimals], 1);
  if (decimals) {
    put(w, ".", 1);
    put_uint(w, m % scale[decimals], decimals);
  }
}

void jw_bool(jw_t *w, const char *k, int v)
{
  key(w, k);
  put(w, v ? "true" : "false", v ? 4u : 5u);
}

void jw_str(jw_t *w, const char *k, const char *v)
{
  static const char hex[] = "0123456789abcdef";
  key(w, k);
  put(w, "\"", 1);
  for (; *v; v++) {
    unsigned char c = (unsigned char)*v;
    if (c == '"' || c == '\\') {
      char e[2] = {'\\', (char)c};
      put(w, e, 2);
    } else if (c < 0x20) {
      char e[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
      put(w, e, 6);
    } else {
      put(w, v, 1);
    }
  }
  put(w, "\"", 1);
}

size_t jw_end(jw_t *w)
{
  put(w, "}", 1);
  if (w->overflow)
    return 0;
  w->buf[w->len] = '\0';
  return w->len;
}

/* ------------------------------------------------------------------ parser ---- */
typedef struct {
  const char *p, *end;
} cur_t;

static void ws(cur_t *c)
{
  while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n'))
    c->p++;
}

static int eat(cur_t *c, char ch)
{
  ws(c);
  if (c->p >= c->end || *c->p != ch)
    return 0;
  c->p++;
  return 1;
}

static int string(cur_t *c, const char **s, size_t *n)
{
  if (!eat(c, '"'))
    return 0;
  *s = c->p;
  while (c->p < c->end && *c->p != '"') {
    if (*c->p == '\\' || (unsigned char)*c->p < 0x20)
      return 0;   /* escapes are never needed in a command: reject them */
    c->p++;
  }
  if (c->p >= c->end)
    return 0;
  *n = (size_t)(c->p - *s);
  c->p++;
  return 1;
}

static int digits(cur_t *c)
{
  int n = 0;
  while (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
    c->p++;
    n++;
  }
  return n;
}

static int number(cur_t *c)
{
  if (c->p < c->end && *c->p == '-')
    c->p++;
  const char *first = c->p;
  int n = digits(c);
  if (n == 0 || (n > 1 && *first == '0'))
    return 0;
  if (c->p < c->end && *c->p == '.') {
    c->p++;
    if (!digits(c))
      return 0;
  }
  if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
    c->p++;
    if (c->p < c->end && (*c->p == '+' || *c->p == '-'))
      c->p++;
    if (!digits(c))
      return 0;
  }
  return 1;
}

static int literal(cur_t *c, const char *s)
{
  size_t n = strlen(s);
  if ((size_t)(c->end - c->p) < n || memcmp(c->p, s, n) != 0)
    return 0;
  c->p += n;
  return 1;
}

int json_parse(const char *s, size_t len, jfield_t *f, int max_fields)
{
  cur_t c = {s, s + len};
  int n = 0;
  if (len > MSG_JSON_MAX || !eat(&c, '{'))
    return -1;
  ws(&c);
  if (c.p < c.end && *c.p == '}') {
    c.p++;
  } else {
    for (;;) {
      const char *k;
      size_t kn, vn;
      if (n >= max_fields || !string(&c, &k, &kn) || kn == 0 || kn > 32 || !eat(&c, ':'))
        return -1;
      for (int i = 0; i < n; i++)
        if (f[i].key_len == kn && memcmp(f[i].key, k, kn) == 0)
          return -1;
      jfield_t *o = &f[n++];
      o->key = k;
      o->key_len = (uint8_t)kn;
      ws(&c);
      if (c.p >= c.end)
        return -1;
      o->val = c.p;
      if (*c.p == '"') {
        o->type = J_STRING;
        if (!string(&c, &o->val, &vn))
          return -1;
      } else {
        if (literal(&c, "true") || literal(&c, "false"))
          o->type = J_BOOL;
        else if (literal(&c, "null"))
          o->type = J_NULL;
        else if (number(&c))
          o->type = J_NUMBER;
        else
          return -1;   /* also every nested object or array */
        vn = (size_t)(c.p - o->val);
      }
      o->val_len = (uint16_t)vn;
      if (eat(&c, ','))
        continue;
      if (eat(&c, '}'))
        break;
      return -1;
    }
  }
  ws(&c);
  return c.p == c.end ? n : -1;
}

const jfield_t *json_find(const jfield_t *f, int n, const char *k)
{
  size_t len = strlen(k);
  for (int i = 0; i < n; i++)
    if (f[i].key_len == len && memcmp(f[i].key, k, len) == 0)
      return &f[i];
  return NULL;
}

int json_u64(const jfield_t *f, uint64_t *out)
{
  if (!f || f->type != J_NUMBER || f->val_len > 16)
    return 0;
  uint64_t v = 0;
  for (unsigned i = 0; i < f->val_len; i++) {
    if (f->val[i] < '0' || f->val[i] > '9')
      return 0;
    v = v * 10u + (uint64_t)(f->val[i] - '0');
  }
  if (v > (1ull << 53))
    return 0;
  *out = v;
  return 1;
}

int json_float(const jfield_t *f, float *out)
{
  if (!f || f->type != J_NUMBER)
    return 0;
  const char *p = f->val, *end = p + f->val_len;
  int neg = *p == '-', frac = 0, exp = 0;
  double v = 0;
  if (neg)
    p++;
  for (; p < end && *p != 'e' && *p != 'E'; p++) {
    if (*p == '.') {
      frac = 1;
      continue;
    }
    if (v < 1e15) {
      v = v * 10.0 + (*p - '0');
      if (frac) exp--;
    } else if (!frac) {
      exp++;
    }
  }
  if (p < end) {
    int eneg = 0, e = 0;
    p++;
    if (*p == '+' || *p == '-')
      eneg = *p++ == '-';
    for (; p < end; p++)
      if (e < 1000) e = e * 10 + (*p - '0');
    exp += eneg ? -e : e;
  }
  if (exp > 40 || v == 0) {
    if (v != 0)
      return 0;
    exp = 0;
  }
  if (exp < -60) {
    v = 0;
    exp = 0;
  }
  for (; exp > 0; exp--) v *= 10.0;
  for (; exp < 0; exp++) v /= 10.0;
  if (v > 1e30)
    return 0;
  *out = (float)(neg ? -v : v);
  return 1;
}

int json_str_eq(const jfield_t *f, const char *s)
{
  return f && f->type == J_STRING && f->val_len == strlen(s) && memcmp(f->val, s, f->val_len) == 0;
}

/* ---------------------------------------------------------------- envelope ---- */
static void mac_hex(const uint8_t *k, size_t kn, const char *topic, size_t tn, const char *json, size_t jn, char hex[64])
{
  static const char hx[] = "0123456789abcdef";
  hmac_sha256_t h;
  uint8_t mac[SHA256_LEN];
  hmac_sha256_init(&h, k, kn);
  hmac_sha256_update(&h, topic, tn);
  hmac_sha256_update(&h, "\n", 1);
  hmac_sha256_update(&h, json, jn);
  hmac_sha256_final(&h, mac);
  for (unsigned i = 0; i < sizeof mac; i++) {
    hex[2 * i] = hx[mac[i] >> 4];
    hex[2 * i + 1] = hx[mac[i] & 15];
  }
}

size_t msg_sign(const uint8_t *k, size_t kn, const char *topic, char *buf, size_t json_len)
{
  buf[json_len] = '\n';
  mac_hex(k, kn, topic, strlen(topic), buf, json_len, buf + json_len + 1);
  buf[json_len + 1 + MSG_HMAC_HEX] = '\0';
  return json_len + 1 + MSG_HMAC_HEX;
}

size_t msg_verify(const uint8_t *k, size_t kn, const char *topic, size_t tn, const char *payload, size_t len)
{
  if (kn == 0 || len < 2u + 1u + MSG_HMAC_HEX || len > MSG_TOTAL_MAX)
    return 0;
  size_t jn = len - MSG_HMAC_HEX - 1u;
  if (payload[jn] != '\n' || memchr(payload, '\n', jn) != NULL)
    return 0;
  char hex[MSG_HMAC_HEX];
  mac_hex(k, kn, topic, tn, payload, jn, hex);
  unsigned diff = 0;   /* constant-time comparison */
  for (unsigned i = 0; i < MSG_HMAC_HEX; i++)
    diff |= (unsigned)(hex[i] ^ payload[jn + 1 + i]);
  return diff ? 0 : jn;
}
