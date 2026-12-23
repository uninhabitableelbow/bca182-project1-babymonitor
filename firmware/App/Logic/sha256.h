/* sha256.h - SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104). Portable C, no allocation. */
#ifndef SHA256_H
#define SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_LEN 32u

typedef struct {
  uint32_t h[8];
  uint64_t bytes;
  uint8_t block[64];
} sha256_t;

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *data, size_t len);
void sha256_final(sha256_t *s, uint8_t out[SHA256_LEN]);

typedef struct {
  sha256_t inner;
  uint8_t opad[64];
} hmac_sha256_t;

void hmac_sha256_init(hmac_sha256_t *h, const uint8_t *key, size_t key_len);
void hmac_sha256_update(hmac_sha256_t *h, const void *data, size_t len);
void hmac_sha256_final(hmac_sha256_t *h, uint8_t out[SHA256_LEN]);

#endif
