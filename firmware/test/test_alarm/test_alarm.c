/* Alarm rules: thresholds, debounce, acknowledge, mute, re-arm, faults. Time is simulated in 100 ms steps. */
#include <string.h>
#include <unity.h>

#include "alarm.h"

static alarm_t a;
static alarm_input_t in;
static uint32_t now;
static int count[EV_COUNT];
static float last_value[EV_COUNT];

static void on_event(void *ctx, ev_type_t t, float v)
{
  (void)ctx;
  count[t]++;
  last_value[t] = v;
}

static int sounds[5];
static void run(uint32_t ms)
{
  for (uint32_t t = 0; t < ms; t += 100) {
    now += 100;
    alarm_update(&a, &in, now);
    sounds[alarm_sound(&a, now)]++;
  }
}

void setUp(void)
{
  limits_t l;
  limits_defaults(&l);
  now = 0xFFFFFFFFu - 60000u;   /* the longer tests also cross the 32-bit millisecond wrap */
  memset(count, 0, sizeof count);
  memset(sounds, 0, sizeof sounds);
  alarm_init(&a, &l, on_event, NULL);
  in = (alarm_input_t){.cry_valid = 1, .env_valid = 1, .temp_c = 25, .rh = 60, .lux_valid = 1, .lux = 100, .net_ok = 1};
  run(1000);
}
void tearDown(void) {}

static void test_normal(void)
{
  run(600000);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  TEST_ASSERT_EQUAL_STRING("none", alarm_name(&a));
  for (int i = 0; i < EV_COUNT; i++)
    TEST_ASSERT_EQUAL_INT(0, count[i]);
}

static void test_cry_start_end_latched(void)
{
  in.cry = 1;                       /* possible: no alarm */
  run(5000);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  in.cry = 2;
  in.cry_p = 0.9f;
  run(100);
  TEST_ASSERT_EQUAL_INT(1, count[EV_CRY_START]);
  TEST_ASSERT_EQUAL_FLOAT(0.9f, last_value[EV_CRY_START]);
  TEST_ASSERT_EQUAL_STRING("cry", alarm_name(&a));
  TEST_ASSERT_EQUAL_INT(1, sounds[SND_CRY]);
  run(30000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_CRY_START]);   /* one event per episode */
  in.cry = 0;
  run(5000);
  in.cry = 2;                       /* a short pause does not end the episode */
  run(1000);
  in.cry = 0;
  run(9000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_CRY_END]);
  run(1500);
  TEST_ASSERT_EQUAL_INT(1, count[EV_CRY_END]);
  TEST_ASSERT_EQUAL_INT(ST_ALERT, alarm_state(&a));   /* still shown: nobody acknowledged */
  int s = sounds[SND_CRY];
  run(60000);
  TEST_ASSERT_EQUAL_INT(s, sounds[SND_CRY]);          /* but silent */
  TEST_ASSERT_EQUAL_INT(1, alarm_ack(&a, now));
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  TEST_ASSERT_EQUAL_INT(0, alarm_ack(&a, now));
}

static void test_cry_ack_and_rearm(void)
{
  in.cry = 2;
  run(1000);
  TEST_ASSERT_EQUAL_INT(1, alarm_ack(&a, now));
  TEST_ASSERT_EQUAL_STRING("none", alarm_name(&a));
  TEST_ASSERT_TRUE(alarm_any_acked(&a));
  int s = sounds[SND_CRY];
  run(119000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_CRY_START]);
  TEST_ASSERT_EQUAL_INT(s, sounds[SND_CRY]);
  run(1500);                        /* still crying 2 min after the acknowledgement */
  TEST_ASSERT_EQUAL_INT(2, count[EV_CRY_START]);
  alarm_ack(&a, now);
  in.cry = 0;
  run(11000);
  in.cry = 2;                       /* a new episode alarms at once */
  run(100);
  TEST_ASSERT_EQUAL_INT(3, count[EV_CRY_START]);
}

static void test_cry_unknown_keeps_state(void)
{
  in.cry = 2;
  run(1000);
  in.cry_valid = 0;
  in.cry = 0;
  run(60000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_CRY_END]);
  TEST_ASSERT_EQUAL_INT(ST_ALERT, alarm_state(&a));
}

static void test_cry_sound_is_limited(void)
{
  in.cry = 2;
  run(119000);
  TEST_ASSERT_EQUAL_INT(24, sounds[SND_CRY]);
  run(3600000);
  TEST_ASSERT_EQUAL_INT(40, sounds[SND_CRY]);
}

static void test_temperature_debounce_and_hysteresis(void)
{
  in.temp_c = 32.5f;
  run(9000);
  in.temp_c = 31.0f;                /* too short */
  run(1000);
  in.temp_c = 32.5f;
  run(9000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_TEMP_HIGH]);
  run(1500);
  TEST_ASSERT_EQUAL_INT(1, count[EV_TEMP_HIGH]);
  TEST_ASSERT_EQUAL_STRING("temp_high", alarm_name(&a));
  alarm_ack(&a, now);
  for (int i = 0; i < 20; i++) {    /* flutter around the limit: no new alarm */
    in.temp_c = i & 1 ? 32.2f : 31.8f;
    run(12000);
  }
  TEST_ASSERT_EQUAL_INT(1, count[EV_TEMP_HIGH]);
  in.temp_c = 31.0f;
  run(11000);
  in.temp_c = 33.0f;                /* re-armed */
  run(11000);
  TEST_ASSERT_EQUAL_INT(2, count[EV_TEMP_HIGH]);
  in.env_valid = 0;                 /* a dead sensor does not clear the alarm */
  in.temp_c = 0;
  run(60000);
  TEST_ASSERT_EQUAL_STRING("temp_high", alarm_name(&a));
  TEST_ASSERT_EQUAL_INT(0, count[EV_TEMP_LOW]);
}

