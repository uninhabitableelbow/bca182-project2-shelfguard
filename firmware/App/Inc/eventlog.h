/* eventlog.h - the board side of evstore/settings: W25Q flash with a RAM fallback, and the logger task. */
#ifndef EVENTLOG_H
#define EVENTLOG_H

#include <stdint.h>

#include "events.h"
#include "evstore.h"
#include "event_limits.h"

void eventlog_init(void);                               /* before the scheduler */
void eventlog_post(event_type_t type, float value);     /* any task; never blocks */
int eventlog_wait_ready(uint32_t timeout_ms);           /* boot counter and limits are loaded */

/* For the net task: oldest event that the broker has not confirmed. */
uint32_t eventlog_pending(void);
int eventlog_next_unsent(event_rec_t *r, uint32_t *handle);
void eventlog_mark_sent(uint32_t handle);

/* For the console. */
void eventlog_dump(int n);
void eventlog_report(void);
int eventlog_save_limits(const limits_t *l);

#endif
