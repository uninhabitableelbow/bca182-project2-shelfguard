/* event_limits.h - thresholds of the ShelfGuard event rules. Hardware independent. */
#ifndef EVENT_LIMITS_H
#define EVENT_LIMITS_H

typedef struct {
  float door_open_lux;    /* light at or above this: door open */
  float door_close_lux;   /* light at or below this: door closed */
  float near_on;          /* proximity counts at or above this: hand or object near */
  float near_off;
  float humid_on;         /* %RH */
  float humid_off;
  float hot_on;           /* degC */
  float hot_off;
  float moved_g;          /* peak dynamic acceleration, g */
  float moved_tilt_deg;   /* change of tilt from the reference position */
} limits_t;

#define LIMITS_COUNT 10   /* number of floats in limits_t */

#define LIMITS_DEFAULT {30.0f, 10.0f, 200.0f, 100.0f, 80.0f, 75.0f, 35.0f, 33.0f, 0.15f, 10.0f}

/* 1 if every value is finite, in range, and each "off" value is below its "on" value. */
int limits_valid(const limits_t *l);

/* Sets one value by name ("door_open", "door_close", "near_on", ...). Returns 1 if the name is
 * known and the whole set stays valid; otherwise nothing changes and 0 is returned. */
int limits_set(limits_t *l, const char *name, float value);

const char *limits_name(int index);
float limits_get(const limits_t *l, int index);

#endif
