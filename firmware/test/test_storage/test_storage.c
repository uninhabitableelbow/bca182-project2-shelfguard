/* Event ring and settings on a simulated NOR flash (App/Logic/evstore.c, settings.c).
 * The simulation follows the real rule: a write can only clear bits, an erase sets a sector to 0xFF. */
#include <string.h>
#include <unity.h>

#include "evstore.h"
#include "settings.h"

#define SECTORS 4
#define PER     ((int)NOR_SECTOR / 32)
static uint8_t mem[SECTORS * NOR_SECTOR];
static int fail_writes, power_cut_after = -1;

static int rd(uint32_t a, void *b, size_t len) { memcpy(b, mem + a, len); return 1; }
static int wr(uint32_t a, const void *b, size_t len)
{
  if (fail_writes) return 0;
  TEST_ASSERT_TRUE(a % 256 + len <= 256);          /* the W25Q cannot cross a page */
  for (size_t i = 0; i < len; i++) {
    if (power_cut_after >= 0 && (int)i >= power_cut_after) return 0;
    mem[a + i] &= ((const uint8_t *)b)[i];
  }
  return 1;
}
static int er(uint32_t a) { if (fail_writes) return 0; memset(mem + a, 0xFF, NOR_SECTOR); return 1; }
static const nor_t nor = {rd, wr, er};
static evstore_t s;

void setUp(void) { memset(mem, 0xFF, sizeof mem); fail_writes = 0; power_cut_after = -1; TEST_ASSERT_TRUE(evstore_open(&s, &nor, 0, SECTORS)); }
void tearDown(void) {}

static int add(float v) { event_rec_t r = {0}; r.type = 3; r.value = v; return evstore_append(&s, &r); }

static void test_send_and_mark(void)
{
  event_rec_t r;
  uint32_t h;
  TEST_ASSERT_FALSE(evstore_next_unsent(&s, &r, &h));
  add(1); add(2); add(3);
  TEST_ASSERT_EQUAL(3, s.pending);
  for (int i = 1; i <= 3; i++) {
    TEST_ASSERT_TRUE(evstore_next_unsent(&s, &r, &h));
    TEST_ASSERT_EQUAL(i, r.seq);
    TEST_ASSERT_EQUAL_FLOAT((float)i, r.value);
    TEST_ASSERT_TRUE(evstore_mark_sent(&s, h));
    TEST_ASSERT_FALSE(evstore_mark_sent(&s, h));
  }
  TEST_ASSERT_EQUAL(0, s.pending);
  TEST_ASSERT_FALSE(evstore_next_unsent(&s, &r, &h));
}

static void test_unsent_events_survive_a_reset(void)
{
  event_rec_t r;
  uint32_t h;
  for (int i = 0; i < 200; i++) add((float)i);
  for (int i = 0; i < 150; i++) { evstore_next_unsent(&s, &r, &h); evstore_mark_sent(&s, h); }
  TEST_ASSERT_TRUE(evstore_open(&s, &nor, 0, SECTORS));
  TEST_ASSERT_EQUAL(50, s.pending);
  TEST_ASSERT_EQUAL(201, s.next_seq);
  TEST_ASSERT_TRUE(evstore_next_unsent(&s, &r, &h));
  TEST_ASSERT_EQUAL(151, r.seq);
  add(7);
  TEST_ASSERT_TRUE(evstore_newest(&s, 0, &r));
  TEST_ASSERT_EQUAL(201, r.seq);
  TEST_ASSERT_TRUE(evstore_newest(&s, 200, &r));
  TEST_ASSERT_EQUAL(1, r.seq);
  TEST_ASSERT_FALSE(evstore_newest(&s, 201, &r));
}

static void test_ring_wraps_and_counts_lost_events(void)
{
  event_rec_t r;
  uint32_t h;
  for (int i = 0; i < SECTORS * PER + 10; i++) TEST_ASSERT_TRUE(add((float)i));
  TEST_ASSERT_EQUAL(PER, s.lost);
  TEST_ASSERT_EQUAL((SECTORS - 1) * PER + 10, s.pending);
  TEST_ASSERT_TRUE(evstore_next_unsent(&s, &r, &h));
  TEST_ASSERT_EQUAL(PER + 1, r.seq);            /* the oldest one that still exists */
  uint32_t pending = s.pending;
  TEST_ASSERT_TRUE(evstore_open(&s, &nor, 0, SECTORS));
  TEST_ASSERT_EQUAL(pending, s.pending);
  int count = 0;
  while (evstore_next_unsent(&s, &r, &h)) { evstore_mark_sent(&s, h); count++; }
  TEST_ASSERT_EQUAL(pending, count);
}

static void test_power_cut_during_a_write(void)
{
  event_rec_t r;
  add(1);
  power_cut_after = 9;
  TEST_ASSERT_FALSE(add(2));
  power_cut_after = -1;
  TEST_ASSERT_TRUE(evstore_open(&s, &nor, 0, SECTORS));
  TEST_ASSERT_TRUE(add(3));
  TEST_ASSERT_TRUE(evstore_newest(&s, 0, &r));
  TEST_ASSERT_EQUAL_FLOAT(3.0f, r.value);
  TEST_ASSERT_TRUE(evstore_newest(&s, 1, &r));
  TEST_ASSERT_EQUAL_FLOAT(1.0f, r.value);
}

static void test_foreign_data_is_ignored_and_failures_are_reported(void)
{
  for (size_t i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)(i * 7);
  TEST_ASSERT_TRUE(evstore_open(&s, &nor, 0, SECTORS));
  TEST_ASSERT_EQUAL(0, s.pending);
  TEST_ASSERT_TRUE(add(5));                     /* the first append erases the first sector */
  fail_writes = 1;
  TEST_ASSERT_FALSE(add(6));
}

static void test_settings_boot_counter_and_limits(void)
{
  settings_t c;
  TEST_ASSERT_TRUE(settings_open(&c, &nor, 0));
  TEST_ASSERT_EQUAL(0, c.now.boot);
  TEST_ASSERT_EQUAL_FLOAT(30.0f, c.now.limits.door_open_lux);
  for (int i = 1; i <= 300; i++) {              /* passes both sectors twice */
    TEST_ASSERT_TRUE(settings_open(&c, &nor, 0));
    c.now.boot++;
    if (i == 5) c.now.limits.hot_on = 40.0f;
    TEST_ASSERT_TRUE(settings_save(&c));
  }
  TEST_ASSERT_TRUE(settings_open(&c, &nor, 0));
  TEST_ASSERT_EQUAL(300, c.now.boot);
  TEST_ASSERT_EQUAL_FLOAT(40.0f, c.now.limits.hot_on);
  power_cut_after = 20;
  c.now.boot++;
  TEST_ASSERT_FALSE(settings_save(&c));
  power_cut_after = -1;
  TEST_ASSERT_TRUE(settings_open(&c, &nor, 0));
  TEST_ASSERT_EQUAL(300, c.now.boot);           /* the last good record wins */
  c.now.boot++;
  TEST_ASSERT_TRUE(settings_save(&c));
  TEST_ASSERT_TRUE(settings_open(&c, &nor, 0));
  TEST_ASSERT_EQUAL(301, c.now.boot);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_send_and_mark);
  RUN_TEST(test_unsent_events_survive_a_reset);
  RUN_TEST(test_ring_wraps_and_counts_lost_events);
  RUN_TEST(test_power_cut_during_a_write);
  RUN_TEST(test_foreign_data_is_ignored_and_failures_are_reported);
  RUN_TEST(test_settings_boot_counter_and_limits);
  return UNITY_END();
}
