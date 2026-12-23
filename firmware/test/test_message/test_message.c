/* JSON writer/parser, signed envelope, command validation and replay check. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "command.h"
#include "json_msg.h"

void setUp(void) {}
void tearDown(void) {}

static const uint8_t KEY[32] = {1, 2, 3, 4};
#define TOPIC "bca182/p1/babymon-01/cmd"

static void test_writer(void)
{
  char b[MSG_TOTAL_MAX + 1];
  jw_t w;
  jw_begin(&w, b, sizeof b);
  jw_uint(&w, "v", 1);
  jw_fixed(&w, "temp_c", 29.44f, 1, 1);
  jw_fixed(&w, "neg", -0.96f, 1, 1);
  jw_fixed(&w, "zero", -0.01f, 1, 1);
  jw_fixed(&w, "bad", 5.0f, 1, 0);
  jw_fixed(&w, "nan", NAN, 1, 1);
  jw_fixed(&w, "carry", 0.999f, 2, 1);
  jw_int(&w, "rssi", -60);
  jw_int(&w, "min", INT32_MIN);
  jw_bool(&w, "moved", 0);
  jw_str(&w, "s", "a\"b\\c\n");
  size_t n = jw_end(&w);
  TEST_ASSERT_EQUAL_STRING("{\"v\":1,\"temp_c\":29.4,\"neg\":-1.0,\"zero\":0.0,\"bad\":null,\"nan\":null,\"carry\":1.00,"
                           "\"rssi\":-60,\"min\":-2147483648,\"moved\":false,\"s\":\"a\\\"b\\\\c\\u000a\"}", b);
  TEST_ASSERT_EQUAL_size_t(strlen(b), n);
}

static void test_writer_overflow(void)
{
  char b[20];
  jw_t w;
  jw_begin(&w, b, sizeof b);
  jw_str(&w, "key", "far too long for it");
  TEST_ASSERT_EQUAL_size_t(0, jw_end(&w));
}

static void test_parser(void)
{
  jfield_t f[J_MAX_FIELDS];
  const char *ok = " { \"a\" : 1.5e1 , \"b\":\"x\", \"c\":null,\"d\":true } ";
  TEST_ASSERT_EQUAL_INT(4, json_parse(ok, strlen(ok), f, J_MAX_FIELDS));
  float v;
  TEST_ASSERT_TRUE(json_float(json_find(f, 4, "a"), &v));
  TEST_ASSERT_EQUAL_FLOAT(15.0f, v);
  TEST_ASSERT_TRUE(json_str_eq(json_find(f, 4, "b"), "x"));
  TEST_ASSERT_NULL(json_find(f, 4, "z"));
  TEST_ASSERT_EQUAL_INT(0, json_parse("{}", 2, f, J_MAX_FIELDS));
  static const char *const bad[] = {"", "{", "[]", "{\"a\":1", "{\"a\":1,}", "{\"a\":{}}", "{\"a\":[1]}", "{\"a\":01}",
                                    "{\"a\":1}x", "{\"a\":1,\"a\":2}", "{\"a\":\"\\n\"}", "{\"a\":\"x}", "{a:1}",
                                    "{\"a\":nul}", "{\"a\":-}", "{\"a\":1.}", "{\"a\" 1}", "{\"\":1}", "{\"a\":"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    TEST_ASSERT_EQUAL_INT_MESSAGE(-1, json_parse(bad[i], strlen(bad[i]), f, J_MAX_FIELDS), bad[i]);
}

static void test_float_values(void)
{
  static const struct { const char *s; float v; int ok; } c[] = {
    {"{\"a\":-12.25}", -12.25f, 1}, {"{\"a\":0}", 0, 1}, {"{\"a\":1e400}", 0, 0}, {"{\"a\":1e-400}", 0, 1},
    {"{\"a\":0.123456789012345678901}", 0.12345679f, 1}};
  for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
    jfield_t f[2];
    float v = 99;
    TEST_ASSERT_EQUAL_INT(1, json_parse(c[i].s, strlen(c[i].s), f, 2));
    TEST_ASSERT_EQUAL_INT_MESSAGE(c[i].ok, json_float(f, &v), c[i].s);
    if (c[i].ok) TEST_ASSERT_FLOAT_WITHIN(1e-6f, c[i].v, v);
  }
}

static void test_envelope(void)
{
  char b[MSG_TOTAL_MAX + 1];
  strcpy(b, "{\"v\":1}");
  size_t jn = strlen(b), n = msg_sign(KEY, 32, TOPIC, b, jn);
  TEST_ASSERT_EQUAL_size_t(jn + 65, n);
  /* expected value computed with Python hmac */
  TEST_ASSERT_EQUAL_STRING("34849c595358f754c5e62393c15266e9429887ee1a49ba25f93f09f7f8957dd1", b + jn + 1);
  TEST_ASSERT_EQUAL_size_t(jn, msg_verify(KEY, 32, TOPIC, strlen(TOPIC), b, n));
  TEST_ASSERT_EQUAL_size_t(0, msg_verify((const uint8_t *)"wrong", 5, TOPIC, strlen(TOPIC), b, n));
  TEST_ASSERT_EQUAL_size_t(0, msg_verify(KEY, 0, TOPIC, strlen(TOPIC), b, n));
  TEST_ASSERT_EQUAL_size_t(0, msg_verify(KEY, 32, "other", 5, b, n));
  TEST_ASSERT_EQUAL_size_t(0, msg_verify(KEY, 32, TOPIC, strlen(TOPIC), b, n - 1));
  TEST_ASSERT_EQUAL_size_t(0, msg_verify(KEY, 32, TOPIC, strlen(TOPIC), b, jn));
  for (size_t i = 0; i < n; i++) {   /* every changed byte must be noticed */
    b[i] ^= 1;
    TEST_ASSERT_EQUAL_size_t(0, msg_verify(KEY, 32, TOPIC, strlen(TOPIC), b, n));
    b[i] ^= 1;
  }
}

