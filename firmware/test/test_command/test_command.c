/* Strict command validation (App/Logic/command.c). */
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "command.h"

void setUp(void) {}
void tearDown(void) {}

static command_t cmd;
static cmd_status_t ind(const char *s) { return command_parse(TARGET_INDICATOR, s, strlen(s), &cmd); }
static cmd_status_t buz(const char *s) { return command_parse(TARGET_BUZZER, s, strlen(s), &cmd); }

static void test_valid_commands(void)
{
  TEST_ASSERT_EQUAL(CMD_OK, ind("{\"command_id\":\"a1\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL_STRING("a1", cmd.id);
  TEST_ASSERT_EQUAL(MODE_ON, cmd.mode);
  TEST_ASSERT_EQUAL(CMD_OK, ind("  {\"mode\" : \"BLINK\" ,\r\n\t\"command_id\":\"X_9-z\"} "));
  TEST_ASSERT_EQUAL(MODE_BLINK, cmd.mode);
  TEST_ASSERT_EQUAL(CMD_OK, ind("{\"command_id\":\"a\",\"mode\":\"AUTO\"}"));
  TEST_ASSERT_EQUAL(CMD_OK, ind("{\"command_id\":\"a\",\"mode\":\"OFF\"}"));
  TEST_ASSERT_EQUAL(CMD_OK, buz("{\"command_id\":\"a2\",\"mode\":\"ON\"}"));
}

static void test_modes_depend_on_target(void)
{
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_MODE, buz("{\"command_id\":\"a\",\"mode\":\"BLINK\"}"));
  TEST_ASSERT_EQUAL_STRING("a", cmd.id);
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_MODE, buz("{\"command_id\":\"a\",\"mode\":\"AUTO\"}"));
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_MODE, ind("{\"command_id\":\"a\",\"mode\":\"on\"}"));
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_MODE, ind("{\"command_id\":\"a\",\"mode\":\"\"}"));
}

static void test_malformed(void)
{
  static const char *const bad[] = {
    "", "ON", "{", "{}", "[]", "null", "{\"command_id\":\"a\",\"mode\":\"ON\"", "{\"command_id\":\"a\" \"mode\":\"ON\"}",
    "{\"command_id\":\"a\",\"mode\":\"ON\",}", "{\"command_id\":\"a\",\"mode\":\"ON\"}x", "{\"command_id\":1,\"mode\":\"ON\"}",
    "{\"command_id\":\"a\",\"mode\":true}", "{'command_id':'a','mode':'ON'}", "{\"command_id\":\"a\\n\",\"mode\":\"ON\"}",
    "{\"command_id\":\"a\",\"mode\":{\"x\":\"ON\"}}", "{\"command_id\":\"a"};
  for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
    TEST_ASSERT_EQUAL_MESSAGE(CMD_MALFORMED, ind(bad[i]), bad[i]);
}

static void test_fields(void)
{
  TEST_ASSERT_EQUAL(CMD_MISSING_FIELD, ind("{\"command_id\":\"a\"}"));
  TEST_ASSERT_EQUAL_STRING("a", cmd.id);
  TEST_ASSERT_EQUAL(CMD_MISSING_FIELD, ind("{\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL_STRING("", cmd.id);
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_FIELD, ind("{\"command_id\":\"a\",\"mode\":\"ON\",\"x\":\"1\"}"));
  TEST_ASSERT_EQUAL_STRING("a", cmd.id);
  TEST_ASSERT_EQUAL(CMD_UNKNOWN_FIELD, ind("{\"command_id_long_name\":\"a\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL(CMD_DUPLICATE_FIELD, ind("{\"command_id\":\"a\",\"command_id\":\"b\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL_STRING("", cmd.id);
  TEST_ASSERT_EQUAL(CMD_DUPLICATE_FIELD, ind("{\"mode\":\"ON\",\"mode\":\"OFF\",\"command_id\":\"a\"}"));
}

static void test_bad_ids(void)
{
  TEST_ASSERT_EQUAL(CMD_BAD_ID, ind("{\"command_id\":\"\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL(CMD_BAD_ID, ind("{\"command_id\":\"a b\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL(CMD_BAD_ID, ind("{\"command_id\":\"\xC3\xA9\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL(CMD_OK, ind("{\"command_id\":\"12345678901234567890123456789012\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL(CMD_BAD_ID, ind("{\"command_id\":\"123456789012345678901234567890123\",\"mode\":\"ON\"}"));
  TEST_ASSERT_EQUAL_STRING("", cmd.id);
}

static void test_too_long_keeps_the_id(void)
{
  char big[600];
  const char head[] = "{\"command_id\":\"big1\",\"mode\":\"ON\"";
  memset(big, ' ', sizeof big);
  memcpy(big, head, sizeof head - 1);
  big[sizeof big - 1] = '}';
  TEST_ASSERT_EQUAL(CMD_TOO_LONG, command_parse(TARGET_INDICATOR, big, sizeof big, &cmd));
  TEST_ASSERT_EQUAL_STRING("big1", cmd.id);
  big[CMD_MAX_PAYLOAD - 1] = '}';
  TEST_ASSERT_EQUAL(CMD_OK, command_parse(TARGET_INDICATOR, big, CMD_MAX_PAYLOAD, &cmd));
}

/* Any byte sequence must be handled without a crash and without a false "ok". */
static void test_random_bytes(void)
{
  uint32_t x = 12345;
  const char good[] = "{\"command_id\":\"a1\",\"mode\":\"ON\"}";
  for (int n = 0; n < 200000; n++) {
    char b[sizeof good];
    memcpy(b, good, sizeof good);
    int changed = 0;
    for (int k = 0; k < 2; k++) {
      x = x * 1664525u + 1013904223u;
      size_t at = (x >> 8) % (sizeof good - 1);
      changed |= b[at] != (char)(x >> 24);
      b[at] = (char)(x >> 24);
    }
    if (command_parse(TARGET_INDICATOR, b, sizeof good - 1, &cmd) == CMD_OK && changed) {
      TEST_ASSERT_TRUE(strlen(cmd.id) >= 1 && strlen(cmd.id) <= CMD_ID_MAX);
      TEST_ASSERT_TRUE(cmd.mode == MODE_ON);
    }
  }
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_valid_commands);
  RUN_TEST(test_modes_depend_on_target);
  RUN_TEST(test_malformed);
  RUN_TEST(test_fields);
  RUN_TEST(test_bad_ids);
  RUN_TEST(test_too_long_keeps_the_id);
  RUN_TEST(test_random_bytes);
  return UNITY_END();
}
