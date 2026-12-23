/*
 * task_console.c - serial command line on USART1 (115200 8N1, ST-LINK virtual COM port).
 * RX: RXNE interrupt -> stream buffer -> this task. TX: app_log (mutex-protected, blocking).
 * It prints the evidence for the report: type "help".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "eventlog.h"
#include "ir_nec.h"
#include "lcd_st7789.h"
#include "rtc_clock.h"
#include "rw007.h"
#include "sdcard.h"
#include "soft_i2c.h"
#include "stream_buffer.h"
#include "task.h"
#include "usart.h"
#include "utc_clock.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

static StreamBufferHandle_t rx_stream;
static int stream_sensors;

/* ------------------------------------------------------------------ UART RX IRQ ---- */
void USART1_IRQHandler(void)
{
  uint32_t sr = USART1->SR;
  if (sr & (USART_SR_RXNE | USART_SR_ORE)) {
    uint8_t c = (uint8_t)USART1->DR;   /* reading DR also clears ORE */
    BaseType_t woken = pdFALSE;
    if (rx_stream)
      xStreamBufferSendFromISR(rx_stream, &c, 1, &woken);
    portYIELD_FROM_ISR(woken);
  }
}

static void rx_start(void)
{
  rx_stream = xStreamBufferCreate(128, 1);
  HAL_NVIC_SetPriority(USART1_IRQn, 7, 0);
  HAL_NVIC_EnableIRQ(USART1_IRQn);
  USART1->CR1 |= USART_CR1_RXNEIE;
}

/* --------------------------------------------------------------------- commands ---- */
static void cmd_help(void)
{
  static const char *const lines[] = {
    "status                 state, sensors, outputs, network",
    "tasks                  FreeRTOS tasks: priority, state, free stack, CPU % since the last call",
    "mem                    flash, SRAM, FreeRTOS heap",
    "stats [reset]          period jitter, late periods, read errors, command latency",
    "sensors on|off         one line with all sensor values per second",
    "log [n]                newest events in flash and RAM",
    "limits                 show the event limits;  limits <name> <value> changes and stores one",
    "inventory              checks every fitted module and prints one line for each",
    "wifi on|off|scan       off = network loss test",
    "fault imu|als|aht|flash|matrix|net|hang|none   controlled failures (net: one lost connection)",
    "calib | tilt           gyro bias | present position = tilt reference",
    "time [YYYY-MM-DD HH:MM:SS]   show the clocks / set the RTC by hand",
    "beep | volume [0-15]   buzzer test (15 % is the maximum)",
    "led                    red LED 1 s, blue LED 1 s",
    "ir <hex>               send an NEC frame; the receiver on the same board should report it",
    "i2cscan | sd | lcd     single module checks (lcd takes 8 s)",
    "reboot",
  };
  for (unsigned i = 0; i < sizeof lines / sizeof lines[0]; i++)
    app_log("  %s", lines[i]);
}

static void print_sensors(const app_status_t *st)
{
  app_log("T %.2f C RH %.2f %%%s | light %.1f lux prox %.0f%s | acc %.3f %.3f %.3f g gyro %.3f %.3f %.3f rad/s tilt %.1f "
          "deg dyn %.3f g%s",
          (double)st->temp_c, (double)st->rh, st->climate_ok ? "" : " INVALID", (double)st->lux, (double)st->proximity,
          st->light_ok ? "" : " INVALID", (double)st->accel[0], (double)st->accel[1], (double)st->accel[2],
          (double)st->gyro[0], (double)st->gyro[1], (double)st->gyro[2], (double)st->tilt_deg, (double)st->dynamic_g,
          st->imu_ok ? "" : " INVALID");
}

