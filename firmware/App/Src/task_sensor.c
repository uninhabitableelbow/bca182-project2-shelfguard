/*
 * task_sensor.c - sensing. This file never touches the network.
 *   sensor task: every 20 ms ICM20608 (50 Hz), every 1 s AP3216C, event rules for movement, light, proximity
 *   env task:    every 2 s AHT temperature/humidity (its conversion waits about 80 ms, so it has its own task)
 * Failed reads are counted and never used as data.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "aht10.h"
#include "ap3216c.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "eventlog.h"
#include "icm20608.h"
#include "soft_i2c.h"
#include "task.h"

#define REINIT_AFTER 25    /* consecutive IMU failures (0.5 s) before a new initialisation */

/* Shared with the telemetry task under app_lock(). */
static motion_t motion;
static float light_sum, prox_max;
static int light_n, prox_n, moved_in_window;

static events_t rules;                   /* sensor task, and env task for its own fields only */
static volatile int recal_requested, zero_requested;

void sensor_request_recalibration(void) { recal_requested = 1; }
void sensor_request_zero_tilt(void) { zero_requested = 1; }

void sensor_take_motion_window(motion_window_t *w, float *light_mean, int *ln, float *pmax, int *pn, int *moved)
{
  app_lock();
  motion_take_window(&motion, w);
  *light_mean = light_n ? light_sum / (float)light_n : 0.0f;
  *ln = light_n;
  *pmax = prox_max;
  *pn = prox_n;
  *moved = moved_in_window;
  light_sum = prox_max = 0.0f;
  light_n = prox_n = 0;
  moved_in_window = rules.shaking || rules.tilted;
  app_unlock();
}

/* Sets or clears one sensor fault bit from a read result; the event rules decide when. */
static void read_result(events_t *e, uint32_t bit, int ok)
{
  uint32_t before = e->faults;
  events_read_result(e, bit, ok, eventlog_post);
  if (e->faults != before) {
    app_lock();
    g_status.faults = (g_status.faults & ~bit) | (e->faults & bit);
    app_unlock();
    net_status_changed();
  }
}

static int imu_start(void)
{
  uint8_t who = 0;
  if (!icm20608_init(&who))
    return 0;
  int n = icm20608_calibrate_gyro(50);   /* 0.5 s, the board should be still */
  app_lock();
  g_status.imu_who_am_i = who;
  g_status.imu_addr = icm20608_address();
  app_unlock();
  app_log("ICM20608 at 0x%02X, WHO_AM_I 0x%02X, gyro bias %s", icm20608_address(), who,
          n > 0 ? "measured" : "will be set when the board rests (it was moving)");
  return 1;
}

static void read_light(const limits_t *lim, uint32_t inject)
{
  ap3216c_reading_t als = {0};
  int ok = !(inject & INJECT_ALS) && ap3216c_read(&als);
  read_result(&rules, FAULT_BIT_AP3216C, ok);
  if (ok) {
    events_light(&rules, lim, als.lux, eventlog_post);
    if (als.ps_valid)
      events_proximity(&rules, lim, (float)als.ps, eventlog_post);
  } else if (!(inject & INJECT_ALS) && rules.fails[1] == FAILS_FOR_FAULT) {
    ap3216c_init();                      /* once a second until it answers (takes about 140 ms) */
  }
  app_lock();
  g_status.als_reads++;
  g_status.als_fail += !ok;
  g_status.light_ok = (uint8_t)ok;
  g_status.prox_ok = (uint8_t)(ok && als.ps_valid);
  if (ok) {
    g_status.lux = als.lux;
    g_status.ir_raw = als.ir;
    light_sum += als.lux;
    light_n++;
    if (als.ps_valid) {
      g_status.proximity = als.ps;
      prox_max = (float)als.ps > prox_max ? (float)als.ps : prox_max;
      prox_n++;
    }
  }
  g_status.door_open = (uint8_t)rules.door.state;
  g_status.near = (uint8_t)rules.near.state;
  app_unlock();
}

