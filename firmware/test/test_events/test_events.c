/* Event rules, motion metrics, limits, timing (App/Logic/events.c, motion.c, event_limits.c, timing.c). */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "events.h"
#include "motion.h"
#include "timing.h"

static events_t e;
static limits_t l;
static int n;
static event_type_t type[64];
static float value[64];
static void sink(event_type_t t, float v) { type[n] = t; value[n++] = v; }

void setUp(void) { events_init(&e); l = (limits_t)LIMITS_DEFAULT; n = 0; }
void tearDown(void) {}

static void test_door_needs_two_readings_and_has_hysteresis(void)
{
  events_light(&e, &l, 100.0f, sink);
  events_light(&e, &l, 5.0f, sink);
  events_light(&e, &l, 100.0f, sink);
  TEST_ASSERT_EQUAL(0, n);
  events_light(&e, &l, 101.0f, sink);
  TEST_ASSERT_EQUAL(1, n);
  TEST_ASSERT_EQUAL(EV_DOOR_OPEN, type[0]);
  TEST_ASSERT_EQUAL_FLOAT(101.0f, value[0]);
  for (int i = 0; i < 10; i++)
    events_light(&e, &l, 20.0f, sink);     /* between the two limits: no change */
  TEST_ASSERT_EQUAL(1, n);
  events_light(&e, &l, 2.0f, sink);
  events_light(&e, &l, 2.0f, sink);
  TEST_ASSERT_EQUAL(EV_DOOR_CLOSED, type[1]);
}

static void test_near_only_reports_the_approach(void)
{
  for (int i = 0; i < 5; i++) events_proximity(&e, &l, 500.0f, sink);
  for (int i = 0; i < 5; i++) events_proximity(&e, &l, 0.0f, sink);
  TEST_ASSERT_EQUAL(1, n);
  TEST_ASSERT_EQUAL(EV_NEAR, type[0]);
}

static void test_climate_and_normal(void)
{
  for (int i = 0; i < 3; i++) events_climate(&e, &l, 36.0f, 85.0f, sink);
  TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL(EV_HUMID, type[0]);
  TEST_ASSERT_EQUAL(EV_HOT, type[1]);
  for (int i = 0; i < 3; i++) events_climate(&e, &l, 30.0f, 85.0f, sink);
  TEST_ASSERT_EQUAL(2, n);                 /* still humid */
  for (int i = 0; i < 3; i++) events_climate(&e, &l, 30.0f, 70.0f, sink);
  TEST_ASSERT_EQUAL(3, n);
  TEST_ASSERT_EQUAL(EV_NORMAL, type[2]);
}

static void test_one_moved_event_per_movement(void)
{
  uint32_t t = 0;
  for (int i = 0; i < 150; i++, t += 20) events_motion(&e, &l, 0.5f, 0.0f, t, sink);    /* 3 s of shaking */
  TEST_ASSERT_EQUAL(1, n);
  for (int i = 0; i < 200; i++, t += 20) events_motion(&e, &l, 0.0f, 0.0f, t, sink);    /* 4 s quiet: still held */
  events_motion(&e, &l, 0.5f, 0.0f, t, sink);
  TEST_ASSERT_EQUAL(1, n);
  for (int i = 0; i < 300; i++, t += 20) events_motion(&e, &l, 0.0f, 0.0f, t, sink);
  TEST_ASSERT_FALSE(e.shaking);
  events_motion(&e, &l, 0.5f, 0.0f, t, sink);
  TEST_ASSERT_EQUAL(2, n);
}

static void test_slow_tilt_and_shake_while_tilted(void)
{
  uint32_t t = 0;
  for (int i = 0; i < 1000; i++, t += 20) events_motion(&e, &l, 0.0f, 25.0f, t, sink);
  TEST_ASSERT_EQUAL(1, n);
  TEST_ASSERT_EQUAL_FLOAT(25.0f, value[0]);
  events_motion(&e, &l, 0.6f, 25.0f, t, sink);
  TEST_ASSERT_EQUAL(2, n);                 /* a knock is reported although the shelf is still tilted */
  events_motion(&e, &l, 0.0f, 9.0f, t, sink);
  TEST_ASSERT_TRUE(e.tilted);              /* hysteresis */
  events_motion(&e, &l, 0.0f, 5.0f, t, sink);
  TEST_ASSERT_FALSE(e.tilted);
}

