/*
 * motion.h - movement and tilt from the 50 Hz ICM20608 samples. Hardware independent.
 *
 * gravity   = slow low-pass of the acceleration (time constant 0.5 s)
 * dynamic   = |a - gravity|, in g: the part caused by movement
 * tilt      = angle between the present gravity and the reference gravity (shelf at rest)
 */
#ifndef MOTION_H
#define MOTION_H

#include <stdint.h>

typedef struct {
  float gravity[3], reference[3];
  int have_gravity, have_reference;
  uint32_t still;            /* consecutive quiet samples */
  /* 5 s telemetry window */
  uint32_t n;
  double sum_sq;
  float peak;
  double sum_a[3];
  float max_rate_sq, gyro_at_max[3];
  /* live values */
  float dynamic_g, tilt_deg;
} motion_t;

typedef struct {
  uint32_t n;                /* samples in the window; 0 = no valid data */
  float accel[3];            /* mean, g */
  float gyro[3];             /* the sample with the highest rotation rate, rad/s */
  float rms, peak;           /* dynamic acceleration, g */
  float tilt_deg;
} motion_window_t;

void motion_init(motion_t *m);
void motion_add(motion_t *m, const float accel_g[3], const float gyro_rad_s[3]);
void motion_take_window(motion_t *m, motion_window_t *out);   /* returns the window and starts a new one */
void motion_zero_tilt(motion_t *m);                           /* the present position becomes the reference */

#endif
