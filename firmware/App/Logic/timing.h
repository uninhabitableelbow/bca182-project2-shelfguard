/* timing.h - period statistics (jitter, late periods) and reconnect back-off. Hardware independent. */
#ifndef TIMING_H
#define TIMING_H

#include <stdint.h>

typedef struct {
  uint32_t nominal_us, late_us;   /* a period longer than nominal + late_us counts as late */
  uint32_t last_us;
  int started;
  uint32_t n, late, min_us, max_us;
  double sum_us, sum_dev_sq;
} period_stats_t;

void period_init(period_stats_t *p, uint32_t nominal_us, uint32_t late_us);
void period_mark(period_stats_t *p, uint32_t now_us);   /* call once per activation (32-bit us clock) */
float period_mean_us(const period_stats_t *p);
float period_jitter_us(const period_stats_t *p);        /* RMS deviation from the nominal period */

typedef struct {
  uint32_t next_ms;
} backoff_t;
#define BACKOFF_MIN_MS 1000u
#define BACKOFF_MAX_MS 30000u
void backoff_reset(backoff_t *b);
uint32_t backoff_next(backoff_t *b);   /* 1, 2, 4, 8, 16, 30, 30 ... seconds */

#endif
