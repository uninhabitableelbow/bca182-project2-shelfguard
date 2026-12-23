/* command.c - see command.h. A small strict parser: no heap, no recursion, no partial acceptance. */
#include "command.h"

#include <string.h>

typedef struct {
  const char *p, *end;
} cursor_t;

static void skip_space(cursor_t *c)
{
  while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n'))
    c->p++;
}

static int take(cursor_t *c, char expected)
{
  skip_space(c);
  if (c->p >= c->end || *c->p != expected)
    return 0;
  c->p++;
  return 1;
}

/* Reads a JSON string into out. Escapes and control characters are refused: no valid key, id or mode
 * needs them. Returns 0 on a syntax error; *too_long is set (and the text cut) if it does not fit. */
static int take_string(cursor_t *c, char *out, size_t size, int *too_long)
{
  size_t n = 0;
  *too_long = 0;
  if (!take(c, '"'))
    return 0;
  while (c->p < c->end && *c->p != '"') {
    unsigned char ch = (unsigned char)*c->p++;
    if (ch < 0x20 || ch == '\\')
      return 0;
    if (n + 1 < size)
      out[n++] = (char)ch;
    else
      *too_long = 1;
  }
  out[n] = 0;
  if (c->p >= c->end)
    return 0;
  c->p++;   /* closing quote */
  return 1;
}

static int id_ok(const char *s)
{
  if (!*s)
    return 0;
  for (; *s; s++) {
    char ch = *s;
    if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_' || ch == '-'))
      return 0;
  }
  return 1;
}

static int parse_mode(cmd_target_t target, const char *s, out_mode_t *m)
{
  if (strcmp(s, "ON") == 0)
    *m = MODE_ON;
  else if (strcmp(s, "OFF") == 0)
    *m = MODE_OFF;
  else if (target == TARGET_INDICATOR && strcmp(s, "AUTO") == 0)
    *m = MODE_AUTO;
  else if (target == TARGET_INDICATOR && strcmp(s, "BLINK") == 0)
    *m = MODE_BLINK;
  else
    return 0;
  return 1;
}

static cmd_status_t parse_fields(cmd_target_t target, cursor_t *c, command_t *out)
{
  int have_id = 0, have_mode = 0, mode_ok = 0, id_bad = 0;

  if (!take(c, '{'))
    return CMD_MALFORMED;
  for (;;) {
    char key[16], value[CMD_ID_MAX + 1];
    int key_long, value_long;
    if (!take_string(c, key, sizeof key, &key_long) || !take(c, ':'))
      return CMD_MALFORMED;
    int is_id = !key_long && strcmp(key, "command_id") == 0;
    int is_mode = !key_long && strcmp(key, "mode") == 0;
    if (!is_id && !is_mode)
      return CMD_UNKNOWN_FIELD;
    if (!take_string(c, value, sizeof value, &value_long))
      return CMD_MALFORMED;
    if (is_id) {
      if (have_id) {
        out->id[0] = 0;   /* two ids: neither can be trusted */
        return CMD_DUPLICATE_FIELD;
      }
      have_id = 1;
      if (value_long || !id_ok(value))
        id_bad = 1;
      else
        strcpy(out->id, value);
    } else {
      if (have_mode)
        return CMD_DUPLICATE_FIELD;
      have_mode = 1;
      mode_ok = !value_long && parse_mode(target, value, &out->mode);
    }
    if (take(c, ','))
      continue;
    if (take(c, '}'))
      break;
    return CMD_MALFORMED;
  }
  skip_space(c);
  if (c->p != c->end)
    return CMD_MALFORMED;   /* trailing bytes */
  if (id_bad)
    return CMD_BAD_ID;
  if (!have_id || !have_mode)
    return CMD_MISSING_FIELD;
  return mode_ok ? CMD_OK : CMD_UNKNOWN_MODE;
}

cmd_status_t command_parse(cmd_target_t target, const char *json, size_t len, command_t *out)
{
  memset(out, 0, sizeof *out);
  out->target = target;
  cursor_t c = {json, json + (len > CMD_MAX_PAYLOAD ? CMD_MAX_PAYLOAD : len)};
  cmd_status_t s = parse_fields(target, &c, out);
  return len > CMD_MAX_PAYLOAD ? CMD_TOO_LONG : s;
}

const char *command_status_text(cmd_status_t s)
{
  switch (s) {
  case CMD_OK:              return "";
  case CMD_TOO_LONG:        return "too_long";
  case CMD_MALFORMED:       return "malformed_json";
  case CMD_UNKNOWN_FIELD:   return "unknown_field";
  case CMD_DUPLICATE_FIELD: return "duplicate_field";
  case CMD_MISSING_FIELD:   return "missing_field";
  case CMD_BAD_ID:          return "bad_command_id";
  case CMD_UNKNOWN_MODE:    return "unknown_mode";
  default:                  return "error";
  }
}

const char *mode_text(out_mode_t m)
{
  static const char *const text[MODE_COUNT] = {"OFF", "ON", "AUTO", "BLINK"};
  return (unsigned)m < MODE_COUNT ? text[m] : "?";
}
