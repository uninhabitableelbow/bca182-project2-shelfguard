/* utc_clock.c - see utc_clock.h */
#include "utc_clock.h"

#include "FreeRTOS.h"
#include "app_log.h"
#include "rtc_clock.h"
#include "task.h"

static uint32_t base_sec, base_ms, base_tick;   /* UTC base_sec.base_ms was at tick base_tick */
static const char *source = "none";
static volatile int rtc_due;

static void set_base(uint32_t sec, uint32_t ms, const char *from)
{
  taskENTER_CRITICAL();
  base_sec = sec;
  base_ms = ms;
  base_tick = xTaskGetTickCount();
  source = from;
  taskEXIT_CRITICAL();
}

void utc_clock_init(void)
{
  if (rtc_clock_is_utc())
    set_base(rtc_clock_unix(), 0, "RTC");
}

void utc_clock_sntp_set(uint32_t sec, uint32_t us)
{
  set_base(sec, us / 1000u, "SNTP");
  rtc_due = 1;
}

wall_time_t utc_clock_at(uint32_t uptime_ms)
{
  wall_time_t t = {0, 0};
  taskENTER_CRITICAL();
  uint32_t s = base_sec, ms = base_ms, tick = base_tick;
  taskEXIT_CRITICAL();
  if (s == 0)
    return t;
  /* the event may be before or after the last clock setting */
  int64_t total = (int64_t)s * 1000 + ms + (int32_t)(uptime_ms - tick);
  t.sec = (uint32_t)(total / 1000);
  t.ms = (uint16_t)(total % 1000);
  return t;
}

wall_time_t utc_clock_now(void) { return utc_clock_at(xTaskGetTickCount()); }
const char *utc_clock_source(void) { return source; }

void utc_clock_service(void)
{
  if (!rtc_due)
    return;
  rtc_due = 0;
  wall_time_t t = utc_clock_now();
  if (rtc_clock_set_unix(t.sec)) {
    rtc_clock_mark_utc();
    app_log("clock: SNTP time received, RTC set (UTC)");
  }
}