static limits_t cur;
static command_t cmd;
static const char *err;
static int parse(const char *s) { limits_defaults(&cur); return command_parse(s, strlen(s), &cur, &cmd, &err); }

static void test_commands(void)
{
  TEST_ASSERT_TRUE(parse("{\"v\":1,\"cid\":\"c1a2\",\"n\":45,\"ts\":1766450000,\"cmd\":\"ack\"}"));
  TEST_ASSERT_EQUAL_STRING("", err);
  TEST_ASSERT_EQUAL_INT(CMD_ACK, cmd.kind);
  TEST_ASSERT_EQUAL_STRING("c1a2", cmd.cid);
  TEST_ASSERT_TRUE(cmd.n == 45);
  TEST_ASSERT_TRUE(parse("{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"mute\",\"seconds\":300}"));
  TEST_ASSERT_EQUAL_INT(CMD_MUTE, cmd.kind);
  TEST_ASSERT_EQUAL_UINT32(300, cmd.seconds);
  TEST_ASSERT_TRUE(parse("{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"time\",\"ts\":1766450000.75}"));
  TEST_ASSERT_EQUAL_INT(CMD_TIME, cmd.kind);
  TEST_ASSERT_EQUAL_UINT32(1766450000, cmd.ts);
  TEST_ASSERT_TRUE(parse("{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"set_limits\",\"temp_hi\":30.5,\"cry_thr\":0.7}"));
  TEST_ASSERT_EQUAL_INT(CMD_SET_LIMITS, cmd.kind);
  TEST_ASSERT_EQUAL_FLOAT(30.5f, cmd.limits.temp_hi);
  TEST_ASSERT_EQUAL_FLOAT(0.7f, cmd.limits.cry_thr);
  TEST_ASSERT_EQUAL_FLOAT(cur.temp_lo, cmd.limits.temp_lo);   /* not given: unchanged */
}

static void test_bad_commands(void)
{
  static const char *const answered[] = {
    "{\"v\":2,\"cid\":\"a\",\"n\":1,\"cmd\":\"ack\"}", "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"reboot\"}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1}", "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"mute\",\"seconds\":3601}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"mute\"}", "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"mute\",\"seconds\":-1}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"time\",\"ts\":5}", "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"time\"}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"set_limits\"}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"set_limits\",\"temp_hi\":\"hot\"}",
    "{\"v\":1,\"cid\":\"a\",\"n\":1,\"cmd\":\"set_limits\",\"temp_hi\":1}"};
  for (size_t i = 0; i < sizeof answered / sizeof answered[0]; i++) {
    TEST_ASSERT_TRUE_MESSAGE(parse(answered[i]), answered[i]);
    TEST_ASSERT_TRUE_MESSAGE(err[0] != 0, answered[i]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(CMD_INVALID, cmd.kind, answered[i]);
  }
  TEST_ASSERT_FALSE(parse("not json"));
  TEST_ASSERT_FALSE(parse("{\"v\":1,\"n\":1,\"cmd\":\"ack\"}"));
  TEST_ASSERT_FALSE(parse("{\"v\":1,\"cid\":\"a b\",\"n\":1,\"cmd\":\"ack\"}"));
  TEST_ASSERT_FALSE(parse("{\"v\":1,\"cid\":\"a\",\"n\":0,\"cmd\":\"ack\"}"));
  TEST_ASSERT_FALSE(parse("{\"v\":1,\"cid\":\"a\",\"n\":1.5,\"cmd\":\"ack\"}"));
}

static void test_replay(void)
{
  command_t c = {.cid = "c2", .n = 10};
  TEST_ASSERT_EQUAL_INT(SEQ_NEW, command_check_n(9, "c1", &c));
  TEST_ASSERT_EQUAL_INT(SEQ_DUPLICATE, command_check_n(10, "c2", &c));
  TEST_ASSERT_EQUAL_INT(SEQ_REPLAY, command_check_n(10, "c1", &c));
  TEST_ASSERT_EQUAL_INT(SEQ_REPLAY, command_check_n(10, "", &c));
  TEST_ASSERT_EQUAL_INT(SEQ_REPLAY, command_check_n(11, "c2", &c));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_writer);
  RUN_TEST(test_writer_overflow);
  RUN_TEST(test_parser);
  RUN_TEST(test_float_values);
  RUN_TEST(test_envelope);
  RUN_TEST(test_commands);
  RUN_TEST(test_bad_commands);
  RUN_TEST(test_replay);
  return UNITY_END();
}
