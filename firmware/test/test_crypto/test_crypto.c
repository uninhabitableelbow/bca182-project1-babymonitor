/* SHA-256 (FIPS 180-4 examples) and HMAC-SHA256 (all RFC 4231 test cases). */
#include <string.h>
#include <unity.h>

#include "sha256.h"

void setUp(void) {}
void tearDown(void) {}

static void check_hex(const char *want, const uint8_t *got, size_t n)
{
  char hex[65] = {0};
  for (size_t i = 0; i < n; i++) {
    hex[2 * i] = "0123456789abcdef"[got[i] >> 4];
    hex[2 * i + 1] = "0123456789abcdef"[got[i] & 15];
  }
  TEST_ASSERT_EQUAL_STRING(want, hex);
}

static void hmac(const uint8_t *k, size_t kn, const void *d, size_t dn, const char *want, size_t out_len)
{
  uint8_t mac[32];
  hmac_sha256_t h;
  hmac_sha256_init(&h, k, kn);
  for (size_t i = 0; i < dn; i++)   /* byte by byte: also tests the buffering */
    hmac_sha256_update(&h, (const uint8_t *)d + i, 1);
  hmac_sha256_final(&h, mac);
  check_hex(want, mac, out_len);
}

static void test_sha256(void)
{
  uint8_t d[32];
  sha256_t s;
  sha256_init(&s);
  sha256_final(&s, d);
  check_hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", d, 32);
  sha256_init(&s);
  sha256_update(&s, "abc", 3);
  sha256_final(&s, d);
  check_hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", d, 32);
  const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  sha256_init(&s);
  sha256_update(&s, two, strlen(two));
  sha256_final(&s, d);
  check_hex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", d, 32);
}

static void test_rfc4231(void)
{
  uint8_t k[131], d[50];
  memset(k, 0x0b, 20);
  hmac(k, 20, "Hi There", 8, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", 32);
  hmac((const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28,
       "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", 32);
  memset(k, 0xaa, 20);
  memset(d, 0xdd, 50);
  hmac(k, 20, d, 50, "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", 32);
  for (int i = 0; i < 25; i++) k[i] = (uint8_t)(i + 1);
  memset(d, 0xcd, 50);
  hmac(k, 25, d, 50, "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b", 32);
  memset(k, 0x0c, 20);
  hmac(k, 20, "Test With Truncation", 20, "a3b6167473100ee06e0c796c2955552b", 16);
  memset(k, 0xaa, 131);
  const char *t6 = "Test Using Larger Than Block-Size Key - Hash Key First";
  hmac(k, 131, t6, strlen(t6), "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", 32);
  const char *t7 = "This is a test using a larger than block-size key and a larger than block-size data. "
                   "The key needs to be hashed before being used by the HMAC algorithm.";
  hmac(k, 131, t7, strlen(t7), "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2", 32);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_sha256);
  RUN_TEST(test_rfc4231);
  return UNITY_END();
}
