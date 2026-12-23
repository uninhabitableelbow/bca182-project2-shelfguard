/*
 * app.h - ShelfGuard application: shared state, task entry points, queues.
 *
 * Task overview (FreeRTOS priority; a higher number runs first):
 *   sensor    45  every 20 ms (vTaskDelayUntil)    ICM20608 at 50 Hz, AP3216C every 1 s, event rules
 *   control   33  every 20 ms or a command         command checks, buttons, matrix, LEDs, buzzer, watchdog
 *   net       28  20 ms poll while connected       Wi-Fi, MQTT, commands in, telemetry/events/acks out
 *   env       26  every 2 s (vTaskDelayUntil)      AHT temperature and humidity
 *   telemetry 24  every 5 s (vTaskDelayUntil)      takes the aggregates and queues one telemetry message
 *   console   22  UART RX stream buffer            diagnostics and evidence commands
 *   logger    20  event queue                      event log and send buffer in SPI flash
 * Library tasks: wifi_xfer 40, wifi_handle 32 (RW007 driver), tcpip 40 (lwIP), Tmr Svc 2, IDLE 0.
 * Only net waits for the network. Every hand-over to it is a queue send with a zero timeout.
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>

#include "command.h"
#include "control.h"
#include "events.h"
#include "event_limits.h"
#include "messages.h"
#include "motion.h"
#include "timing.h"

#define DEVICE_ID         "shelfguard-7c2e"
#define DEVICE_FW_VERSION "p2-1.0"

#define SENSOR_PERIOD_MS    20
#define LIGHT_EVERY_TICKS   50      /* 1 s */
#define ENV_PERIOD_MS       2000
#define TELEMETRY_PERIOD_MS 5000
#define STATUS_PERIOD_MS    30000

/* ---------------------------------------------------------------- start-up and faults ---- */
void app_boot_mark(const char *text);   /* polled UART line, safe before the scheduler and in faults */
void app_fault_dump(const uint32_t *frame);
void app_boot_report_previous(void);
void app_init(void);   /* creates every queue, mutex and task (called from MX_FREERTOS_Init) */
const char *app_reset_cause(void);

void task_sensor(void *arg);
void task_env(void *arg);
void task_telemetry(void *arg);
void task_control(void *arg);
void task_net(void *arg);
void task_logger(void *arg);
void task_console(void *arg);

/* ------------------------------------------------------------------- shared status ---- */
typedef enum { NET_DISABLED = 0, NET_STARTING, NET_JOINING, NET_CONNECTED, NET_MQTT_UP, NET_RETRY, NET_OFF_BY_USER } net_state_t;
const char *net_state_text(net_state_t s);

/* Fault injection for controlled tests (console "fault ..."). */
#define INJECT_IMU    (1u << 0)
#define INJECT_ALS    (1u << 1)
#define INJECT_AHT    (1u << 2)
#define INJECT_FLASH  (1u << 3)
#define INJECT_HANG   (1u << 4)   /* the telemetry task stops: watchdog test */
#define INJECT_MATRIX (1u << 5)   /* the LED matrix driver reports a failure */

typedef struct {
  uint32_t inject;
  limits_t limits;
  uint32_t boot;                    /* boot counter from the settings store */

  /* latest readings */
  float accel[3], gyro[3], dynamic_g, tilt_deg, imu_temp_c;
  float lux, proximity;
  uint16_t ir_raw;
  uint8_t light_ok, prox_ok, imu_ok, climate_ok;
  float temp_c, rh;
  uint8_t imu_who_am_i, imu_addr;
  uint32_t imu_reads, imu_fail, als_reads, als_fail, aht_reads, aht_fail;

  /* conditions from the event rules */
  uint8_t door_open, near, humid, hot, moved;
  uint32_t faults;                  /* FAULT_BIT_... */

  /* outputs (written by the control task) */
  out_mode_t indicator, requested;
  uint8_t buzzer, local_mode;
  source_t source;
  uint32_t cmd_total, cmd_accepted, cmd_rejected;

  /* modules */
  uint8_t matrix_ok, flash_ok, sd_ok;
  uint32_t flash_jedec, flash_size, sd_capacity_mb;

  /* network (written by the net task) */
  net_state_t net;
  uint32_t net_ip;                  /* network byte order */
  int16_t rssi;
  uint32_t telemetry_made, telemetry_sent, telemetry_dropped, mqtt_connects, wifi_joins;
  uint8_t wifi_wanted;              /* console "wifi on/off" */

  uint32_t stack_min;               /* smallest free stack of all tasks, bytes */
} app_status_t;

extern app_status_t g_status;
void app_lock(void);                /* short copy-in / copy-out sections only */
void app_unlock(void);
void app_status_snapshot(app_status_t *out);

/* ------------------------------------------------------------------- messages between tasks ---- */
typedef struct {
  cmd_target_t target;
  uint8_t retained;
  uint32_t t_us;                    /* arrival time */
  uint16_t len;                     /* real length, may be above CMD_MAX_PAYLOAD */
  char payload[CMD_MAX_PAYLOAD];
} command_msg_t;
int control_post_command(const command_msg_t *m);     /* net -> control; 0 if the queue is full */

typedef struct {
  char json[288];
} ack_msg_t;
int net_post_ack(const ack_msg_t *a);                 /* control -> net */
void net_post_telemetry(const telemetry_t *t);        /* telemetry -> net, keeps the newest */
void net_status_changed(void);                        /* publish the status soon */
void net_request_scan(void);
void net_drop_link(void);                             /* console "fault net": closes the MQTT socket */
int net_has_credentials(void);
void net_init(void);
void control_init_queue(void);

/* --------------------------------------------------------------------- measurements ---- */
typedef enum { PER_SENSOR = 0, PER_ENV, PER_TELEMETRY, PER_CONTROL, PER_COUNT } period_id_t;
void app_period_mark(period_id_t id);
void app_period_get(period_id_t id, period_stats_t *out);
void app_period_reset(void);
uint32_t app_late_total(void);                        /* late periods of sensor, env and telemetry */

typedef struct {
  uint32_t n, last_us, min_us, max_us;
  double sum_us;
} latency_t;
void app_command_latency_add(uint32_t us);            /* MQTT command received -> ack queued */
void app_command_latency_get(latency_t *out);

/* ------------------------------------------------------------------------- watchdog ---- */
#define HB_SENSOR    (1u << 0)
#define HB_CONTROL   (1u << 1)
#define HB_TELEMETRY (1u << 2)
void app_heartbeat(uint32_t bit);
void app_watchdog_service(void);                      /* called by control once per second */

/* -------------------------------------------------------------------------- sensors ---- */
void sensor_take_motion_window(motion_window_t *w, float *light_mean, int *light_n, float *prox_max, int *prox_n,
                               int *moved);
void sensor_request_recalibration(void);
void sensor_request_zero_tilt(void);

#endif /* APP_H */
