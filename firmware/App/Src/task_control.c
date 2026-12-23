/*
 * task_control.c - outputs, buttons and commands (20 ms loop, wakes at once for a command).
 *
 *   UP     next indicator mode (AUTO, ON, BLINK, OFF), starts LOCAL mode for 60 s
 *   DOWN   buzzer on/off, starts LOCAL mode
 *   LEFT   ends LOCAL mode now
 *   RIGHT  the present position becomes the tilt reference
 *
 * "Indicator" = the 19-LED RGB matrix. AUTO shows the shelf condition:
 *   magenta = sensor or storage fault, red blinking = moved, amber = door open, cyan = object near,
 *   blue = too humid or too hot, green = normal. The first LED is white in LOCAL mode.
 * Red LED = alarm condition. Blue LED = MQTT connected (steady), trying (slow blink), off (no network).
 *
 * "Actual" is what the driver confirms: the DMA finished the matrix frame, the buzzer timer runs. The
 * board has no light or sound feedback for them, so a broken LED would not be noticed.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "eventlog.h"
#include "ir_nec.h"
#include "queue.h"
#include "task.h"
#include "utc_clock.h"
#include "ws2812.h"

#define LOOP_MS     20
#define DEBOUNCE    2        /* equal samples in a row (40 ms) */
#define LEVEL       28       /* matrix brightness of 255: readable, not glaring */
#define FRAME_WAIT  10       /* ms to wait for the DMA */

static QueueHandle_t cmd_q;
static control_t ctl;
static int matrix_ok;

void control_init_queue(void) { cmd_q = xQueueCreate(3, sizeof(command_msg_t)); }
int control_post_command(const command_msg_t *m) { return xQueueSend(cmd_q, m, 0) == pdTRUE; }

/* ------------------------------------------------------------------------ outputs ---- */
typedef struct {
  uint8_t r, g, b;
} rgb_t;

static rgb_t auto_colour(const app_status_t *st, uint32_t now)
{
  int fast = (now / 250) % 2;
  if (st->faults)     return (rgb_t){LEVEL, 0, LEVEL};
  if (st->moved)      return (rgb_t){fast ? LEVEL * 2 : 0, 0, 0};
  if (st->door_open)  return (rgb_t){LEVEL, LEVEL / 2, 0};
  if (st->near)       return (rgb_t){0, LEVEL, LEVEL};
  if (st->humid || st->hot) return (rgb_t){0, 0, LEVEL};
  return (rgb_t){0, LEVEL / 3, 0};
}

static rgb_t indicator_colour(out_mode_t mode, const app_status_t *st, uint32_t now)
{
  switch (mode) {
  case MODE_ON:    return (rgb_t){LEVEL, LEVEL, LEVEL};
  case MODE_BLINK: return (now / 500) % 2 ? (rgb_t){0, 0, 0} : (rgb_t){LEVEL, LEVEL, LEVEL};
  case MODE_AUTO:  return auto_colour(st, now);
  default:         return (rgb_t){0, 0, 0};
  }
}

/* Shows a frame and waits until the DMA has clocked it out. Returns 1 on success. */
static int show_frame(rgb_t c, int local)
{
  ws2812_fill(c.r, c.g, c.b);
  if (local)
    ws2812_set(0, LEVEL, LEVEL, LEVEL);
  int started = 0;
  for (int i = 0; i < FRAME_WAIT; i++) {
    if (!started)
      started = ws2812_show();
    else if (!ws2812_busy())
      return 1;
    vTaskDelay(1);
  }
  return 0;
}

/* Brings the hardware to the target state and records the state that was confirmed.
 * Returns 1 if every output reached its target. */
