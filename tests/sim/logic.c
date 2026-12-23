/*
 * logic.c - runs the firmware's own logic files (App/Logic) on the PC, for the SIMULATED device.
 * One text command per line on stdin; the answer lines end with a line that holds only ".".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command.h"
#include "control.h"
#include "events.h"
#include "messages.h"

static const char *device;
static control_t control;
static events_t events;
static limits_t limits = LIMITS_DEFAULT;

static void sink(event_type_t type, float value) { printf("EVENT %s %.2f\n", event_text((uint8_t)type), (double)value); }

static void print_message(const char *buf, size_t n)
{
  if (n)
    printf("JSON %s\n", buf);
  else
    printf("ERROR message too long\n");
}

static wall_time_t wall(double ms)
{
  wall_time_t t;
  t.sec = (uint32_t)(ms / 1000.0);
  t.ms = (uint16_t)(ms - (double)t.sec * 1000.0);
  return t;
}

static void apply(void) { control_set_actual(&control, control.indicator_target, control.buzzer_target); }

static void do_command(char *args, char *buf)
{
  unsigned target, retained, now;
  double ts;
  int used = 0;
  if (sscanf(args, "%u %u %u %lf %n", &target, &retained, &now, &ts, &used) != 4)
    return;
  char payload[2048];
  size_t n = 0;
  for (const char *p = args + used; n < sizeof payload && p[0] > ' ' && p[1] > ' '; p += 2) {
    char hex[3] = {p[0], p[1], 0};
    payload[n++] = (char)strtoul(hex, NULL, 16);
  }
  command_t cmd;
  cmd_status_t status = command_parse(target ? TARGET_BUZZER : TARGET_INDICATOR, payload, n, &cmd);
  ack_t ack = control_command(&control, status, &cmd, (int)retained, now);
  apply();
  if (ack.send)
    print_message(buf, msg_ack(buf, MSG_MAX, device, &ack, mode_text(control.indicator_actual),
                               control.buzzer_actual ? "ON" : "OFF", wall(ts)));
}

int main(int argc, char **argv)
{
  static char line[8192], buf[MSG_MAX];
  if (argc != 2 || strcmp(argv[1], "shelfguard-sim") != 0) {
    fprintf(stderr, "only the device shelfguard-sim can be simulated\n");
    return 2;
  }
  device = argv[1];
  control_init(&control);
  apply();
  events_init(&events);
  while (fgets(line, sizeof line, stdin)) {
    char *args = strchr(line, ' ');
    if (args)
      *args++ = 0;
    else
      args = line + strlen(line);
    line[strcspn(line, "\r\n")] = 0;
    double ts;
    float a, b;
    unsigned u;
    if (strcmp(line, "command") == 0) {
      do_command(args, buf);
    } else if (strcmp(line, "button") == 0 && sscanf(args, "%f %u", &a, &u) == 2) {
      if ((int)a == 0)
        control_local_indicator_next(&control, u);
      else if ((int)a == 1)
        control_local_buzzer_toggle(&control, u);
      else
        control_local_release(&control);
      apply();
    } else if (strcmp(line, "tick") == 0 && sscanf(args, "%u", &u) == 1) {
      control_tick(&control, u);
      apply();
    } else if (strcmp(line, "light") == 0 && sscanf(args, "%f", &a) == 1) {
      events_light(&events, &limits, a, sink);
    } else if (strcmp(line, "proximity") == 0 && sscanf(args, "%f", &a) == 1) {
      events_proximity(&events, &limits, a, sink);
    } else if (strcmp(line, "climate") == 0 && sscanf(args, "%f %f", &a, &b) == 2) {
      events_climate(&events, &limits, a, b, sink);
    } else if (strcmp(line, "motion") == 0 && sscanf(args, "%f %f %u", &a, &b, &u) == 3) {
      events_motion(&events, &limits, a, b, u, sink);
    } else if (strcmp(line, "telemetry") == 0) {
      telemetry_t t = {0};
      if (sscanf(args, "%u %u %u %lf %f %f %f %f %f %f", &t.boot, &t.seq, &t.up_s, &ts, &t.temperature_c, &t.humidity_pct,
                 &t.light, &t.proximity, &t.motion_peak, &t.tilt_deg) == 10) {
        t.device_id = device;
        t.ts = wall(ts);
        t.climate_ok = t.light_ok = t.prox_ok = t.imu_ok = 1;
        t.accel[2] = 1.0f;
        t.motion_rms = t.motion_peak / 3.0f;
        t.door_open = events.door.state;
        t.moved = events.shaking || events.tilted;
        print_message(buf, msg_telemetry(buf, sizeof buf, &t));
      }
    } else if (strcmp(line, "event") == 0) {
      event_msg_t e = {0};
      char type[32];
      int age;
      if (sscanf(args, "%u %u %lf %d %31s %f", &e.boot, &e.seq, &ts, &age, type, &e.value) == 6) {
        e.device_id = device;
        e.ts = wall(ts);
        e.age_ms = age;
        e.type = type;
        print_message(buf, msg_event(buf, sizeof buf, &e));
      }
    } else if (strcmp(line, "status") == 0) {
      status_msg_t s = {0};
      if (sscanf(args, "%u %u %lf", &s.boot, &s.up_s, &ts) == 3) {
        s.device_id = device;
        s.fw = "SIMULATED";
        s.ts = wall(ts);
        s.indicator = mode_text(control.indicator_actual);
        s.requested = mode_text(control.indicator_requested);
        s.buzzer = control.buzzer_actual ? "ON" : "OFF";
        s.source = source_text(control.source);
        s.local_mode = control.local_mode;
        print_message(buf, msg_status(buf, sizeof buf, &s));
      }
    }
    printf(".\n");
    fflush(stdout);
  }
  return 0;
}
