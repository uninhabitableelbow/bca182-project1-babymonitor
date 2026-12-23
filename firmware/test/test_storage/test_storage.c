/* Offline event queue and settings on a simulated NOR flash (writes can only clear bits, erase sets a sector). */
#include <string.h>
#include <unity.h>

#include "events.h"
#include "flashlog.h"
#include "settings.h"

#define SECTORS 4u
#define PER_SEC 128u
static uint8_t mem[SECTORS * FLASH_SECTOR];
static int fail_writes, cut_after;   /* cut_after > 0: a write stops after that many bytes (power loss) */

static uint32_t reads;
static int rd(uint32_t a, void *b, size_t n)
{
  reads++;
  if (a + n > sizeof mem) return 0;
  memcpy(b, mem + a, n);
  return 1;
}
static int wr(uint32_t a, const void *b, size_t n)
{
  TEST_ASSERT_TRUE(a % 256u + n <= 256u);   /* the real chip wraps inside a page */
  if (fail_writes) return 0;
  for (size_t i = 0; i < n; i++) {
    if (cut_after && (int)i >= cut_after) {   /* the power is gone: nothing works until the "reset" */
      fail_writes = 1;
      return 0;
    }
    mem[a + i] &= ((const uint8_t *)b)[i];
  }
  return 1;
}
static int er(uint32_t a)
{
  TEST_ASSERT_EQUAL_UINT32(0, a % FLASH_SECTOR);
  memset(mem + a, 0xFF, FLASH_SECTOR);
  return 1;
}
static const flash_ops_t ops = {rd, wr, er};
static flashlog_t f;

void setUp(void)
{
  memset(mem, 0xA5, sizeof mem);   /* foreign data, as on a used chip */
  fail_writes = cut_after = 0;
}
void tearDown(void) {}

static int add(uint32_t evn, int pending)
{
  logrec_t r = {0};
  r.type = EV_CRY_START;
  r.boot = 1;
  r.evn = evn;
  return flashlog_append(&f, &r, pending);
}

static void test_queue_order_and_remount(void)
{
  logrec_t r;
  uint32_t i;
  TEST_ASSERT_TRUE(flashlog_mount(&f, &ops, 0, SECTORS));
  TEST_ASSERT_FALSE(flashlog_next_pending(&f, &r, &i));
  for (uint32_t k = 1; k <= 300; k++)
    TEST_ASSERT_TRUE(add(k, k % 3 != 0));   /* every third record is local only */
  TEST_ASSERT_EQUAL_UINT32(200, f.pending);
  for (uint32_t k = 1; k <= 10; k++) {
    if (k % 3 == 0) continue;
    TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
    TEST_ASSERT_EQUAL_UINT32(k, r.evn);
    TEST_ASSERT_TRUE(flashlog_mark_sent(&f, i));
  }
  /* reset */
  TEST_ASSERT_TRUE(flashlog_mount(&f, &ops, 0, SECTORS));
  TEST_ASSERT_EQUAL_UINT32(193, f.pending);
  TEST_ASSERT_EQUAL_UINT32(301, f.next_seq);
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(11, r.evn);
  TEST_ASSERT_TRUE(flashlog_get_back(&f, 0, &r));
  TEST_ASSERT_EQUAL_UINT32(300, r.evn);
  TEST_ASSERT_TRUE(add(301, 1));
  int n = 0;
  uint32_t last = 0;
  while (flashlog_next_pending(&f, &r, &i)) {
    TEST_ASSERT_GREATER_THAN_UINT32(last, r.evn);
    last = r.evn;
    TEST_ASSERT_TRUE(flashlog_mark_sent(&f, i));
    n++;
  }
  TEST_ASSERT_EQUAL_INT(194, n);
  TEST_ASSERT_EQUAL_UINT32(0, f.pending);
}

/* Found on the board: after a reset the first search read the whole ring (0.7 s at a raised priority). */
static void test_no_long_scan_after_mount(void)
{
  logrec_t r;
  uint32_t i;
  flashlog_mount(&f, &ops, 0, SECTORS);
  for (uint32_t k = 1; k <= 31; k++)
    TEST_ASSERT_TRUE(add(k, 0));
  flashlog_mount(&f, &ops, 0, SECTORS);
  TEST_ASSERT_TRUE(add(32, 1));            /* the boot event */
  reads = 0;
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(32, r.evn);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, reads);
  flashlog_mount(&f, &ops, 0, SECTORS);    /* reset before it was sent */
  reads = 0;
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(32, r.evn);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, reads);
  reads = 0;                               /* console "log 40" with fewer records */
  TEST_ASSERT_TRUE(flashlog_get_back(&f, 31, &r));
  TEST_ASSERT_EQUAL_UINT32(1, r.evn);
  TEST_ASSERT_FALSE(flashlog_get_back(&f, 32, &r));
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(64 + PER_SEC, reads);
}