static int apply_outputs(const app_status_t *st, uint32_t now, int force)
{
  static uint32_t shown = 0xFFFFFFFFu, last_try;
  static out_mode_t shown_mode = MODE_OFF;
  rgb_t c = indicator_colour(ctl.indicator_target, st, now);
  uint32_t key = ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b | (ctl.local_mode ? 1u << 24 : 0u);

  if (key != shown || ctl.indicator_target != shown_mode || force) {
    if (matrix_ok || force || now - last_try > 1000) {   /* a failing driver is tried once a second */
      last_try = now;
      int ok = !(st->inject & INJECT_MATRIX) && show_frame(c, ctl.local_mode);
      if (ok) {
        shown = key;
        shown_mode = ctl.indicator_target;
      }
      if (ok != matrix_ok) {
        matrix_ok = ok;
        app_lock();
        g_status.matrix_ok = (uint8_t)ok;
        g_status.faults = ok ? g_status.faults & ~FAULT_BIT_MATRIX : g_status.faults | FAULT_BIT_MATRIX;
        app_unlock();
        app_log("RGB matrix: %s", ok ? "working" : "driver failure, the indicator keeps its old state");
        net_status_changed();
      }
    }
  }

  /* Buzzer: 150 ms beep per second while the alert is on. */
  int beep = ctl.buzzer_target && (now - ctl.buzzer_since_ms) % 1000 < 150;
  bsp_buzzer(beep);
  int buzzer_actual = ctl.buzzer_actual;
  if (!ctl.buzzer_target)
    buzzer_actual = bsp_buzzer_active();                 /* 0 once the timer output is silent */
  else if (beep)
    buzzer_actual = bsp_buzzer_active();

  int changed = control_set_actual(&ctl, shown_mode, buzzer_actual);
  static int was_local;
  if (changed || was_local != ctl.local_mode) {
    was_local = ctl.local_mode;
    net_status_changed();
  }
  app_lock();
  g_status.indicator = ctl.indicator_actual;
  g_status.requested = ctl.indicator_requested;
  g_status.buzzer = (uint8_t)ctl.buzzer_actual;
  g_status.local_mode = (uint8_t)ctl.local_mode;
  g_status.source = ctl.source;
  app_unlock();
  return matrix_ok && shown_mode == ctl.indicator_target && ctl.buzzer_actual == ctl.buzzer_target;
}

static void update_leds(const app_status_t *st, uint32_t now)
{
  bsp_led(LED_RED, st->faults || st->moved || st->humid || st->hot);
  if (st->net == NET_MQTT_UP)
    bsp_led(LED_BLUE, 1);
  else if (st->net == NET_DISABLED || st->net == NET_OFF_BY_USER)
    bsp_led(LED_BLUE, 0);
  else
    bsp_led(LED_BLUE, (now / 500) % 2 == 0);
}

/* ------------------------------------------------------------------------ buttons ---- */
static int key_down(bsp_key_t k)   /* 1 once per press */
{
  static uint8_t stable[KEY_COUNT], count[KEY_COUNT];
  uint8_t raw = (uint8_t)bsp_key_pressed(k);
  if (raw == stable[k]) {
    count[k] = 0;
    return 0;
  }
  if (++count[k] < DEBOUNCE)
    return 0;
  stable[k] = raw;
  count[k] = 0;
  return raw;
}

static void poll_keys(uint32_t now)
{
  int was_local = ctl.local_mode;
  if (key_down(KEY_UP)) {
    control_local_indicator_next(&ctl, now);
    app_log("button UP: indicator %s (local)", mode_text(ctl.indicator_target));
  }
  if (key_down(KEY_DOWN)) {
    control_local_buzzer_toggle(&ctl, now);
    app_log("button DOWN: buzzer %s (local)", ctl.buzzer_target ? "ON" : "OFF");
  }
  if (key_down(KEY_LEFT)) {
    control_local_release(&ctl);
    app_log("button LEFT: remote control allowed again");
  }
  if (key_down(KEY_RIGHT)) {
    sensor_request_zero_tilt();
    app_log("button RIGHT: this position is the new tilt reference");
  }
  if (ctl.local_mode && !was_local)
    eventlog_post(EV_LOCAL_MODE, (float)(LOCAL_OVERRIDE_MS / 1000u));
}

