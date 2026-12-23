/* control.c - see control.h */
#include "control.h"

#include <string.h>

void control_init(control_t *c)
{
  memset(c, 0, sizeof *c);
  c->indicator_target = c->indicator_requested = MODE_AUTO;
  c->indicator_actual = MODE_OFF;   /* until the driver confirms the first frame */
  c->source = SOURCE_DEFAULT;
}

static seen_t *find_seen(control_t *c, const char *id)
{
  uint32_t n = c->seen_count < DUP_CACHE ? c->seen_count : DUP_CACHE;
  for (uint32_t i = 0; i < n; i++)
    if (strcmp(c->seen[i].id, id) == 0)
      return &c->seen[i];
  return NULL;
}

static void remember(control_t *c, const char *id, int accepted)
{
  seen_t *s = &c->seen[c->seen_count % DUP_CACHE];
  strcpy(s->id, id);
  s->accepted = (uint8_t)accepted;
  c->seen_count++;
}

static void set_buzzer(control_t *c, int on, uint32_t now_ms)
{
  c->buzzer_target = on;
  c->buzzer_since_ms = now_ms;
}

ack_t control_command(control_t *c, cmd_status_t status, const command_t *cmd, int retained, uint32_t now_ms)
{
  ack_t a = {0};
  a.send = cmd->id[0] != 0;
  strcpy(a.id, cmd->id);
  a.reason = "";

  if (status != CMD_OK) {
    a.reason = command_status_text(status);
    return a;
  }
  if (retained) {
    a.reason = "retained_command";
    return a;
  }
  const seen_t *old = find_seen(c, cmd->id);
  if (old) {
    a.accepted = old->accepted;
    a.reason = "duplicate";
    return a;
  }

  a.accepted = 1;
  if (cmd->target == TARGET_INDICATOR) {
    c->indicator_requested = cmd->mode;
    if (c->local_mode) {
      a.accepted = 0;
      a.reason = "local_override";
    } else {
      c->indicator_target = cmd->mode;
      c->source = SOURCE_REMOTE;
    }
  } else {
    set_buzzer(c, cmd->mode == MODE_ON, now_ms);
  }
  remember(c, cmd->id, a.accepted);
  return a;
}

static void enter_local(control_t *c, uint32_t now_ms)
{
  c->local_mode = 1;
  c->local_since_ms = now_ms;
}

void control_local_indicator_next(control_t *c, uint32_t now_ms)
{
  static const out_mode_t next[MODE_COUNT] = {
    [MODE_AUTO] = MODE_ON, [MODE_ON] = MODE_BLINK, [MODE_BLINK] = MODE_OFF, [MODE_OFF] = MODE_AUTO};
  c->indicator_target = next[c->indicator_target];
  c->source = SOURCE_LOCAL;
  enter_local(c, now_ms);
}

void control_local_buzzer_toggle(control_t *c, uint32_t now_ms)
{
  set_buzzer(c, !c->buzzer_target, now_ms);
  enter_local(c, now_ms);
}

void control_local_release(control_t *c) { c->local_mode = 0; }

int control_tick(control_t *c, uint32_t now_ms)
{
  int changed = 0;
  if (c->local_mode && now_ms - c->local_since_ms >= LOCAL_OVERRIDE_MS) {
    c->local_mode = 0;
    changed = 1;
  }
  if (c->buzzer_target && now_ms - c->buzzer_since_ms >= BUZZER_MAX_MS) {
    c->buzzer_target = 0;
    changed = 1;
  }
  return changed;
}

uint32_t control_local_left_ms(const control_t *c, uint32_t now_ms)
{
  uint32_t used = now_ms - c->local_since_ms;
  return c->local_mode && used < LOCAL_OVERRIDE_MS ? LOCAL_OVERRIDE_MS - used : 0;
}

int control_set_actual(control_t *c, out_mode_t indicator, int buzzer)
{
  buzzer = buzzer != 0;
  int changed = c->indicator_actual != indicator || c->buzzer_actual != buzzer;
  c->indicator_actual = indicator;
  c->buzzer_actual = buzzer;
  return changed;
}

void control_ack_output_failed(control_t *c, ack_t *a)
{
  a->accepted = 0;
  a->reason = "output_error";
  seen_t *s = find_seen(c, a->id);
  if (s)
    s->accepted = 0;
}

const char *source_text(source_t s) { return s == SOURCE_LOCAL ? "local" : s == SOURCE_REMOTE ? "remote" : "default"; }
