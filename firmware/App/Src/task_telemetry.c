/*
 * task_telemetry.c - every 5 s (vTaskDelayUntil) it closes the measuring window, builds one telemetry
 * record and hands it to the net task without waiting. The sequence number counts every record made,
 * also while the network is down, so the receiver can count what is missing.
 */
#include "FreeRTOS.h"
#include "app.h"
#include "eventlog.h"
#include "task.h"
#include "utc_clock.h"

static uint32_t smallest_free_stack(void)
{
  static TaskStatus_t ts[16];
  UBaseType_t n = uxTaskGetSystemState(ts, 16, NULL);
  uint32_t least = 0xFFFFFFFFu;
  for (UBaseType_t i = 0; i < n; i++)
    if (ts[i].usStackHighWaterMark < least)
      least = ts[i].usStackHighWaterMark;
  return n ? least * sizeof(StackType_t) : 0;
}

void task_telemetry(void *arg)
{
  (void)arg;
  eventlog_wait_ready(3000);
  uint32_t seq = 0;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
    app_period_mark(PER_TELEMETRY);
    while (g_status.inject & INJECT_HANG)
      vTaskDelay(pdMS_TO_TICKS(1000));   /* watchdog test: no heartbeat from here on */

    telemetry_t t = {0};
    motion_window_t w;
    int light_n, prox_n;
    sensor_take_motion_window(&w, &t.light, &light_n, &t.proximity, &prox_n, &t.moved);
    uint32_t stack = smallest_free_stack();

    app_lock();
    t.boot = g_status.boot;
    t.faults = g_status.faults;
    t.climate_ok = g_status.climate_ok;
    t.temperature_c = g_status.temp_c;
    t.humidity_pct = g_status.rh;
    t.door_open = g_status.door_open;
    g_status.stack_min = stack;
    g_status.telemetry_made++;
    app_unlock();
    t.device_id = DEVICE_ID;
    t.seq = ++seq;
    t.ts = utc_clock_now();
    t.up_s = xTaskGetTickCount() / configTICK_RATE_HZ;
    t.light_ok = light_n > 0;
    t.prox_ok = prox_n > 0;
    t.imu_ok = w.n > 0;
    for (int k = 0; k < 3; k++) {
      t.accel[k] = w.accel[k];
      t.gyro[k] = w.gyro[k];
    }
    t.tilt_deg = w.tilt_deg;
    t.motion_rms = w.rms;
    t.motion_peak = w.peak;
    net_post_telemetry(&t);
    app_heartbeat(HB_TELEMETRY);
  }
}
