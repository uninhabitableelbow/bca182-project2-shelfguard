/*
 * utc_clock.h - UTC time in ms for the "ts" fields: SNTP when the network has Internet access, the
 * RTC (if it was set from SNTP before) until then. Returns sec = 0 when the time is not known.
 */
#ifndef UTC_CLOCK_H
#define UTC_CLOCK_H

#include <stdint.h>

#include "messages.h"

void utc_clock_init(void);                               /* takes the RTC time if it is marked as UTC */
void utc_clock_sntp_set(uint32_t sec, uint32_t us);      /* called by lwIP SNTP (tcpip thread) */
wall_time_t utc_clock_at(uint32_t uptime_ms);
wall_time_t utc_clock_now(void);
const char *utc_clock_source(void);                      /* "SNTP", "RTC" or "none" */
void utc_clock_service(void);                            /* net task: copies a new SNTP time to the RTC */

#endif
