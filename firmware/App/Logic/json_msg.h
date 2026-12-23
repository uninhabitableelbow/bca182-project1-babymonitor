/*
 * json_msg.h - the small part of JSON that docs/contract.md needs:
 *   writer: one flat object, bounded buffer, no float printf (no hidden malloc);
 *   parser: one flat object, strict (no nesting, no duplicate keys, no escapes in strings);
 *   envelope: json + "\n" + hex(HMAC-SHA256(key, topic + "\n" + json)).
 */
#ifndef JSON_MSG_H
#define JSON_MSG_H

#include <stddef.h>
#include <stdint.h>

#define MSG_JSON_MAX   512u
#define MSG_HMAC_HEX   64u
#define MSG_TOTAL_MAX  (MSG_JSON_MAX + 1u + MSG_HMAC_HEX)

/* ---- writer ---- */
typedef struct {
  char *buf;
  size_t cap, len;
  int overflow, fields;
} jw_t;

void jw_begin(jw_t *w, char *buf, size_t cap);
void jw_uint(jw_t *w, const char *key, uint32_t v);
void jw_int(jw_t *w, const char *key, int32_t v);
/* decimals 0..4; writes null when valid == 0 or the value is not finite / too large */
void jw_fixed(jw_t *w, const char *key, float v, int decimals, int valid);
void jw_bool(jw_t *w, const char *key, int v);
void jw_str(jw_t *w, const char *key, const char *v);   /* escapes " \ and control characters */
/* Closes the object. Returns the length, or 0 if it did not fit. */
size_t jw_end(jw_t *w);

/* ---- parser ---- */
typedef enum { J_STRING, J_NUMBER, J_BOOL, J_NULL } jtype_t;
typedef struct {
  const char *key, *val;      /* point into the input; strings without their quotes */
  uint8_t key_len;
  uint8_t type;               /* jtype_t */
  uint16_t val_len;
} jfield_t;
#define J_MAX_FIELDS 16

/* Returns the number of fields, or -1 if the text is not one valid flat object. */
int json_parse(const char *s, size_t len, jfield_t *f, int max_fields);
const jfield_t *json_find(const jfield_t *f, int n, const char *key);
/* All return 1 on success. json_u64 accepts plain non-negative integers up to 2^53. */
int json_u64(const jfield_t *f, uint64_t *out);
int json_float(const jfield_t *f, float *out);
int json_str_eq(const jfield_t *f, const char *s);

/* ---- signed envelope ---- */
/* buf holds json (json_len bytes) and has room for 1 + 64 more plus a NUL. Returns the total length. */
size_t msg_sign(const uint8_t *key, size_t key_len, const char *topic, char *buf, size_t json_len);
/* Returns the JSON length if the signature is right, 0 otherwise. topic is not NUL terminated. */
size_t msg_verify(const uint8_t *key, size_t key_len, const char *topic, size_t topic_len, const char *payload,
                  size_t len);

#endif
