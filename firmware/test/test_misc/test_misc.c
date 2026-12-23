/* Device motion, stereo-to-mono + level meter, cry threshold mapping, UTC conversion. */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "audio_level.h"
#include "motion.h"
#include "timeutil.h"

void setUp(void) {}
void tearDown(void) {}

static void test_motion(void)
{
  motion_t m;
  const float flat[3] = {0, 0, 1}, zero[3] = {0}, spin[3] = {0, 1.0f, 0};
  const float a30[3] = {0.5f, 0, 0.8660254f};
  motion_init(&m);
  for (int i = 0; i < 100; i++) motion_update(&m, flat, zero);
  TEST_ASSERT_TRUE(m.have_ref);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, m.tilt_deg);
  TEST_ASSERT_FALSE(m.moved);
  for (int i = 0; i < 20; i++) motion_update(&m, a30, spin);
  TEST_ASSERT_TRUE(m.moved);
  for (int i = 0; i < 200; i++) motion_update(&m, a30, zero);
  TEST_ASSERT_FALSE(m.moved);                       /* at rest again ... */
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 30.0f, m.tilt_deg);   /* ... but still tilted */
  motion_set_reference(&m);
  motion_update(&m, a30, zero);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 0.0f, m.tilt_deg);
}

/* Synthetic microphone: L = +s + dc, R = -s + dc. Feeds blocks of 512 frames. */
static void feed(audio_level_t *l, float hz, float amp, int inverted, int blocks, int16_t *last)
{
  static int16_t x[1024];
  static uint32_t t;
  for (int b = 0; b < blocks; b++) {
    for (int i = 0; i < 512; i++, t++) {
      double s = amp * sin(2 * 3.14159265358979 * hz * t / 15997.0);
      x[2 * i] = (int16_t)lrint(100 + s);
      x[2 * i + 1] = (int16_t)lrint(100 + (inverted ? -s : s));
    }
    audio_level_block(l, x, last, 512);
  }
}

static void test_level(void)
{
  int16_t mono[512];
  audio_level_t l;
  audio_level_init(&l);
  feed(&l, 2000, 16384, 1, 40, mono);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -9.03f, l.rms_dbfs);   /* 2 kHz passes; the offset is gone */
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -9.03f, l.raw_dbfs);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, -1.0f, l.lr_corr);
  TEST_ASSERT_EQUAL_UINT32(0, l.odd_blocks);
  TEST_ASSERT_EQUAL_UINT32(0, l.flat_blocks);
  TEST_ASSERT_EQUAL_UINT32(0, l.clipped);
  int32_t peak = 0;
  for (int i = 0; i < 512; i++) if (mono[i] > peak) peak = mono[i];
  TEST_ASSERT_INT_WITHIN(200, 16384, peak);
  audio_level_init(&l);
  feed(&l, 100, 16384, 1, 40, mono);                    /* mains hum: 2nd order, 220 Hz -> about -14 dB */
  TEST_ASSERT_FLOAT_WITHIN(1.0f, -9.03f - 13.9f, l.rms_dbfs);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, -9.03f, l.raw_dbfs);
}

static void test_mic_checks(void)
{
  int16_t mono[512], x[1024];
  audio_level_t l;
  audio_level_init(&l);
  feed(&l, 120, 45, 1, 400, mono);                      /* quiet room as measured (about 45 LSB): healthy */
  TEST_ASSERT_EQUAL_UINT32(0, l.odd_blocks);
  TEST_ASSERT_EQUAL_UINT32(0, l.flat_blocks);
  feed(&l, 120, 45, 0, 400, mono);                      /* both channels equal: not this microphone */
  TEST_ASSERT_GREATER_THAN_UINT32(300, l.odd_blocks);
  memset(x, 0, sizeof x);
  audio_level_block(&l, x, mono, 512);
  audio_level_block(&l, x, mono, 512);
  TEST_ASSERT_EQUAL_UINT32(2, l.flat_blocks);
  for (int i = 0; i < 512; i++) { x[2 * i] = 32767; x[2 * i + 1] = -32768; }
  audio_level_block(&l, x, mono, 512);
  TEST_ASSERT_EQUAL_INT16(32767, mono[0]);              /* extreme input does not overflow */
  TEST_ASSERT_EQUAL_UINT32(512, l.clipped);
}

static void test_threshold(void)
{
  TEST_ASSERT_EQUAL_FLOAT(0.6f, cry_apply_threshold(0.8f, 0.8f, 0.6f));
  TEST_ASSERT_EQUAL_FLOAT(0.42f, cry_apply_threshold(0.42f, 0.5f, 0.5f));
  TEST_ASSERT_EQUAL_FLOAT(1.0f, cry_apply_threshold(1.0f, 0.3f, 0.6f));
  float last = -1.0f;
  for (int i = 0; i <= 100; i++) {
    float v = cry_apply_threshold((float)i / 100.0f, 0.7f, 0.5f);
    TEST_ASSERT_TRUE(v > last);
    last = v;
  }
}

static void test_time(void)
{
  rtc_time_t t;
  time_from_unix(1766450000u, &t);   /* 2025-12-23 00:33:20 UTC */
  TEST_ASSERT_EQUAL_UINT16(2025, t.year);
  TEST_ASSERT_EQUAL_UINT8(12, t.month);
  TEST_ASSERT_EQUAL_UINT8(23, t.day);
  TEST_ASSERT_EQUAL_UINT8(0, t.hour);
  TEST_ASSERT_EQUAL_UINT8(33, t.minute);
  TEST_ASSERT_EQUAL_UINT8(20, t.second);
  for (uint32_t s = 946684800u; s < 4102444800u; s += 86399u * 7u) {
    time_from_unix(s, &t);
    TEST_ASSERT_TRUE(time_is_valid(&t));
    TEST_ASSERT_EQUAL_UINT32(s, time_to_unix(&t));
  }
  t = (rtc_time_t){2027, 2, 29, 0, 0, 0};
  TEST_ASSERT_FALSE(time_is_valid(&t));
  t.year = 2028;
  TEST_ASSERT_TRUE(time_is_valid(&t));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_motion);
  RUN_TEST(test_level);
  RUN_TEST(test_mic_checks);
  RUN_TEST(test_threshold);
  RUN_TEST(test_time);
  return UNITY_END();
}