void task_sensor(void *arg)
{
  (void)arg;
  eventlog_wait_ready(3000);             /* limits and boot counter */
  events_init(&rules);
  motion_init(&motion);

  int imu_up = imu_start();
  if (!imu_up)
    app_log("ICM20608 not found on soft I2C2 (PF1/PF0), will retry");
  app_log("AP3216C (0x1E): %s", ap3216c_init() ? "ready (light + proximity)" : "NOT FOUND, will retry");

  uint32_t tick = 0, imu_fails = 0;
  float imu_temp = 0.0f;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    /* FreeRTOS 10.3.1: vTaskDelayUntil returns nothing. After an overrun of a whole period, start a new
     * time base instead of running several times in a row. */
    if ((TickType_t)(xTaskGetTickCount() - next) >= pdMS_TO_TICKS(SENSOR_PERIOD_MS))
      next = xTaskGetTickCount();
    vTaskDelayUntil(&next, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    app_period_mark(PER_SENSOR);

    app_lock();
    uint32_t inject = g_status.inject;
    limits_t lim = g_status.limits;
    app_unlock();

    if (recal_requested) {
      recal_requested = 0;
      app_log(icm20608_calibrate_gyro(50) > 0 ? "gyro re-calibrated" : "gyro not re-calibrated: the board was moving");
      continue;
    }

    imu_sample_t s;
    int ok = !(inject & INJECT_IMU) && imu_up && icm20608_read(&s, tick % 50 == 0 ? &imu_temp : NULL);
    read_result(&rules, FAULT_BIT_IMU, ok);
    if (ok) {
      const float a[3] = {s.ax, s.ay, s.az}, g[3] = {s.gx, s.gy, s.gz};
      imu_fails = 0;
      icm20608_track_bias(&s);
      app_lock();
      motion_add(&motion, a, g);
      if (zero_requested) {
        zero_requested = 0;
        motion_zero_tilt(&motion);
      }
      float dynamic = motion.dynamic_g, tilt = motion.tilt_deg;
      app_unlock();
      events_motion(&rules, &lim, dynamic, tilt, xTaskGetTickCount(), eventlog_post);
      app_lock();
      memcpy(g_status.accel, a, sizeof a);
      memcpy(g_status.gyro, g, sizeof g);
      g_status.dynamic_g = dynamic;
      g_status.tilt_deg = tilt;
      g_status.imu_temp_c = imu_temp;
      g_status.moved = (uint8_t)(rules.shaking || rules.tilted);
      moved_in_window |= g_status.moved;
      app_unlock();
    } else if (++imu_fails % REINIT_AFTER == 0 && !(inject & INJECT_IMU)) {
      soft_i2c_recover(SOFT_I2C2);
      imu_up = imu_start();
      app_log("ICM20608: %lu failed reads in a row, new start: %s", (unsigned long)imu_fails, imu_up ? "ok" : "failed");
    }
    app_lock();
    g_status.imu_reads++;
    g_status.imu_fail += !ok;
    g_status.imu_ok = (uint8_t)ok;
    app_unlock();

    if (tick % LIGHT_EVERY_TICKS == 0)
      read_light(&lim, inject);
    tick++;
    app_heartbeat(HB_SENSOR);
  }
}

void task_env(void *arg)
{
  (void)arg;
  static events_t climate;               /* separate state: no sharing with the sensor task */
  eventlog_wait_ready(3000);
  events_init(&climate);
  int up = aht10_init();
  app_log("AHT temperature/humidity (0x38): %s", up ? aht10_variant() : "NOT FOUND, will retry");

  uint32_t tick = 0;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(ENV_PERIOD_MS));
    app_period_mark(PER_ENV);
    app_lock();
    uint32_t inject = g_status.inject;
    limits_t lim = g_status.limits;
    app_unlock();

    float t = 0.0f, rh = 0.0f;
    int ok = !(inject & INJECT_AHT) && up && aht10_measure(&t, &rh) && rh >= 0.0f && rh <= 100.0f && t > -40.0f &&
             t < 85.0f;
    if (!ok && !(inject & INJECT_AHT) && ++tick % 5 == 0)
      up = aht10_init();                 /* every 10 s while it fails */
    read_result(&climate, FAULT_BIT_AHT, ok);
    if (ok)
      events_climate(&climate, &lim, t, rh, eventlog_post);
    app_lock();
    g_status.aht_reads++;
    g_status.aht_fail += !ok;
    g_status.climate_ok = (uint8_t)ok;
    if (ok) {
      g_status.temp_c = t;
      g_status.rh = rh;
    }
    g_status.humid = (uint8_t)climate.humid.state;
    g_status.hot = (uint8_t)climate.hot.state;
    app_unlock();
  }
}
