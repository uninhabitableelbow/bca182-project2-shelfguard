/*
 * task_net.c - Wi-Fi and MQTT (topics and rules: docs/contract.md).
 *
 * Everything that can wait for the network happens in this task. Other tasks hand over their data with
 * a zero-timeout queue send, so a dead network never delays sensing or the buttons.
 *   telemetry  QoS 0, newest record only: old values are not sent late, the gap in "seq" shows the loss
 *   event      QoS 1, from the flash log, marked as sent only after the PUBACK: survives an outage
 *   ack        QoS 1, first in line
 *   status     QoS 1, retained, on change and every 30 s; last will "offline"
 * Reconnect: back-off 1, 2, 4 ... 30 s. After 4 failed Wi-Fi joins the RW007 module is reset.
 */
#include <string.h>

#include "Driver_WiFi.h"
#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "eventlog.h"
#include "lwip/apps/sntp.h"
#include "lwip/tcpip.h"
#include "mqtt_link.h"
#include "p2_secrets.h"          /* written into the build folder by scripts/secrets_header.py */
#include "queue.h"
#include "rw007.h"
#include "task.h"
#include "utc_clock.h"
#include "wifi_netif.h"

#define BASE            "bca182/" DEVICE_ID "/"
#define TOPIC_TELEMETRY BASE "telemetry"
#define TOPIC_EVENT     BASE "event"
#define TOPIC_STATUS    BASE "status"
#define TOPIC_ACK       BASE "ack"
#define TOPIC_CMD_IND   BASE "cmd/indicator"
#define TOPIC_CMD_BUZ   BASE "cmd/buzzer"

#define JOINS_BEFORE_RESET 4
#define PUBACK_TIMEOUT_MS  10000u
#define TELEMETRY_MAX_AGE  4000u    /* ms: older records are dropped, see above */

extern ARM_DRIVER_WIFI Driver_WiFi0;

typedef struct {
  telemetry_t t;
  uint32_t made_at;
} telemetry_item_t;

static QueueHandle_t telemetry_q, ack_q;
static volatile int status_due, scan_due, drop_link;
static char json[MSG_MAX + 1];

int net_has_credentials(void) { return P2_WIFI_SSID[0] != 0 && P2_BROKER_HOST[0] != 0; }
void net_request_scan(void) { scan_due = 1; }
void net_drop_link(void) { drop_link = 1; }
void net_status_changed(void) { status_due = 1; }

void net_init(void)
{
  telemetry_q = xQueueCreate(1, sizeof(telemetry_item_t));
  ack_q = xQueueCreate(6, sizeof(ack_msg_t));
}

int net_post_ack(const ack_msg_t *a) { return xQueueSend(ack_q, a, 0) == pdTRUE; }

void net_post_telemetry(const telemetry_t *t)
{
  telemetry_item_t it = {*t, xTaskGetTickCount()}, old;
  if (xQueueReceive(telemetry_q, &old, 0) == pdTRUE) {
    app_lock();
    g_status.telemetry_dropped++;
    app_unlock();
  }
  xQueueSend(telemetry_q, &it, 0);
}

static void set_state(net_state_t s)
{
  app_lock();
  g_status.net = s;
  app_unlock();
}

static int wanted(void) { return g_status.wifi_wanted; }

/* ----------------------------------------------------------------------- sending ---- */
static int publish(const char *topic, size_t len, int qos, int retain, uint16_t *id)
{
  if (len == 0) {
    app_log("message for %s did not fit and was not sent", topic);
    return 0;
  }
  return mqtt_link_publish(topic, json, len, qos, retain, id);
}

static int send_status(void)
{
  app_status_t st;
  app_status_snapshot(&st);
  status_msg_t m = {
    .device_id = DEVICE_ID, .fw = DEVICE_FW_VERSION,
    .indicator = mode_text(st.indicator), .requested = mode_text(st.requested),
    .buzzer = st.buzzer ? "ON" : "OFF", .source = source_text(st.source), .local_mode = st.local_mode,
    .boot = st.boot, .up_s = xTaskGetTickCount() / configTICK_RATE_HZ, .faults = st.faults,
    .ts = utc_clock_now(), .rssi = st.rssi, .heap_min = xPortGetMinimumEverFreeHeapSize(),
    .stack_min = st.stack_min, .late = app_late_total(),
    .reconnects = st.mqtt_connects ? st.mqtt_connects - 1 : 0};
  return publish(TOPIC_STATUS, msg_status(json, sizeof json, &m), 1, 1, NULL);
}

static int send_acks(void)
{
  ack_msg_t a;
  while (xQueueReceive(ack_q, &a, 0) == pdTRUE)
    if (mqtt_link_publish(TOPIC_ACK, a.json, strlen(a.json), 1, 0, NULL) != 0)
      return -1;
  return 0;
}

