/* events.c - see events.h */
#include "events.h"

#include <string.h>

static const char *const text[EV_TYPE_COUNT] = {
  "none", "door_open", "door_closed", "moved", "near", "humid", "hot", "normal",
  "sensor_fault", "sensor_ok", "local_mode", "boot"};

const char *event_text(uint8_t type) { return type < EV_TYPE_COUNT ? text[type] : "?"; }

void events_init(events_t *e) { memset(e, 0, sizeof *e); }

/* Returns 1 when the state changed. */
static int level_update(level_t *s, float value, float on, float off)
{
  int wants_change = s->state ? value <= off : value >= on;
  if (!wants_change) {
    s->count = 0;
    return 0;
  }
  if (++s->count < LEVEL_PERSIST)
    return 0;
  s->state = !s->state;
  s->count = 0;
  return 1;
}

void events_light(events_t *e, const limits_t *l, float lux, event_sink_t sink)
{
  e->door_known = 1;
  if (level_update(&e->door, lux, l->door_open_lux, l->door_close_lux))
    sink(e->door.state ? EV_DOOR_OPEN : EV_DOOR_CLOSED, lux);
}

void events_proximity(events_t *e, const limits_t *l, float counts, event_sink_t sink)
{
  if (level_update(&e->near, counts, l->near_on, l->near_off) && e->near.state)
    sink(EV_NEAR, counts);
}

void events_climate(events_t *e, const limits_t *l, float temp_c, float rh, event_sink_t sink)
{
  int was_bad = e->humid.state || e->hot.state;
  if (level_update(&e->humid, rh, l->humid_on, l->humid_off) && e->humid.state)
    sink(EV_HUMID, rh);
  if (level_update(&e->hot, temp_c, l->hot_on, l->hot_off) && e->hot.state)
    sink(EV_HOT, temp_c);
  if (was_bad && !e->humid.state && !e->hot.state)
    sink(EV_NORMAL, rh);
}

int events_motion(events_t *e, const limits_t *l, float dynamic_g, float tilt_deg, uint32_t now_ms, event_sink_t sink)
{
  int was_moving = e->shaking || e->tilted;
  int raised = 0;

  if (dynamic_g >= l->moved_g) {
    raised = !e->shaking;
    e->shaking = 1;
    e->shaken_at_ms = now_ms;    /* still moving: extend the hold time */
  } else if (e->shaking && now_ms - e->shaken_at_ms >= MOVED_HOLD_MS) {
    e->shaking = 0;
  }
  if (raised) {
    sink(EV_MOVED, dynamic_g);
  }
  /* A shelf that stays tilted raises one event, not one every 5 s: the tilt must go back first. */
  if (!e->tilted && tilt_deg >= l->moved_tilt_deg) {
    e->tilted = 1;
    if (!was_moving && !raised) {   /* a slow tilt without a shake */
      sink(EV_MOVED, tilt_deg);
      raised = 1;
    }
  } else if (e->tilted && tilt_deg < 0.8f * l->moved_tilt_deg) {
    e->tilted = 0;
  }
  return raised;
}

void events_read_result(events_t *e, uint32_t sensor_bit, int ok, event_sink_t sink)
{
  int i = sensor_bit == FAULT_BIT_AHT ? 0 : sensor_bit == FAULT_BIT_AP3216C ? 1 : 2;
  if (ok) {
    e->fails[i] = 0;
    if (e->faults & sensor_bit) {
      e->faults &= ~sensor_bit;
      sink(EV_SENSOR_OK, (float)sensor_bit);
    }
  } else if (e->fails[i] < FAILS_FOR_FAULT && ++e->fails[i] == FAILS_FOR_FAULT) {
    e->faults |= sensor_bit;
    sink(EV_SENSOR_FAULT, (float)sensor_bit);
  }
}
