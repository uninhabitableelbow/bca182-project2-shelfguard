/* JSON payloads (App/Logic/messages.c). The same texts are parsed by the Python service tests
 * (tests/test_contract_samples.py reads the lines printed here). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "messages.h"

static char b[MSG_MAX + 1];
void setUp(void) {}
void tearDown(void) {}

static void test_telemetry_normal(void)
{
  telemetry_t t = {.device_id = "native-test", .boot = 3, .seq = 120, .up_s = 900, .ts = {1766480000u, 7},
                   .climate_ok = 1, .light_ok = 1, .prox_ok = 1, .imu_ok = 1, .temperature_c = 29.4f,
                   .humidity_pct = 74.1f, .light = 12.3f, .proximity = 4, .accel = {0.01f, -0.02f, 0.99f},
                   .gyro = {0, 0.5f, 0}, .tilt_deg = 1.2f, .motion_rms = 0.01f, .motion_peak = 0.03f};
  size_t n = msg_telemetry(b, sizeof b, &t);
  TEST_ASSERT_EQUAL(strlen(b), n);
  TEST_ASSERT_EQUAL_STRING(
    "{\"v\":1,\"device_id\":\"native-test\",\"boot\":3,\"seq\":120,\"ts\":1766480000007,\"temperature_c\":29.40,"
    "\"humidity_pct\":74.10,\"light\":12.3,\"proximity\":4,\"accel\":[0.010,-0.020,0.990],\"gyro\":[0.000,0.500,0.000],"
    "\"tilt_deg\":1.2,\"motion_rms\":0.0100,\"motion_peak\":0.0300,\"door\":\"closed\",\"moved\":false,\"up_s\":900,"
    "\"faults\":0}", b);
  printf("SAMPLE telemetry %s\n", b);
}

static void test_failed_sensors_are_null(void)
{
  telemetry_t t = {.device_id = "native-test", .boot = 1, .seq = 1, .climate_ok = 1, .temperature_c = NAN,
                   .humidity_pct = INFINITY, .faults = 7};
  TEST_ASSERT_TRUE(msg_telemetry(b, sizeof b, &t) > 0);
  TEST_ASSERT_NOT_NULL(strstr(b, "\"ts\":0"));
  static const char *const keys[] = {"temperature_c", "humidity_pct", "light", "proximity", "accel", "gyro",
                                     "tilt_deg", "motion_rms", "motion_peak", "door", "moved"};
  for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    char want[40];
    snprintf(want, sizeof want, "\"%s\":null", keys[i]);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(b, want), want);
  }
  printf("SAMPLE telemetry %s\n", b);
}

static void test_largest_messages_fit(void)
{
  telemetry_t t = {.device_id = "shelfguard-7c2e", .boot = 4294967295u, .seq = 4294967295u, .up_s = 4294967295u,
                   .faults = 4294967295u, .ts = {4294967295u, 999}, .climate_ok = 1, .light_ok = 1, .prox_ok = 1,
                   .imu_ok = 1, .temperature_c = -39.99f, .humidity_pct = 100, .light = 22937.3f, .proximity = 1023,
                   .accel = {-8, -8, -8}, .gyro = {-34.907f, -34.907f, -34.907f}, .tilt_deg = 180, .motion_rms = 13.8564f,
                   .motion_peak = 13.8564f, .door_open = 1, .moved = 1};
  TEST_ASSERT_TRUE(msg_telemetry(b, sizeof b, &t) > 0);
  status_msg_t s = {.device_id = "shelfguard-7c2e", .fw = "p2-1.0", .indicator = "BLINK", .requested = "BLINK",
                    .buzzer = "OFF", .source = "default", .boot = 4294967295u, .up_s = 4294967295u, .faults = 31,
                    .ts = {4294967295u, 999}, .rssi = -100, .heap_min = 57344, .stack_min = 9999, .late = 4294967295u,
                    .reconnects = 4294967295u};
  TEST_ASSERT_TRUE(msg_status(b, sizeof b, &s) > 0);
  ack_t a = {.send = 1, .id = "12345678901234567890123456789012", .reason = "retained_command"};
  TEST_ASSERT_TRUE(msg_ack(b, 288, "shelfguard-7c2e", &a, "BLINK", "OFF", t.ts) > 0);   /* ack queue item size */
}

static void test_event_status_ack(void)
{
  event_msg_t e = {.device_id = "native-test", .boot = 3, .seq = 121, .age_ms = 40, .type = "door_open", .value = 85};
  TEST_ASSERT_TRUE(msg_event(b, sizeof b, &e) > 0);
  TEST_ASSERT_EQUAL_STRING("{\"v\":1,\"device_id\":\"native-test\",\"boot\":3,\"seq\":121,\"ts\":0,\"age_ms\":40,"
                           "\"type\":\"door_open\",\"value\":85.00}", b);
  printf("SAMPLE event %s\n", b);
  status_msg_t s = {.device_id = "native-test", .fw = "p2-1.0", .indicator = "AUTO", .requested = "ON", .buzzer = "OFF",
                    .source = "local", .local_mode = 1, .boot = 3, .up_s = 10, .rssi = -60, .heap_min = 16000,
                    .stack_min = 400};
  TEST_ASSERT_TRUE(msg_status(b, sizeof b, &s) > 0);
  printf("SAMPLE status %s\n", b);
  TEST_ASSERT_TRUE(msg_offline(b, sizeof b, "native-test") > 0);
  printf("SAMPLE status %s\n", b);
  ack_t a = {.send = 1, .id = "a1", .accepted = 1, .reason = ""};
  TEST_ASSERT_TRUE(msg_ack(b, sizeof b, "native-test", &a, "ON", "OFF", (wall_time_t){0, 0}) > 0);
  TEST_ASSERT_EQUAL_STRING("{\"v\":1,\"device_id\":\"native-test\",\"command_id\":\"a1\",\"accepted\":true,\"reason\":\"\","
                           "\"indicator\":\"ON\",\"buzzer\":\"OFF\",\"ts\":0}", b);
  printf("SAMPLE ack %s\n", b);
}

static void test_too_small_buffer_sends_nothing(void)
{
  char small[40];
  telemetry_t t = {.device_id = "x"};
  TEST_ASSERT_EQUAL(0, msg_telemetry(small, sizeof small, &t));
  TEST_ASSERT_EQUAL(0, small[0]);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_telemetry_normal);
  RUN_TEST(test_failed_sensors_are_null);
  RUN_TEST(test_largest_messages_fit);
  RUN_TEST(test_event_status_ack);
  RUN_TEST(test_too_small_buffer_sends_nothing);
  return UNITY_END();
}