static int send_telemetry(void)
{
  telemetry_item_t it;
  if (xQueueReceive(telemetry_q, &it, 0) != pdTRUE)
    return 0;
  int fresh = xTaskGetTickCount() - it.made_at <= pdMS_TO_TICKS(TELEMETRY_MAX_AGE);
  int r = fresh ? publish(TOPIC_TELEMETRY, msg_telemetry(json, sizeof json, &it.t), 0, 0, NULL) : 0;
  app_lock();
  if (fresh && r == 0)
    g_status.telemetry_sent++;
  else
    g_status.telemetry_dropped++;
  app_unlock();
  return r;
}

/* One event at a time: send, wait for the PUBACK (without blocking), mark it in flash, next one. */
typedef struct {
  int waiting;
  uint16_t packet_id;
  uint32_t handle, sent_at;
} in_flight_t;

static int send_events(in_flight_t *f)
{
  if (f->waiting) {
    if (mqtt_link_is_acked(f->packet_id)) {
      eventlog_mark_sent(f->handle);
      f->waiting = 0;
    } else if (xTaskGetTickCount() - f->sent_at > pdMS_TO_TICKS(PUBACK_TIMEOUT_MS)) {
      app_log("MQTT: no PUBACK for an event within 10 s, reconnecting");
      return -1;
    } else {
      return 0;
    }
  }
  event_rec_t r;
  if (eventlog_pending() == 0 || !eventlog_next_unsent(&r, &f->handle))
    return 0;
  uint32_t now = xTaskGetTickCount();
  event_msg_t e = {.device_id = DEVICE_ID, .boot = r.boot, .seq = r.seq, .ts = {r.utc_s, r.utc_ms},
                   .age_ms = r.boot == g_status.boot ? (int32_t)(now - r.uptime_ms) : -1,
                   .type = event_text(r.type), .value = r.value};
  if (e.ts.sec == 0 && e.age_ms >= 0)
    e.ts = utc_clock_at(r.uptime_ms);     /* the clock was set after the event */
  if (publish(TOPIC_EVENT, msg_event(json, sizeof json, &e), 1, 0, &f->packet_id) != 0)
    return -1;
  f->waiting = 1;
  f->sent_at = now;
  return 0;
}

/* --------------------------------------------------------------------- receiving ---- */
static int topic_is(const char *topic, size_t len, const char *want)
{
  return len == strlen(want) && memcmp(topic, want, len) == 0;
}

static void on_message(const char *topic, size_t topic_len, const char *payload, size_t len, int retained)
{
  static command_msg_t m;
  if (topic_is(topic, topic_len, TOPIC_CMD_IND))
    m.target = TARGET_INDICATOR;
  else if (topic_is(topic, topic_len, TOPIC_CMD_BUZ))
    m.target = TARGET_BUZZER;
  else
    return;
  m.t_us = bsp_micros();
  m.retained = (uint8_t)retained;
  m.len = (uint16_t)len;
  memcpy(m.payload, payload, len < sizeof m.payload ? len : sizeof m.payload);
  if (!control_post_command(&m))
    app_log("command dropped: the control task has 3 commands waiting");
}

/* -------------------------------------------------------------------- connection ---- */
static void start_sntp(void *arg)
{
  (void)arg;
  sntp_setoperatingmode(SNTP_OPMODE_POLL);
  sntp_setservername(0, "pool.ntp.org");
  sntp_init();
}

/* Waits, but reacts within 250 ms to the console and keeps the queues from ageing. */
static void pause_ms(uint32_t ms)
{
  int was = wanted();
  for (uint32_t t = 0; t < ms && wanted() == was && !scan_due; t += 250)
    vTaskDelay(pdMS_TO_TICKS(250));
}

static void run_session(void)
{
  in_flight_t event = {0};
  uint32_t last_status = 0, last_rssi = xTaskGetTickCount();
  ack_msg_t old;
  while (xQueueReceive(ack_q, &old, 0) == pdTRUE) {
  }                                       /* acks of the previous connection: nobody waits for them */
  status_due = 1;
  drop_link = 0;
  while (Driver_WiFi0.IsConnected() && wanted()) {
    if (mqtt_link_poll() != 0)            /* commands arrive here; waits 20 ms at most */
      return;
    if (send_acks() != 0)
      return;
    uint32_t now = xTaskGetTickCount();
    if ((status_due && now - last_status >= 200) || now - last_status >= pdMS_TO_TICKS(STATUS_PERIOD_MS)) {
      status_due = 0;
      last_status = now;
      if (send_status() != 0)
        return;
    }
    if (send_telemetry() != 0 || send_events(&event) != 0)
      return;
    if (now - last_rssi > pdMS_TO_TICKS(30000)) {
      last_rssi = now;
      int rssi = rw007_get_rssi();
      app_lock();
      g_status.rssi = (int16_t)rssi;
      app_unlock();
      utc_clock_service();
    }
    if (scan_due) {
      scan_due = 0;
      wifi_netif_scan(NULL, NULL);
    }
    if (drop_link) {
      app_log("fault injection: MQTT socket closed without DISCONNECT");
      return;
    }
  }
  if (!wanted()) {                        /* switched off on purpose: say so before leaving */
    size_t n = msg_offline(json, sizeof json, DEVICE_ID);
    publish(TOPIC_STATUS, n, 1, 1, NULL);
    mqtt_link_close(1);
  }
}

