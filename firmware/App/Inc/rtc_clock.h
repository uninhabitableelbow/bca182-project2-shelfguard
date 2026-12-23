/* rtc_clock.h - calendar RTC (LSE 32.768 kHz, LSI fallback) and battery-backed settings. */
#ifndef RTC_CLOCK_H
#define RTC_CLOCK_H

#include <stdint.h>

typedef struct {
  uint16_t year;
  uint8_t month, day, hour, minute, second;
} rtc_time_t;

/* Call from main() BEFORE any FreeRTOS object is created (uses HAL_Delay timeouts). */
void rtc_clock_init(void);
int rtc_clock_get(rtc_time_t *t);
int rtc_clock_set(const rtc_time_t *t);
uint32_t rtc_clock_unix(void);            /* seconds since 1970-01-01 (UTC only if rtc_clock_is_utc()) */
const char *rtc_clock_source(void);       /* "LSE", "LSI" or "none" */
int rtc_clock_was_set(void);              /* 0 until the time was set once (backup domain flag) */
void rtc_clock_mark_set(void);
void rtc_clock_format(char *buf, int size);   /* "YYYY-MM-DD HH:MM:SS" */

int rtc_clock_set_unix(uint32_t unix_s);
int rtc_clock_is_utc(void);               /* the RTC was set from SNTP */
void rtc_clock_mark_utc(void);
uint32_t rtc_backup_boot_next(void);      /* boot counter fallback in a backup register */
void rtc_backup_boot_store(uint32_t n);

#endif
