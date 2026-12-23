/*
 * events.h - turns readings into events. Hardware independent.
 * Every level event uses two thresholds (hysteresis) and must persist, so noise near a limit does not
 * create a stream of events.
 */
#ifndef EVENTS_H
#define EVENTS_H

#include <stdint.h>

#include "event_limits.h"

typedef enum {
  EV_NONE = 0, EV_DOOR_OPEN, EV_DOOR_CLOSED, EV_MOVED, EV_NEAR, EV_HUMID, EV_HOT, EV_NORMAL,
  EV_SENSOR_FAULT, EV_SENSOR_OK, EV_LOCAL_MODE, EV_BOOT, EV_TYPE_COUNT
} event_type_t;

const char *event_text(uint8_t type);

/* Fault bits: used in "faults" and as the value of sensor_fault / sensor_ok. */
#define FAULT_BIT_AHT     (1u << 0)
#define FAULT_BIT_AP3216C (1u << 1)
#define FAULT_BIT_IMU     (1u << 2)
#define FAULT_BIT_FLASH   (1u << 3)
#define FAULT_BIT_MATRIX  (1u << 4)

#define LEVEL_PERSIST     2       /* readings in a row (light, proximity, temperature, humidity) */
#define FAILS_FOR_FAULT   3       /* failed reads in a row before a sensor is reported as faulty */
#define MOVED_HOLD_MS     5000u   /* one "moved" event per 5 s of movement */

typedef struct {
  int state;       /* 0 or 1 */
  int count;       /* readings in a row that ask for the other state */
} level_t;

typedef struct {
  level_t door, near, humid, hot;
  int door_known;
  int fails[3];
  uint32_t faults;                /* sensor bits */
  int shaking, tilted;            /* either one: the shelf counts as moved */
  uint32_t shaken_at_ms;
} events_t;

typedef void (*event_sink_t)(event_type_t type, float value);

void events_init(events_t *e);
void events_light(events_t *e, const limits_t *l, float lux, event_sink_t sink);
void events_proximity(events_t *e, const limits_t *l, float counts, event_sink_t sink);
void events_climate(events_t *e, const limits_t *l, float temp_c, float rh, event_sink_t sink);
/* Call for each 50 Hz sample. Returns 1 when a new "moved" event was raised. */
int events_motion(events_t *e, const limits_t *l, float dynamic_g, float tilt_deg, uint32_t now_ms, event_sink_t sink);
/* One read result per sensor (one FAULT_BIT_...). */
void events_read_result(events_t *e, uint32_t sensor_bit, int ok, event_sink_t sink);

#endif