static int join(const ARM_WIFI_CONFIG_t *cfg)
{
  set_state(NET_JOINING);
  app_log("Wi-Fi: joining the network from secrets.ini");
  int32_t r = Driver_WiFi0.Activate(0, cfg);
  if (r != ARM_DRIVER_OK) {
    app_log("Wi-Fi: %s", r == ARM_DRIVER_ERROR_TIMEOUT ? "joined, but no IP address from DHCP" : "join failed");
    return 0;
  }
  uint32_t ip;
  int rssi = rw007_get_rssi();
  wifi_netif_get_addr(&ip, NULL, NULL, NULL);
  app_lock();
  g_status.net_ip = ip;
  g_status.rssi = (int16_t)rssi;
  g_status.wifi_joins++;
  app_unlock();
  app_log("Wi-Fi: connected, IP %lu.%lu.%lu.%lu, RSSI %d dBm", (unsigned long)(ip & 0xFF),
          (unsigned long)((ip >> 8) & 0xFF), (unsigned long)((ip >> 16) & 0xFF), (unsigned long)(ip >> 24), rssi);
  static int sntp_started;
  if (!sntp_started && tcpip_callback(start_sntp, NULL) == ERR_OK)
    sntp_started = 1;
  return 1;
}

void task_net(void *arg)
{
  (void)arg;
  static char will[96];
  backoff_t backoff;
  backoff_reset(&backoff);
  eventlog_wait_ready(3000);

  Driver_WiFi0.Initialize(NULL);
  while (Driver_WiFi0.PowerControl(ARM_POWER_FULL) != ARM_DRIVER_OK) {
    app_log("Wi-Fi module (RW007, SPI2) did not start; sensing and local control go on, next try in 30 s");
    set_state(NET_RETRY);
    vTaskDelay(pdMS_TO_TICKS(30000));
  }

  ARM_WIFI_CONFIG_t wifi = {0};
  wifi.ssid = P2_WIFI_SSID;
  wifi.pass = P2_WIFI_PASSWORD;
  wifi.security = P2_WIFI_PASSWORD[0] ? ARM_WIFI_SECURITY_WPA2 : ARM_WIFI_SECURITY_OPEN;
  wifi.wps_method = ARM_WIFI_WPS_METHOD_NONE;
  msg_offline(will, sizeof will, DEVICE_ID);
  const mqtt_link_config_t broker = {P2_BROKER_HOST, P2_BROKER_PORT, DEVICE_ID, P2_MQTT_USER, P2_MQTT_PASSWORD,
                                     TOPIC_STATUS, will};
  static const char *const cmd_topics[] = {TOPIC_CMD_IND, TOPIC_CMD_BUZ};
  if (!net_has_credentials())
    app_log("no Wi-Fi name or server address in secrets.ini: running without network ('wifi scan' works)");

  int failed_joins = 0;
  for (;;) {
    if (scan_due) {
      scan_due = 0;
      wifi_netif_scan(NULL, NULL);
    }
    if (!net_has_credentials() || !wanted()) {
      set_state(net_has_credentials() ? NET_OFF_BY_USER : NET_DISABLED);
      if (Driver_WiFi0.IsConnected()) {
        Driver_WiFi0.Deactivate(0);
        app_log("Wi-Fi: off (console)");
      }
      backoff_reset(&backoff);
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    if (!Driver_WiFi0.IsConnected()) {
      if (!join(&wifi)) {
        set_state(NET_RETRY);
        if (++failed_joins % JOINS_BEFORE_RESET == 0)
          app_log("Wi-Fi: module reset after %d failed joins: %s", failed_joins, rw007_reset() == 0 ? "ok" : "failed");
        pause_ms(backoff_next(&backoff));
        continue;
      }
      failed_joins = 0;
    }
    set_state(NET_CONNECTED);
    if (mqtt_link_connect(&broker, on_message) != 0 || mqtt_link_subscribe(cmd_topics, 2) != 0) {
      mqtt_link_close(0);
      set_state(NET_RETRY);
      pause_ms(backoff_next(&backoff));
      continue;
    }
    app_lock();
    g_status.mqtt_connects++;
    app_unlock();
    set_state(NET_MQTT_UP);
    uint32_t up_since = xTaskGetTickCount();
    run_session();
    mqtt_link_close(0);
    set_state(NET_RETRY);
    app_log("network: session ended after %lu s, sensing and local control go on",
            (unsigned long)((xTaskGetTickCount() - up_since) / 1000));
    if (xTaskGetTickCount() - up_since > pdMS_TO_TICKS(10000))
      backoff_reset(&backoff);            /* it was a working session: try again quickly */
    pause_ms(backoff_next(&backoff));
  }
}
