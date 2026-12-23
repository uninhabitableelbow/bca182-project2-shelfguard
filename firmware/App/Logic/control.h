/*
 * control.h - output state machine: requested versus actual state, local-over-remote priority,
 * duplicate commands, buzzer time limit. Hardware independent: the caller passes the time in ms and
 * reports what the hardware really did with control_set_actual().
 *
 * Rules (docs/contract.md):
 *   - boot state: indicator AUTO, buzzer OFF;
 *   - a local button press wins: LOCAL mode for 60 s, remote indicator commands get "local_override";
 *   - when LOCAL mode ends the output keeps its state, only the lock is removed;
 *   - the buzzer stops by itself after 10 s;
 *   - the last 16 command ids are remembered: a repeat is acknowledged but not applied again.
 */
#ifndef CONTROL_H
#define CONTROL_H

#include <stdint.h>

#include "command.h"

#define LOCAL_OVERRIDE_MS 60000u
#define BUZZER_MAX_MS     10000u
#define DUP_CACHE         16

typedef enum { SOURCE_DEFAULT = 0, SOURCE_REMOTE, SOURCE_LOCAL } source_t;

typedef struct {
  char id[CMD_ID_MAX + 1];
  uint8_t accepted;
} seen_t;

typedef struct {
  out_mode_t indicator_target;      /* what the output should show now */
  out_mode_t indicator_requested;   /* the last valid remote request, even if it was overridden */
  out_mode_t indicator_actual;      /* confirmed by the output driver */
  int buzzer_target, buzzer_actual;
  uint32_t buzzer_since_ms;
  int local_mode;
  uint32_t local_since_ms;
  source_t source;                  /* who set the present indicator state */
  seen_t seen[DUP_CACHE];
  uint32_t seen_count;
} control_t;

typedef struct {
  int send;              /* 0 = no command_id could be read: nothing to acknowledge */
  char id[CMD_ID_MAX + 1];
  int accepted;
  const char *reason;
} ack_t;

void control_init(control_t *c);

/* Handles one parsed command. `retained` = the broker sent an old stored message: always refused.
 * The ack is prepared here; the caller fills in the actual output state after driving the hardware. */
ack_t control_command(control_t *c, cmd_status_t status, const command_t *cmd, int retained, uint32_t now_ms);

/* Local buttons. */
void control_local_indicator_next(control_t *c, uint32_t now_ms);   /* AUTO -> ON -> BLINK -> OFF -> AUTO */
void control_local_buzzer_toggle(control_t *c, uint32_t now_ms);
void control_local_release(control_t *c);                           /* ends LOCAL mode at once */

/* Time limits. Returns 1 if something changed. */
int control_tick(control_t *c, uint32_t now_ms);
uint32_t control_local_left_ms(const control_t *c, uint32_t now_ms);

/* The driver reports the state it reached. Returns 1 if the actual state changed. */
int control_set_actual(control_t *c, out_mode_t indicator, int buzzer);

/* The output could not be driven: turns an accepted ack into a rejection. */
void control_ack_output_failed(control_t *c, ack_t *a);

const char *source_text(source_t s);

#endif