static void test_humidity_and_low_limits(void)
{
  in.rh = 90;
  in.temp_c = 10;
  run(11000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_HUM_HIGH]);
  TEST_ASSERT_EQUAL_INT(1, count[EV_TEMP_LOW]);
  in.rh = 20;
  run(21000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_HUM_LOW]);
  TEST_ASSERT_EQUAL_INT(2, alarm_ack(&a, now));
}

static void test_cry_has_priority(void)
{
  in.temp_c = 40;
  run(11000);
  in.cry = 2;
  run(100);
  TEST_ASSERT_EQUAL_INT(AL_CRY, alarm_top(&a));
}

static void test_light(void)
{
  in.lux = 2;
  run(9000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_DARK]);
  run(2000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_DARK]);
  in.lux = 10;                      /* between the limits */
  run(60000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_LIGHT]);
  in.lux = 50;
  run(11000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_LIGHT]);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));   /* information only */
}

static void test_moved(void)
{
  in.moved = 1;
  run(3000);
  in.moved = 0;
  run(2000);
  in.moved = 1;
  run(1000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_MOVED]);
  in.moved = 0;
  run(6000);
  in.moved = 1;
  run(100);
  TEST_ASSERT_EQUAL_INT(2, count[EV_MOVED]);
}

static void test_mute(void)
{
  alarm_mute(&a, 60, now);
  in.cry = 2;
  run(30000);
  TEST_ASSERT_EQUAL_INT(0, sounds[SND_CRY]);
  TEST_ASSERT_EQUAL_INT(ST_ALERT, alarm_state(&a));   /* light and messages stay on */
  TEST_ASSERT_EQUAL_INT(1, count[EV_CRY_START]);
  run(36000);
  TEST_ASSERT_FALSE(a.muted);
  TEST_ASSERT_GREATER_THAN_INT(0, sounds[SND_CRY]);
  alarm_mute(&a, 100000, now);
  TEST_ASSERT_EQUAL_UINT32(3600000u, a.mute_until - now);
  alarm_mute(&a, 0, now);
  TEST_ASSERT_FALSE(a.muted);
}

/* One lost audio block: the alarm task reports bit 6 for 10 s, then it must clear by itself. */
static void test_overrun_clears(void)
{
  in.faults = FLT_OVERRUN;
  run(10000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_SENSOR_FAULT]);
  TEST_ASSERT_EQUAL_FLOAT(6.0f, last_value[EV_SENSOR_FAULT]);
  in.faults = 0;
  run(4900);                        /* sensor_ok waits for 5 s without the fault */
  TEST_ASSERT_EQUAL_INT(0, count[EV_SENSOR_OK]);
  run(200);
  TEST_ASSERT_EQUAL_INT(1, count[EV_SENSOR_OK]);
  TEST_ASSERT_EQUAL_FLOAT(6.0f, last_value[EV_SENSOR_OK]);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
}

static void test_faults(void)
{
  in.faults = FLT_MIC | FLT_CLOCK;
  run(1000);
  in.faults = FLT_CLOCK;            /* one short glitch */
  run(1000);
  TEST_ASSERT_EQUAL_INT(0, count[EV_SENSOR_FAULT]);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  in.faults = FLT_MIC;
  run(2500);
  TEST_ASSERT_EQUAL_INT(1, count[EV_SENSOR_FAULT]);
  TEST_ASSERT_EQUAL_FLOAT(3.0f, last_value[EV_SENSOR_FAULT]);
  TEST_ASSERT_EQUAL_INT(ST_FAULT, alarm_state(&a));
  TEST_ASSERT_EQUAL_INT(1, sounds[SND_FAULT]);
  run(60000);
  TEST_ASSERT_EQUAL_INT(1, sounds[SND_FAULT]);
  in.faults = 0;
  run(6000);
  TEST_ASSERT_EQUAL_INT(1, count[EV_SENSOR_OK]);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  in.net_ok = 0;
  run(100);
  TEST_ASSERT_EQUAL_INT(ST_FAULT, alarm_state(&a));
  in.cry = 2;                       /* a fault never hides a cry */
  run(100);
  TEST_ASSERT_EQUAL_INT(ST_ALERT, alarm_state(&a));
}

static void test_test_alarm(void)
{
  alarm_test(&a, now);
  run(1000);
  TEST_ASSERT_EQUAL_STRING("test", alarm_name(&a));
  TEST_ASSERT_EQUAL_INT(1, sounds[SND_TEST]);
  run(5000);
  TEST_ASSERT_EQUAL_INT(ST_NORMAL, alarm_state(&a));
  TEST_ASSERT_EQUAL_INT(1, count[EV_TEST]);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_normal);
  RUN_TEST(test_cry_start_end_latched);
  RUN_TEST(test_cry_ack_and_rearm);
  RUN_TEST(test_cry_unknown_keeps_state);
  RUN_TEST(test_cry_sound_is_limited);
  RUN_TEST(test_temperature_debounce_and_hysteresis);
  RUN_TEST(test_humidity_and_low_limits);
  RUN_TEST(test_cry_has_priority);
  RUN_TEST(test_light);
  RUN_TEST(test_moved);
  RUN_TEST(test_mute);
  RUN_TEST(test_overrun_clears);
  RUN_TEST(test_faults);
  RUN_TEST(test_test_alarm);
  return UNITY_END();
}
