/* motion.c - see motion.h */
#include "motion.h"

#include <math.h>
#include <string.h>

#define ALPHA        0.04f    /* 20 ms / 0.5 s */
#define STILL_G      0.03f
#define STILL_NEEDED 50u      /* 1 s of rest before the first reference is taken */

void motion_init(motion_t *m) { memset(m, 0, sizeof *m); }

static float norm(const float v[3]) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

static float angle_deg(const float a[3], const float b[3])
{
  float d = norm(a) * norm(b);
  if (d < 1e-6f)
    return 0.0f;
  float c = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / d;
  c = c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
  return acosf(c) * 57.29578f;
}

void motion_add(motion_t *m, const float accel_g[3], const float gyro_rad_s[3])
{
  if (!m->have_gravity) {
    memcpy(m->gravity, accel_g, sizeof m->gravity);
    m->have_gravity = 1;
  }
  float d[3], rate_sq = 0.0f;
  for (int k = 0; k < 3; k++) {
    d[k] = accel_g[k] - m->gravity[k];
    m->gravity[k] += ALPHA * d[k];
    m->sum_a[k] += (double)accel_g[k];
    rate_sq += gyro_rad_s[k] * gyro_rad_s[k];
  }
  m->dynamic_g = norm(d);
  m->sum_sq += (double)(m->dynamic_g * m->dynamic_g);
  if (m->dynamic_g > m->peak)
    m->peak = m->dynamic_g;
  if (m->n == 0 || rate_sq > m->max_rate_sq) {
    m->max_rate_sq = rate_sq;
    memcpy(m->gyro_at_max, gyro_rad_s, sizeof m->gyro_at_max);
  }
  m->n++;

  m->still = m->dynamic_g < STILL_G ? m->still + 1 : 0;
  if (!m->have_reference && m->still >= STILL_NEEDED)
    motion_zero_tilt(m);
  m->tilt_deg = m->have_reference ? angle_deg(m->gravity, m->reference) : 0.0f;
}

void motion_zero_tilt(motion_t *m)
{
  if (!m->have_gravity)
    return;
  memcpy(m->reference, m->gravity, sizeof m->reference);
  m->have_reference = 1;
  m->tilt_deg = 0.0f;
}

void motion_take_window(motion_t *m, motion_window_t *out)
{
  memset(out, 0, sizeof *out);
  out->n = m->n;
  out->tilt_deg = m->tilt_deg;
  if (m->n) {
    for (int k = 0; k < 3; k++) {
      out->accel[k] = (float)(m->sum_a[k] / m->n);
      out->gyro[k] = m->gyro_at_max[k];
    }
    out->rms = (float)sqrt(m->sum_sq / m->n);
    out->peak = m->peak;
  }
  m->n = 0;
  m->sum_sq = 0.0;
  m->peak = 0.0f;
  m->max_rate_sq = 0.0f;
  memset(m->sum_a, 0, sizeof m->sum_a);
}
