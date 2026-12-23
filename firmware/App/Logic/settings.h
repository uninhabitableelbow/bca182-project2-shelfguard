/*
 * settings.h - boot counter and event limits in two NOR flash sectors. Hardware independent.
 * Records are appended; the valid record with the highest number wins. A full sector is followed by
 * the other one, so the last good record survives a power loss at any moment.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include "evstore.h"
#include "event_limits.h"

typedef struct __attribute__((packed)) {
  uint16_t magic, version;
  uint32_t number;        /* grows with each write */
  uint32_t boot;
  limits_t limits;
  uint8_t pad[10];
  uint16_t crc;
} settings_rec_t;

typedef struct {
  nor_t nor;
  uint32_t base, next_slot;
  settings_rec_t now;
} settings_t;

/* Loads the newest record, or the defaults. Returns 0 if the memory cannot be read. */
int settings_open(settings_t *s, const nor_t *nor, uint32_t base);
int settings_save(settings_t *s);   /* writes s->now; 1 on success */

#endif