static void test_wrap_drops_oldest(void)
{
  logrec_t r;
  uint32_t i;
  flashlog_mount(&f, &ops, 0, SECTORS);
  for (uint32_t k = 1; k <= SECTORS * PER_SEC + 1; k++)
    TEST_ASSERT_TRUE(add(k, 1));
  TEST_ASSERT_EQUAL_UINT32(PER_SEC, f.lost);
  TEST_ASSERT_EQUAL_UINT32((SECTORS - 1) * PER_SEC + 1, f.pending);
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(PER_SEC + 1, r.evn);
  flashlog_mount(&f, &ops, 0, SECTORS);   /* same answer after a reset */
  TEST_ASSERT_EQUAL_UINT32((SECTORS - 1) * PER_SEC + 1, f.pending);
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(PER_SEC + 1, r.evn);
}

static void test_many_wraps_when_drained(void)
{
  logrec_t r;
  uint32_t i;
  flashlog_mount(&f, &ops, 0, SECTORS);
  for (uint32_t k = 1; k <= 5000; k++) {
    TEST_ASSERT_TRUE(add(k, 1));
    TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
    TEST_ASSERT_EQUAL_UINT32(k, r.evn);
    TEST_ASSERT_TRUE(flashlog_mark_sent(&f, i));
  }
  TEST_ASSERT_EQUAL_UINT32(0, f.lost);
}

static void test_power_loss_during_write(void)
{
  logrec_t r;
  uint32_t i;
  flashlog_mount(&f, &ops, 0, SECTORS);
  add(1, 1);
  cut_after = 10;
  TEST_ASSERT_FALSE(add(2, 1));
  cut_after = fail_writes = 0;
  flashlog_mount(&f, &ops, 0, SECTORS);
  TEST_ASSERT_EQUAL_UINT32(1, f.pending);
  TEST_ASSERT_TRUE(add(3, 1));
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(1, r.evn);
  flashlog_mark_sent(&f, i);
  TEST_ASSERT_TRUE(flashlog_next_pending(&f, &r, &i));
  TEST_ASSERT_EQUAL_UINT32(3, r.evn);
}

static void test_write_failure_reported(void)
{
  flashlog_mount(&f, &ops, 0, SECTORS);
  add(1, 1);
  fail_writes = 1;
  TEST_ASSERT_FALSE(add(2, 1));
  TEST_ASSERT_EQUAL_UINT32(1, f.pending);
}

static void test_settings(void)
{
  settings_store_t st;
  settings_t s = {0}, t = {0};
  limits_defaults(&s.limits);
  TEST_ASSERT_TRUE(settings_load(&st, &ops, 0, &s));
  TEST_ASSERT_EQUAL_UINT32(0, s.boot);
  s.limits.temp_hi = 30.0f;
  strcpy(s.last_cid, "abc");
  for (uint32_t k = 1; k <= 1000; k++) {   /* several erase cycles */
    s.boot = k;
    s.last_n = 1ull << 40 | k;
    TEST_ASSERT_TRUE(settings_save(&st, &s));
    TEST_ASSERT_TRUE(settings_load(&st, &ops, 0, &t));
    TEST_ASSERT_EQUAL_UINT32(k, t.boot);
    TEST_ASSERT_TRUE(s.last_n == t.last_n);
  }
  TEST_ASSERT_EQUAL_FLOAT(30.0f, t.limits.temp_hi);
  TEST_ASSERT_EQUAL_STRING("abc", t.last_cid);
  cut_after = 20;                          /* power loss while saving: the old values stay */
  s.boot = 2000;
  TEST_ASSERT_FALSE(settings_save(&st, &s));
  cut_after = fail_writes = 0;
  TEST_ASSERT_TRUE(settings_load(&st, &ops, 0, &t));
  TEST_ASSERT_EQUAL_UINT32(1000, t.boot);
  t.boot = 1001;
  TEST_ASSERT_TRUE(settings_save(&st, &t));
  memset(&s, 0, sizeof s);
  TEST_ASSERT_TRUE(settings_load(&st, &ops, 0, &s));
  TEST_ASSERT_EQUAL_UINT32(1001, s.boot);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_queue_order_and_remount);
  RUN_TEST(test_no_long_scan_after_mount);
  RUN_TEST(test_wrap_drops_oldest);
  RUN_TEST(test_many_wraps_when_drained);
  RUN_TEST(test_power_loss_during_write);
  RUN_TEST(test_write_failure_reported);
  RUN_TEST(test_settings);
  return UNITY_END();
}
