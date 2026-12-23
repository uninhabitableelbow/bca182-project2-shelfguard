/* event_limits.c - see event_limits.h */
#include "event_limits.h"

#include <math.h>
#include <string.h>

_Static_assert(sizeof(limits_t) == LIMITS_COUNT * sizeof(float), "limits_t must hold only floats");

static const char *const names[LIMITS_COUNT] = {"door_open", "door_close", "near_on", "near_off", "humid_on",
                                                "humid_off", "hot_on",     "hot_off", "moved_g",  "moved_tilt"};

const char *limits_name(int index) { return index >= 0 && index < LIMITS_COUNT ? names[index] : "?"; }

float limits_get(const limits_t *l, int index)
{
  float v[LIMITS_COUNT];
  memcpy(v, l, sizeof v);
  return index >= 0 && index < LIMITS_COUNT ? v[index] : 0.0f;
}

static int in_range(float v, float lo, float hi) { return isfinite(v) && v >= lo && v <= hi; }

int limits_valid(const limits_t *l)
{
  return in_range(l->door_open_lux, 0.0f, 25000.0f) && in_range(l->door_close_lux, 0.0f, l->door_open_lux) &&
         l->door_close_lux < l->door_open_lux && in_range(l->near_on, 1.0f, 1023.0f) &&
         in_range(l->near_off, 0.0f, 1023.0f) && l->near_off < l->near_on && in_range(l->humid_on, 1.0f, 100.0f) &&
         in_range(l->humid_off, 0.0f, 100.0f) && l->humid_off < l->humid_on && in_range(l->hot_on, -20.0f, 85.0f) &&
         in_range(l->hot_off, -40.0f, 85.0f) && l->hot_off < l->hot_on && in_range(l->moved_g, 0.02f, 8.0f) &&
         in_range(l->moved_tilt_deg, 1.0f, 180.0f);
}

int limits_set(limits_t *l, const char *name, float value)
{
  for (int i = 0; i < LIMITS_COUNT; i++) {
    if (strcmp(name, names[i]) != 0)
      continue;
    float v[LIMITS_COUNT];
    limits_t next;
    memcpy(v, l, sizeof v);
    v[i] = value;
    memcpy(&next, v, sizeof next);
    if (!limits_valid(&next))
      return 0;
    *l = next;
    return 1;
  }
  return 0;
}
