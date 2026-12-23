/* Output state, priority rule, duplicates, time limits (App/Logic/control.c). */
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "control.h"

static control_t c;
void setUp(void) { control_init(&c); control_set_actual(&c, MODE_AUTO, 0); }
void tearDown(void) {}

static ack_t send(cmd_target_t t, const char *id, out_mode_t m, uint32_t now)
{
  command_t cmd = {.target = t, .mode = m};
  strcpy(cmd.id, id);
  return control_command(&c, CMD_OK, &cmd, 0, now);
}

static void test_boot_state(void)
{
  TEST_ASSERT_EQUAL(MODE_AUTO, c.indicator_target);
  TEST_ASSERT_EQUAL(MODE_AUTO, c.indicator_requested);
  TEST_ASSERT_EQUAL(0, c.buzzer_target);
  TEST_ASSERT_EQUAL_STRING("default", source_text(c.source));
}

static void test_remote_command(void)
{
  ack_t a = send(TARGET_INDICATOR, "a1", MODE_ON, 100);
  TEST_ASSERT_TRUE(a.send && a.accepted);
  TEST_ASSERT_EQUAL_STRING("", a.reason);
  TEST_ASSERT_EQUAL(MODE_ON, c.indicator_target);
  TEST_ASSERT_EQUAL(MODE_AUTO, c.indicator_actual);   /* only the driver may change it */
  TEST_ASSERT_TRUE(control_set_actual(&c, MODE_ON, 0));
  TEST_ASSERT_FALSE(control_set_actual(&c, MODE_ON, 0));
  TEST_ASSERT_EQUAL_STRING("remote", source_text(c.source));
}

static void test_invalid_changes_nothing(void)
{
  control_t before = c;
  command_t cmd = {.target = TARGET_INDICATOR, .mode = MODE_ON};
  strcpy(cmd.id, "bad1");
  ack_t a = control_command(&c, CMD_UNKNOWN_MODE, &cmd, 0, 5);
  TEST_ASSERT_TRUE(a.send);
  TEST_ASSERT_FALSE(a.accepted);
  TEST_ASSERT_EQUAL_STRING("unknown_mode", a.reason);
  cmd.id[0] = 0;
  a = control_command(&c, CMD_MALFORMED, &cmd, 0, 5);
  TEST_ASSERT_FALSE(a.send);
  TEST_ASSERT_EQUAL_MEMORY(&before, &c, sizeof c);
}

static void test_retained_is_refused(void)
{
  command_t cmd = {.id = "old", .target = TARGET_BUZZER, .mode = MODE_ON};
  ack_t a = control_command(&c, CMD_OK, &cmd, 1, 5);
  TEST_ASSERT_FALSE(a.accepted);
  TEST_ASSERT_EQUAL_STRING("retained_command", a.reason);
  TEST_ASSERT_EQUAL(0, c.buzzer_target);
}

static void test_duplicate_is_acked_but_not_applied(void)
{
  send(TARGET_INDICATOR, "a1", MODE_ON, 0);
  send(TARGET_INDICATOR, "a2", MODE_OFF, 1);
  ack_t a = send(TARGET_INDICATOR, "a1", MODE_ON, 2);
  TEST_ASSERT_TRUE(a.send && a.accepted);
  TEST_ASSERT_EQUAL_STRING("duplicate", a.reason);
  TEST_ASSERT_EQUAL(MODE_OFF, c.indicator_target);
}

static void test_last_16_ids(void)
{
  char id[8];
  for (int i = 0; i < 17; i++) {
    snprintf(id, sizeof id, "n%d", i);
    send(TARGET_INDICATOR, id, MODE_ON, 0);
  }
  TEST_ASSERT_EQUAL_STRING("duplicate", send(TARGET_INDICATOR, "n1", MODE_OFF, 0).reason);
  TEST_ASSERT_EQUAL_STRING("duplicate", send(TARGET_INDICATOR, "n16", MODE_OFF, 0).reason);
  TEST_ASSERT_EQUAL_STRING("", send(TARGET_INDICATOR, "n0", MODE_OFF, 0).reason);   /* the 17th oldest is forgotten */
}

