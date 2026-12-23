/* timing.c - see timing.h */
#include "timing.h"

#include <math.h>
#include <string.h>

void period_init(period_stats_t *p, uint32_t nominal_us, uint32_t late_us)
{
  memset(p, 0, sizeof *p);
  p->nominal_us = nominal_us;
  p->late_us = late_us;
  p->min_us = 0xFFFFFFFFu;
}

void period_mark(period_stats_t *p, uint32_t now_us)
{
  uint32_t dt = now_us - p->last_us;
  p->last_us = now_us;
  if (!p->started) {
    p->started = 1;
    return;
  }
  double dev = (double)dt - (double)p->nominal_us;
  p->n++;
  p->sum_us += dt;
  p->sum_dev_sq += dev * dev;
  if (dt < p->min_us)
    p->min_us = dt;
  if (dt > p->max_us)
    p->max_us = dt;
  if (dt > p->nominal_us + p->late_us)
    p->late++;
}

float period_mean_us(const period_stats_t *p) { return p->n ? (float)(p->sum_us / p->n) : 0.0f; }
float period_jitter_us(const period_stats_t *p) { return p->n ? (float)sqrt(p->sum_dev_sq / p->n) : 0.0f; }

void backoff_reset(backoff_t *b) { b->next_ms = BACKOFF_MIN_MS; }

uint32_t backoff_next(backoff_t *b)
{
  uint32_t ms = b->next_ms ? b->next_ms : BACKOFF_MIN_MS;
  b->next_ms = ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : ms * 2;
  return ms;
}
