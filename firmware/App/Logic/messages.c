/* messages.c - see messages.h */
#include "messages.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>

typedef struct {
  char *buf;
  size_t size, len;
  int failed;
} writer_t;

static void put(writer_t *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(writer_t *w, const char *fmt, ...)
{
  if (w->failed)
    return;
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(w->buf + w->len, w->size - w->len, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t)n >= w->size - w->len)
    w->failed = 1;
  else
    w->len += (size_t)n;
}

static size_t finish(writer_t *w)
{
  if (w->failed && w->size)
    w->buf[0] = 0;
  return w->failed ? 0 : w->len;
}

/* JSON has no NaN or infinity: such a value, or one from a failed sensor, is null. */
static void put_number(writer_t *w, const char *key, int ok, int decimals, float v)
{
  if (ok && isfinite(v))
    put(w, ",\"%s\":%.*f", key, decimals, (double)v);
  else
    put(w, ",\"%s\":null", key);
}

static void put_vector(writer_t *w, const char *key, int ok, const float v[3])
{
  if (ok && isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]))
    put(w, ",\"%s\":[%.3f,%.3f,%.3f]", key, (double)v[0], (double)v[1], (double)v[2]);
  else
    put(w, ",\"%s\":null", key);
}

static void put_ts(writer_t *w, wall_time_t ts)
{
  if (ts.sec)
    put(w, ",\"ts\":%lu%03u", (unsigned long)ts.sec, (unsigned)ts.ms);
  else
    put(w, ",\"ts\":0");
}

size_t msg_telemetry(char *buf, size_t size, const telemetry_t *t)
{
  writer_t w = {buf, size, 0, 0};
  put(&w, "{\"v\":1,\"device_id\":\"%s\",\"boot\":%lu,\"seq\":%lu", t->device_id, (unsigned long)t->boot,
      (unsigned long)t->seq);
  put_ts(&w, t->ts);
  put_number(&w, "temperature_c", t->climate_ok, 2, t->temperature_c);
  put_number(&w, "humidity_pct", t->climate_ok, 2, t->humidity_pct);
  put_number(&w, "light", t->light_ok, 1, t->light);
  put_number(&w, "proximity", t->prox_ok, 0, t->proximity);
  put_vector(&w, "accel", t->imu_ok, t->accel);
  put_vector(&w, "gyro", t->imu_ok, t->gyro);
  put_number(&w, "tilt_deg", t->imu_ok, 1, t->tilt_deg);
  put_number(&w, "motion_rms", t->imu_ok, 4, t->motion_rms);
  put_number(&w, "motion_peak", t->imu_ok, 4, t->motion_peak);
  if (t->light_ok)
    put(&w, ",\"door\":\"%s\"", t->door_open ? "open" : "closed");
  else
    put(&w, ",\"door\":null");
  if (t->imu_ok)
    put(&w, ",\"moved\":%s", t->moved ? "true" : "false");
  else
    put(&w, ",\"moved\":null");
  put(&w, ",\"up_s\":%lu,\"faults\":%lu}", (unsigned long)t->up_s, (unsigned long)t->faults);
  return finish(&w);
}

size_t msg_event(char *buf, size_t size, const event_msg_t *e)
{
  writer_t w = {buf, size, 0, 0};
  put(&w, "{\"v\":1,\"device_id\":\"%s\",\"boot\":%lu,\"seq\":%lu", e->device_id, (unsigned long)e->boot,
      (unsigned long)e->seq);
  put_ts(&w, e->ts);
  put(&w, ",\"age_ms\":%ld,\"type\":\"%s\"", (long)e->age_ms, e->type);
  put_number(&w, "value", 1, 2, e->value);
  put(&w, "}");
  return finish(&w);
}

size_t msg_status(char *buf, size_t size, const status_msg_t *s)
{
  writer_t w = {buf, size, 0, 0};
  put(&w, "{\"v\":1,\"device_id\":\"%s\",\"state\":\"online\",\"fw\":\"%s\",\"boot\":%lu", s->device_id, s->fw,
      (unsigned long)s->boot);
  put_ts(&w, s->ts);
  put(&w, ",\"indicator\":\"%s\",\"requested\":\"%s\",\"buzzer\":\"%s\",\"source\":\"%s\",\"local_mode\":%s",
      s->indicator, s->requested, s->buzzer, s->source, s->local_mode ? "true" : "false");
  put(&w, ",\"faults\":%lu,\"rssi\":%d,\"heap_min\":%lu,\"stack_min\":%lu,\"late\":%lu,\"reconnects\":%lu,\"up_s\":%lu}",
      (unsigned long)s->faults, s->rssi, (unsigned long)s->heap_min, (unsigned long)s->stack_min,
      (unsigned long)s->late, (unsigned long)s->reconnects, (unsigned long)s->up_s);
  return finish(&w);
}

size_t msg_offline(char *buf, size_t size, const char *device_id)
{
  writer_t w = {buf, size, 0, 0};
  put(&w, "{\"v\":1,\"device_id\":\"%s\",\"state\":\"offline\"}", device_id);
  return finish(&w);
}

size_t msg_ack(char *buf, size_t size, const char *device_id, const ack_t *a, const char *indicator,
               const char *buzzer, wall_time_t ts)
{
  writer_t w = {buf, size, 0, 0};
  put(&w, "{\"v\":1,\"device_id\":\"%s\",\"command_id\":\"%s\",\"accepted\":%s,\"reason\":\"%s\"", device_id, a->id,
      a->accepted ? "true" : "false", a->reason);
  put(&w, ",\"indicator\":\"%s\",\"buzzer\":\"%s\"", indicator, buzzer);
  put_ts(&w, ts);
  put(&w, "}");
  return finish(&w);
}