static void test_local_wins_for_60_s(void)
{
  control_local_indicator_next(&c, 1000);                         /* AUTO -> ON */
  TEST_ASSERT_EQUAL(MODE_ON, c.indicator_target);
  TEST_ASSERT_EQUAL_STRING("local", source_text(c.source));
  ack_t a = send(TARGET_INDICATOR, "r1", MODE_OFF, 2000);
  TEST_ASSERT_FALSE(a.accepted);
  TEST_ASSERT_EQUAL_STRING("local_override", a.reason);
  TEST_ASSERT_EQUAL(MODE_ON, c.indicator_target);
  TEST_ASSERT_EQUAL(MODE_OFF, c.indicator_requested);             /* commanded and actual now differ */
  TEST_ASSERT_TRUE(send(TARGET_BUZZER, "r2", MODE_ON, 2000).accepted);   /* only the indicator is locked */
  control_tick(&c, 60999);
  TEST_ASSERT_TRUE(c.local_mode);
  TEST_ASSERT_EQUAL(1, control_local_left_ms(&c, 60999));
  TEST_ASSERT_TRUE(control_tick(&c, 61000));
  TEST_ASSERT_FALSE(c.local_mode);
  TEST_ASSERT_EQUAL(MODE_ON, c.indicator_target);                 /* the output keeps its state */
  TEST_ASSERT_TRUE(send(TARGET_INDICATOR, "r3", MODE_OFF, 61001).accepted);
}

static void test_local_press_restarts_the_time_and_release_ends_it(void)
{
  control_local_indicator_next(&c, 0);
  control_local_indicator_next(&c, 50000);
  TEST_ASSERT_EQUAL(MODE_BLINK, c.indicator_target);
  control_tick(&c, 70000);
  TEST_ASSERT_TRUE(c.local_mode);
  control_local_release(&c);
  TEST_ASSERT_TRUE(send(TARGET_INDICATOR, "x", MODE_AUTO, 70001).accepted);
}

static void test_buzzer_stops_after_10_s_also_over_the_tick_wrap(void)
{
  uint32_t t = 0xFFFFF000u;
  send(TARGET_BUZZER, "b", MODE_ON, t);
  TEST_ASSERT_FALSE(control_tick(&c, t + 9999u));
  TEST_ASSERT_EQUAL(1, c.buzzer_target);
  TEST_ASSERT_TRUE(control_tick(&c, t + 10000u));
  TEST_ASSERT_EQUAL(0, c.buzzer_target);
}

static void test_output_failure_turns_into_a_rejection(void)
{
  ack_t a = send(TARGET_INDICATOR, "f", MODE_ON, 0);
  control_ack_output_failed(&c, &a);
  TEST_ASSERT_FALSE(a.accepted);
  TEST_ASSERT_EQUAL_STRING("output_error", a.reason);
  TEST_ASSERT_FALSE(send(TARGET_INDICATOR, "f", MODE_ON, 1).accepted);   /* the repeat reports the same result */
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_boot_state);
  RUN_TEST(test_remote_command);
  RUN_TEST(test_invalid_changes_nothing);
  RUN_TEST(test_retained_is_refused);
  RUN_TEST(test_duplicate_is_acked_but_not_applied);
  RUN_TEST(test_last_16_ids);
  RUN_TEST(test_local_wins_for_60_s);
  RUN_TEST(test_local_press_restarts_the_time_and_release_ends_it);
  RUN_TEST(test_buzzer_stops_after_10_s_also_over_the_tick_wrap);
  RUN_TEST(test_output_failure_turns_into_a_rejection);
  return UNITY_END();
}
