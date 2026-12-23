/*
 * command.h - strict validation of the MQTT command payloads. Hardware independent.
 *
 * Accepted form (nothing else): {"command_id":"<1..32 of A-Z a-z 0-9 _ ->","mode":"<MODE>"}
 *   cmd/indicator MODE: ON, OFF, AUTO, BLINK      cmd/buzzer MODE: ON, OFF
 */
#ifndef COMMAND_H
#define COMMAND_H

#include <stddef.h>

#define CMD_MAX_PAYLOAD 512
#define CMD_ID_MAX      32

typedef enum { TARGET_INDICATOR = 0, TARGET_BUZZER } cmd_target_t;
typedef enum { MODE_OFF = 0, MODE_ON, MODE_AUTO, MODE_BLINK, MODE_COUNT } out_mode_t;

typedef enum {
  CMD_OK = 0,
  CMD_TOO_LONG,
  CMD_MALFORMED,       /* not a flat JSON object of strings */
  CMD_UNKNOWN_FIELD,
  CMD_DUPLICATE_FIELD,
  CMD_MISSING_FIELD,
  CMD_BAD_ID,
  CMD_UNKNOWN_MODE,
} cmd_status_t;

typedef struct {
  char id[CMD_ID_MAX + 1];   /* empty if no valid command_id could be read */
  cmd_target_t target;
  out_mode_t mode;           /* only meaningful when the status is CMD_OK */
} command_t;

/* Parses `len` bytes (no terminator needed). `out->id` is filled in whenever a valid command_id was
 * read before the error, so that the rejection can be acknowledged. */
cmd_status_t command_parse(cmd_target_t target, const char *json, size_t len, command_t *out);

const char *command_status_text(cmd_status_t s);   /* reason text used in the ack */
const char *mode_text(out_mode_t m);

#endif