/* ----------------------------------------------------------------------- commands ---- */
static void handle_command(const command_msg_t *m)
{
  command_t cmd;
  uint32_t now = xTaskGetTickCount();
  cmd_status_t s = m->len > CMD_MAX_PAYLOAD ? CMD_TOO_LONG : CMD_OK;
  cmd_status_t parsed = command_parse(m->target, m->payload, m->len > CMD_MAX_PAYLOAD ? CMD_MAX_PAYLOAD : m->len, &cmd);
  if (s == CMD_OK)
    s = parsed;

  ack_t a = control_command(&ctl, s, &cmd, m->retained, now);
  app_status_t st;
  app_status_snapshot(&st);
  int reached = apply_outputs(&st, now, a.accepted);
  if (a.accepted && !reached)
    control_ack_output_failed(&ctl, &a);

  app_lock();
  g_status.cmd_total++;
  g_status.cmd_accepted += a.accepted != 0;
  g_status.cmd_rejected += !a.accepted;
  app_unlock();
  if (a.send) {
    ack_msg_t out;
    if (!msg_ack(out.json, sizeof out.json, DEVICE_ID, &a, mode_text(ctl.indicator_actual),
                 ctl.buzzer_actual ? "ON" : "OFF", utc_clock_now()) || !net_post_ack(&out))
      app_log("ack for %s was lost (queue full)", a.id);
    app_command_latency_add(bsp_micros() - m->t_us);
  }
  app_log("command %s on %s: %s%s%s -> indicator %s, buzzer %s", a.send ? a.id : "(no id)",
          m->target == TARGET_INDICATOR ? "indicator" : "buzzer", a.accepted ? "accepted" : "rejected",
          a.reason[0] ? ", " : "", a.reason, mode_text(ctl.indicator_actual), ctl.buzzer_actual ? "ON" : "OFF");
  net_status_changed();
}

/* --------------------------------------------------------------------------- task ---- */
void task_control(void *arg)
{
  (void)arg;
  static command_msg_t m;                /* 0.5 KB: not on the stack */
  control_init(&ctl);
  matrix_ok = ws2812_init();
  app_lock();
  g_status.matrix_ok = (uint8_t)matrix_ok;
  if (!matrix_ok)
    g_status.faults |= FAULT_BIT_MATRIX;
  app_unlock();
  app_log("RGB matrix (19 x WS2812B): %s; start state: indicator AUTO, buzzer OFF", matrix_ok ? "ok" : "FAILED");
  vTaskDelay(pdMS_TO_TICKS(5));

  uint32_t last_wd = 0;
  TickType_t next = xTaskGetTickCount() + pdMS_TO_TICKS(LOOP_MS);
  for (;;) {
    TickType_t now = xTaskGetTickCount();
    TickType_t wait = (int32_t)(next - now) > 0 ? next - now : 0;
    if (xQueueReceive(cmd_q, &m, wait) == pdTRUE) {
      handle_command(&m);
      app_heartbeat(HB_CONTROL);
      if ((int32_t)(next - xTaskGetTickCount()) > 0)
        continue;                        /* the periodic part is not due yet */
    }
    now = xTaskGetTickCount();
    next = (int32_t)(now - next) > LOOP_MS ? now + pdMS_TO_TICKS(LOOP_MS) : next + pdMS_TO_TICKS(LOOP_MS);
    app_period_mark(PER_CONTROL);

    poll_keys(now);
    if (control_tick(&ctl, now))
      net_status_changed();
    app_status_t st;
    app_status_snapshot(&st);
    apply_outputs(&st, now, 0);
    update_leds(&st, now);

    ir_code_t ir;
    while (ir_receive(&ir, 0))
      app_log("IR frame: address %02X command %02X%s%s", ir.address, ir.command, ir.repeat ? " (repeat)" : "",
              ir.valid ? "" : " (check bytes wrong)");

    app_heartbeat(HB_CONTROL);
    if (now - last_wd >= 1000) {
      last_wd = now;
      app_watchdog_service();
    }
  }
}