static void test_sensor_fault_after_three_failures(void)
{
  events_read_result(&e, FAULT_BIT_IMU, 0, sink);
  events_read_result(&e, FAULT_BIT_IMU, 0, sink);
  events_read_result(&e, FAULT_BIT_IMU, 1, sink);
  TEST_ASSERT_EQUAL(0, n);
  for (int i = 0; i < 50; i++) events_read_result(&e, FAULT_BIT_IMU, 0, sink);
  TEST_ASSERT_EQUAL(1, n);
  TEST_ASSERT_EQUAL(EV_SENSOR_FAULT, type[0]);
  TEST_ASSERT_EQUAL_FLOAT(4.0f, value[0]);
  TEST_ASSERT_EQUAL(FAULT_BIT_IMU, e.faults);
  events_read_result(&e, FAULT_BIT_IMU, 1, sink);
  TEST_ASSERT_EQUAL(EV_SENSOR_OK, type[1]);
  TEST_ASSERT_EQUAL(0, e.faults);
}

static void test_motion_at_rest_tilted_and_shaken(void)
{
  motion_t m;
  motion_window_t w;
  const float flat[3] = {0, 0, 1}, side[3] = {0, 0.5f, 0.8660254f}, still[3] = {0, 0, 0}, turn[3] = {0, 2, 0};
  motion_init(&m);
  motion_take_window(&m, &w);
  TEST_ASSERT_EQUAL(0, w.n);               /* no data is reported as no data */
  for (int i = 0; i < 250; i++) motion_add(&m, flat, still);
  motion_take_window(&m, &w);
  TEST_ASSERT_EQUAL(250, w.n);
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f, w.accel[2]);
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.0f, w.rms);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, w.tilt_deg);
  for (int i = 0; i < 250; i++) motion_add(&m, side, i == 5 ? turn : still);
  motion_take_window(&m, &w);
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 30.0f, w.tilt_deg);
  TEST_ASSERT_EQUAL_FLOAT(2.0f, w.gyro[1]);
  TEST_ASSERT_TRUE(w.peak > 0.4f);
  motion_zero_tilt(&m);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, m.tilt_deg);
  for (int i = 0; i < 250; i++) {
    const float shake[3] = {(i & 1) ? 0.3f : -0.3f, 0.5f, 0.8660254f};
    motion_add(&m, shake, still);
  }
  motion_take_window(&m, &w);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.3f, w.rms);
}

static void test_limits(void)
{
  TEST_ASSERT_TRUE(limits_valid(&l));
  TEST_ASSERT_TRUE(limits_set(&l, "door_open", 50.0f));
  TEST_ASSERT_EQUAL_FLOAT(50.0f, l.door_open_lux);
  TEST_ASSERT_FALSE(limits_set(&l, "door_close", 60.0f));      /* must stay below door_open */
  TEST_ASSERT_FALSE(limits_set(&l, "nonsense", 1.0f));
  TEST_ASSERT_FALSE(limits_set(&l, "humid_on", NAN));
  TEST_ASSERT_EQUAL_FLOAT(10.0f, l.door_close_lux);
  TEST_ASSERT_EQUAL_STRING("moved_tilt", limits_name(LIMITS_COUNT - 1));
  TEST_ASSERT_EQUAL_FLOAT(10.0f, limits_get(&l, LIMITS_COUNT - 1));
}

static void test_period_statistics(void)
{
  period_stats_t p;
  period_init(&p, 20000, 2000);
  uint32_t t = 0xFFFFF000u;                /* the us clock wraps during the test */
  period_mark(&p, t);
  static const uint32_t dt[] = {20000, 19000, 21000, 25000};
  for (int i = 0; i < 4; i++) period_mark(&p, t += dt[i]);
  TEST_ASSERT_EQUAL(4, p.n);
  TEST_ASSERT_EQUAL(1, p.late);
  TEST_ASSERT_EQUAL(19000, p.min_us);
  TEST_ASSERT_EQUAL(25000, p.max_us);
  TEST_ASSERT_EQUAL_FLOAT(21250.0f, period_mean_us(&p));
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 2598.0f, period_jitter_us(&p));
}

static void test_backoff(void)
{
  backoff_t b;
  static const uint32_t want[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000};
  backoff_reset(&b);
  for (int i = 0; i < 7; i++) TEST_ASSERT_EQUAL(want[i], backoff_next(&b));
  backoff_reset(&b);
  TEST_ASSERT_EQUAL(1000, backoff_next(&b));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_door_needs_two_readings_and_has_hysteresis);
  RUN_TEST(test_near_only_reports_the_approach);
  RUN_TEST(test_climate_and_normal);
  RUN_TEST(test_one_moved_event_per_movement);
  RUN_TEST(test_slow_tilt_and_shake_while_tilted);
  RUN_TEST(test_sensor_fault_after_three_failures);
  RUN_TEST(test_motion_at_rest_tilted_and_shaken);
  RUN_TEST(test_limits);
  RUN_TEST(test_period_statistics);
  RUN_TEST(test_backoff);
  return UNITY_END();
}