static void cmd_status(void)
{
  app_status_t st;
  app_status_snapshot(&st);
  uint32_t ip = st.net_ip;
  app_log("ShelfGuard %s  device %s  boot %lu  uptime %lu s  last reset: %s", DEVICE_FW_VERSION, DEVICE_ID,
          (unsigned long)st.boot, (unsigned long)(xTaskGetTickCount() / 1000), app_reset_cause());
  print_sensors(&st);
  app_log("conditions: door %s, %s, %s, %s, %s; faults 0x%02lX, injected 0x%02lX", st.door_open ? "OPEN" : "closed",
          st.near ? "object NEAR" : "nothing near", st.humid ? "HUMID" : "humidity ok", st.hot ? "HOT" : "temperature ok",
          st.moved ? "MOVED" : "still", (unsigned long)st.faults, (unsigned long)st.inject);
  app_log("indicator: actual %s, requested %s, set by %s; buzzer %s; local mode %s", mode_text(st.indicator),
          mode_text(st.requested), source_text(st.source), st.buzzer ? "ON" : "OFF", st.local_mode ? "ON" : "off");
  app_log("network: %s, IP %lu.%lu.%lu.%lu, RSSI %d dBm, Wi-Fi joins %lu, MQTT connections %lu", net_state_text(st.net),
          (unsigned long)(ip & 0xFF), (unsigned long)((ip >> 8) & 0xFF), (unsigned long)((ip >> 16) & 0xFF),
          (unsigned long)(ip >> 24), st.rssi, (unsigned long)st.wifi_joins, (unsigned long)st.mqtt_connects);
  app_log("telemetry: made %lu, sent %lu, dropped %lu; commands %lu (accepted %lu, rejected %lu)",
          (unsigned long)st.telemetry_made, (unsigned long)st.telemetry_sent, (unsigned long)st.telemetry_dropped,
          (unsigned long)st.cmd_total, (unsigned long)st.cmd_accepted, (unsigned long)st.cmd_rejected);
  eventlog_report();
}

static void cmd_tasks(void)
{
  enum { MAX = 16 };
  static uint32_t last_total, last_run[MAX];
  static char last_name[MAX][configMAX_TASK_NAME_LEN];
  static TaskStatus_t ts[MAX];
  uint32_t total;
  UBaseType_t n = uxTaskGetSystemState(ts, MAX, &total);
  uint32_t dt = total - last_total;
  static const char *const states[] = {"run", "ready", "blocked", "susp", "deleted", "?"};
  app_log("%-12s %4s %-8s %12s %7s", "task", "prio", "state", "stack_free", "cpu%");
  for (UBaseType_t i = 0; i < n; i++) {
    uint32_t prev = 0;
    for (int k = 0; k < MAX; k++)
      if (strcmp(last_name[k], ts[i].pcTaskName) == 0)
        prev = last_run[k];
    app_log("%-12s %4lu %-8s %10lu B %6.2f", ts[i].pcTaskName, (unsigned long)ts[i].uxCurrentPriority,
            states[ts[i].eCurrentState < 5 ? ts[i].eCurrentState : 5], (unsigned long)ts[i].usStackHighWaterMark * 4,
            (double)(dt ? 100.0f * (float)(ts[i].ulRunTimeCounter - prev) / (float)dt : 0.0f));
  }
  for (UBaseType_t i = 0; i < n; i++) {
    strncpy(last_name[i], ts[i].pcTaskName, configMAX_TASK_NAME_LEN - 1);
    last_run[i] = ts[i].ulRunTimeCounter;
  }
  last_total = total;
  app_log("(%lu tasks; cpu%% since the previous 'tasks', first call: since boot)", (unsigned long)n);
}

