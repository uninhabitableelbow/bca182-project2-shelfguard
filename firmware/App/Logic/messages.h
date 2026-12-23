/*
 * messages.h - the JSON payloads of docs/contract.md. Hardware independent.
 * Every function returns the length, or 0 if the text did not fit (then nothing must be sent).
 */
#ifndef MESSAGES_H
#define MESSAGES_H

#include <stddef.h>
#include <stdint.h>

#include "control.h"

#define MSG_MAX 512

/* UTC time in ms, split because newlib-nano printf has no 64-bit support. sec = 0: clock not set. */
typedef struct {
  uint32_t sec;
  uint16_t ms;
} wall_time_t;

typedef struct {
  const char *device_id;
  uint32_t boot, seq, up_s, faults;
  wall_time_t ts;
  int climate_ok, light_ok, prox_ok, imu_ok;   /* 0: the fields are sent as null */
  float temperature_c, humidity_pct, light, proximity;
  float accel[3], gyro[3], tilt_deg, motion_rms, motion_peak;
  int door_open, moved;
} telemetry_t;
size_t msg_telemetry(char *buf, size_t size, const telemetry_t *t);

typedef struct {
  const char *device_id;
  uint32_t boot, seq;
  wall_time_t ts;
  int32_t age_ms;                              /* time since the event, -1 = unknown (earlier boot) */
  const char *type;
  float value;
} event_msg_t;
size_t msg_event(char *buf, size_t size, const event_msg_t *e);

typedef struct {
  const char *device_id, *fw;
  const char *indicator, *requested, *buzzer, *source;
  int local_mode;
  uint32_t boot, up_s, faults;
  wall_time_t ts;
  int rssi;
  uint32_t heap_min, stack_min, late, reconnects;
} status_msg_t;
size_t msg_status(char *buf, size_t size, const status_msg_t *s);
size_t msg_offline(char *buf, size_t size, const char *device_id);   /* also the MQTT last will */

size_t msg_ack(char *buf, size_t size, const char *device_id, const ack_t *a, const char *indicator,
               const char *buzzer, wall_time_t ts);

#endif