static void cmd_mem(void)
{
  uint32_t data = (uint32_t)&_edata - (uint32_t)&_sdata, bss = (uint32_t)&_ebss - (uint32_t)&_sbss;
  uint32_t flash = (uint32_t)&_sidata + data - 0x08000000u;
  app_log("flash %lu B of 1048576; SRAM .data %lu + .bss %lu = %lu B of 131072", (unsigned long)flash,
          (unsigned long)data, (unsigned long)bss, (unsigned long)(data + bss));
  app_log("FreeRTOS heap (CCM) %u B: free %u B, lowest free ever %u B", (unsigned)configTOTAL_HEAP_SIZE,
          (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
}

static void cmd_stats(void)
{
  static const char *const names[PER_COUNT] = {"sensor", "env", "telemetry", "control"};
  app_log("%-10s %10s %8s %10s %10s %10s %10s %6s", "loop", "nominal", "periods", "min ms", "mean ms", "max ms",
          "jitter ms", "late");
  for (int i = 0; i < PER_COUNT; i++) {
    period_stats_t p;
    app_period_get((period_id_t)i, &p);
    app_log("%-10s %7lu ms %8lu %10.3f %10.3f %10.3f %10.3f %6lu", names[i], (unsigned long)(p.nominal_us / 1000u),
            (unsigned long)p.n, p.n ? (double)p.min_us / 1000.0 : 0.0, (double)period_mean_us(&p) / 1000.0,
            (double)p.max_us / 1000.0, (double)period_jitter_us(&p) / 1000.0, (unsigned long)p.late);
  }
  app_log("(jitter = RMS deviation from the nominal period; late = more than 10 %% over it, control: more than 100 %%)");
  latency_t l;
  app_command_latency_get(&l);
  if (l.n)
    app_log("command received -> output set and ack queued: n %lu, min %.2f, mean %.2f, max %.2f ms", (unsigned long)l.n,
            (double)l.min_us / 1000.0, l.sum_us / l.n / 1000.0, (double)l.max_us / 1000.0);
  else
    app_log("no MQTT command received yet");
  app_status_t st;
  app_status_snapshot(&st);
  app_log("reads (failed): ICM20608 %lu (%lu), AP3216C %lu (%lu), AHT %lu (%lu); I2C errors: bus2 %lu, bus3 %lu",
          (unsigned long)st.imu_reads, (unsigned long)st.imu_fail, (unsigned long)st.als_reads, (unsigned long)st.als_fail,
          (unsigned long)st.aht_reads, (unsigned long)st.aht_fail, (unsigned long)soft_i2c_errors(SOFT_I2C2),
          (unsigned long)soft_i2c_errors(SOFT_I2C3));
  rw007_stats_t w;
  rw007_get_stats(&w);
  app_log("RW007 SPI: transfers %lu, retries %lu, failures %lu, frames in %lu, out %lu", (unsigned long)w.transfers,
          (unsigned long)w.retries, (unsigned long)w.failures, (unsigned long)w.rx_frames, (unsigned long)w.tx_frames);
}

static void cmd_i2cscan(void)
{
  static const char *const bus_names[] = {"I2C2 (PF1/PF0)", "I2C3 (PE0/PE1)"};
  for (int b = 0; b < SOFT_I2C_COUNT; b++) {
    char line[96] = "";
    size_t len = 0;
    for (uint8_t a = 0x08; a < 0x78; a++)
      if (soft_i2c_probe((soft_i2c_bus_t)b, a) && len < sizeof line - 4)
        len += (size_t)snprintf(line + len, sizeof line - len, " %02X", a);
    app_log("%s:%s", bus_names[b], len ? line : " (nothing)");
  }
  app_log("expected: I2C2 10 ES8388, 1E AP3216C, 68 ICM20608; I2C3 38 AHT");
}

static void cmd_sd(void)
{
  char info[64];
  uint32_t cap;
  int ok = sdcard_probe(&cap, info, sizeof info);
  app_lock();
  g_status.sd_ok = (uint8_t)ok;
  g_status.sd_capacity_mb = cap;
  app_unlock();
  app_log("microSD (SDIO): %s", info);
}

static void cmd_time(int argc, char **argv)
{
  char buf[24];
  if (argc >= 3) {
    unsigned y, mo, d, h, mi, s;
    rtc_time_t t = {0};
    int ok = sscanf(argv[1], "%u-%u-%u", &y, &mo, &d) == 3 && sscanf(argv[2], "%u:%u:%u", &h, &mi, &s) == 3;
    if (ok) {
      t = (rtc_time_t){(uint16_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s};
      ok = rtc_clock_set(&t);
    }
    if (ok)
      rtc_clock_mark_set();
    app_log(ok ? "RTC set by hand (not used for ts)" : "usage: time 2026-12-24 08:30:00");
  }
  wall_time_t now = utc_clock_now();
  rtc_clock_format(buf, sizeof buf);
  app_log("RTC %s, source %s, %s", buf, rtc_clock_source(),
          rtc_clock_is_utc() ? "UTC from SNTP" : rtc_clock_was_set() ? "set by hand" : "NOT SET");
  app_log("ts clock: %s, %lu.%03u", utc_clock_source(), (unsigned long)now.sec, now.ms);
}

static void cmd_inventory(void)
{
  app_status_t st;
  app_status_snapshot(&st);
  app_log("AHT10/AHT2x  I2C3 0x38      : %s, %lu reads, %lu failed", st.climate_ok ? "ok" : "FAIL", (unsigned long)st.aht_reads, (unsigned long)st.aht_fail);
  app_log("AP3216C      I2C2 0x1E      : %s, %lu reads, %lu failed", st.light_ok ? "ok" : "FAIL", (unsigned long)st.als_reads, (unsigned long)st.als_fail);
  app_log("ICM20608     I2C2 0x%02X      : %s, WHO_AM_I 0x%02X, %lu reads, %lu failed", st.imu_addr, st.imu_ok ? "ok" : "FAIL", st.imu_who_am_i, (unsigned long)st.imu_reads, (unsigned long)st.imu_fail);
  app_log("ES8388 codec I2C2 0x10      : %s (not used by ShelfGuard)", soft_i2c_probe(SOFT_I2C2, 0x10) ? "answers" : "no answer");
  app_log("keys UP/DOWN/LEFT/RIGHT     : now %d %d %d %d (press them and look for 'button' lines)", bsp_key_pressed(KEY_UP), bsp_key_pressed(KEY_DOWN), bsp_key_pressed(KEY_LEFT), bsp_key_pressed(KEY_RIGHT));
  app_log("RGB matrix   PA7 TIM3 DMA   : %s (look at it: the board cannot see its own light)", st.matrix_ok ? "driver ok" : "FAIL");
  app_log("LEDs PF12/PF11, buzzer PB0  : outputs only, use 'led' and 'beep' and look/listen");
  app_log("IR           PF8 rx, PB1 tx : %lu edges, %lu frames received", (unsigned long)ir_edges_seen(), (unsigned long)ir_frames_received());
  app_log("RW007 Wi-Fi  SPI2 CS PF10   : %s", net_state_text(st.net));
  app_log("W25Q flash   SPI2 CS PB12   : %s, JEDEC %06lX, %lu MB", st.flash_ok ? "ok" : "FAIL", (unsigned long)st.flash_jedec, (unsigned long)(st.flash_size >> 20));
  char buf[24];
  rtc_clock_format(buf, sizeof buf);
  app_log("RTC          %s            : %s", rtc_clock_source(), buf);
  cmd_sd();
  app_log("LCD ST7789   FSMC           : not checked here, use 'lcd' (no picture on this board in Lab 2 and Lab 4)");
}

static void cmd_limits(int argc, char **argv)
{
  limits_t l;
  app_lock();
  l = g_status.limits;
  app_unlock();
  if (argc >= 3) {
    char *end;
    float v = strtof(argv[2], &end);
    if (*end || !limits_set(&l, argv[1], v)) {
      app_log("not accepted: unknown name, value out of range, or 'off' not below 'on'");
    } else {
      app_lock();
      g_status.limits = l;
      app_unlock();
      app_log("%s", eventlog_save_limits(&l) ? "stored in flash" : "active, but NOT stored (flash not usable)");
    }
  }
  for (int i = 0; i < LIMITS_COUNT; i++)
    app_log("  %-10s %.2f", limits_name(i), (double)limits_get(&l, i));
}

static void cmd_fault(const char *name)
{
  static const struct {
    const char *name;
    uint32_t bit;
  } list[] = {{"imu", INJECT_IMU}, {"als", INJECT_ALS}, {"aht", INJECT_AHT}, {"flash", INJECT_FLASH},
              {"hang", INJECT_HANG}, {"matrix", INJECT_MATRIX}, {"none", 0}};
  if (!strcmp(name, "net")) {
    net_drop_link();
    return;
  }
  for (unsigned i = 0; i < sizeof list / sizeof list[0]; i++) {
    if (strcmp(name, list[i].name))
      continue;
    app_lock();
    g_status.inject = list[i].bit ? g_status.inject | list[i].bit : 0;
    app_unlock();
    app_log("INJECTED faults now 0x%02lX%s", (unsigned long)g_status.inject,
            list[i].bit == INJECT_HANG ? ": the watchdog should reset the board within about 25 s" : "");
    return;
  }
  app_log("unknown fault name");
}

static void cmd_wifi(const char *arg)
{
  if (!strcmp(arg, "scan")) {
    net_request_scan();
    return;
  }
  int on = !strcmp(arg, "on");
  app_lock();
  g_status.wifi_wanted = (uint8_t)on;
  app_unlock();
  app_log("Wi-Fi %s%s", on ? "on" : "off: sensing and local control go on",
          net_has_credentials() ? "" : " (no Wi-Fi name in secrets.ini, so there is no network anyway)");
}

static void beep_once(void)
{
  /* The control task writes the buzzer every 20 ms, so the test goes through its driver directly. */
  for (int i = 0; i < 100; i++) {
    bsp_buzzer(1);
    vTaskDelay(1);
  }
  bsp_buzzer(0);
}

static void execute(char *line)
{
  char *argv[5];
  int argc = 0;
  for (char *tok = strtok(line, " \t"); tok && argc < 5; tok = strtok(NULL, " \t"))
    argv[argc++] = tok;
  if (argc == 0)
    return;
  const char *c = argv[0], *a1 = argc > 1 ? argv[1] : "";

  if (!strcmp(c, "help") || !strcmp(c, "?")) cmd_help();
  else if (!strcmp(c, "status")) cmd_status();
  else if (!strcmp(c, "tasks")) cmd_tasks();
  else if (!strcmp(c, "mem")) cmd_mem();
  else if (!strcmp(c, "stats")) {
    if (!strcmp(a1, "reset"))
      app_period_reset();
    cmd_stats();
  } else if (!strcmp(c, "sensors")) stream_sensors = !strcmp(a1, "on");
  else if (!strcmp(c, "log")) eventlog_dump(argc > 1 ? atoi(a1) : 10);
  else if (!strcmp(c, "limits")) cmd_limits(argc, argv);
  else if (!strcmp(c, "inventory")) cmd_inventory();
  else if (!strcmp(c, "wifi") && argc > 1) cmd_wifi(a1);
  else if (!strcmp(c, "fault") && argc > 1) cmd_fault(a1);
  else if (!strcmp(c, "calib")) sensor_request_recalibration();
  else if (!strcmp(c, "tilt")) sensor_request_zero_tilt();
  else if (!strcmp(c, "time")) cmd_time(argc, argv);
  else if (!strcmp(c, "i2cscan")) cmd_i2cscan();
  else if (!strcmp(c, "sd")) cmd_sd();
  else if (!strcmp(c, "ir")) {
    uint8_t code = argc > 1 ? (uint8_t)strtoul(a1, NULL, 16) : 0xA5;
    app_log("IR send, address 00 command %02X: %s", code, ir_send(0x00, code) ? "started" : "busy");
  } else if (!strcmp(c, "beep")) beep_once();
  else if (!strcmp(c, "volume")) {
    if (argc > 1)
      bsp_buzzer_volume(atoi(a1));
    app_log("buzzer volume %d %% (maximum 15)", bsp_buzzer_get_volume());
  } else if (!strcmp(c, "led")) {
    for (int led = 0; led < 2; led++) {
      app_log("%s LED on for 1 s", led ? "blue" : "red");
      for (int i = 0; i < 1000; i++) {   /* the control task refreshes the LEDs every 20 ms */
        bsp_led(led ? LED_BLUE : LED_RED, 1);
        vTaskDelay(1);
      }
    }
  } else if (!strcmp(c, "lcd")) {
    app_log("LCD id %06lX (0x8181B3 or similar expected, 0 = no answer)", (unsigned long)lcd_init());
    lcd_debug(0);
  } else if (!strcmp(c, "reboot")) {
    app_log("rebooting");
    vTaskDelay(pdMS_TO_TICKS(100));
    NVIC_SystemReset();
  } else {
    app_log("unknown command '%s', type help", c);
  }
}

void task_console(void *arg)
{
  (void)arg;
  rx_start();
  eventlog_wait_ready(3000);
  app_log("ShelfGuard %s ready, last reset: %s. Type help", DEVICE_FW_VERSION, app_reset_cause());
  char line[80];
  size_t len = 0;
  TickType_t last_print = 0;
  for (;;) {
    uint8_t ch;
    if (stream_sensors && xTaskGetTickCount() - last_print >= pdMS_TO_TICKS(1000)) {
      app_status_t st;
      last_print = xTaskGetTickCount();
      app_status_snapshot(&st);
      print_sensors(&st);
    }
    if (xStreamBufferReceive(rx_stream, &ch, 1, pdMS_TO_TICKS(stream_sensors ? 50 : 1000)) != 1)
      continue;
    if (ch == '\r' || ch == '\n') {
      if (len) {
        line[len] = 0;
        app_log("> %s", line);
        execute(line);
        len = 0;
      }
    } else if ((ch == 0x08 || ch == 0x7F) && len) {
      len--;
    } else if (ch >= 0x20 && ch < 0x7F && len < sizeof line - 1) {
      line[len++] = (char)ch;
    }
  }
}
