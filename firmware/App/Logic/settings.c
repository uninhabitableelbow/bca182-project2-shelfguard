/* settings.c - see settings.h */
#include "settings.h"

#include <string.h>

#define MAGIC    0x5343u   /* "SC" */
#define VERSION  1u
#define REC      ((uint32_t)sizeof(settings_rec_t))
#define PER_SECT (NOR_SECTOR / REC)
#define SLOTS    (2u * PER_SECT)

_Static_assert(sizeof(settings_rec_t) == 64, "a settings record must be 64 bytes");

static int is_valid(const settings_rec_t *r)
{
  return r->magic == MAGIC && r->version == VERSION && r->crc == crc16_ccitt(r, offsetof(settings_rec_t, crc));
}

int settings_open(settings_t *s, const nor_t *nor, uint32_t base)
{
  memset(s, 0, sizeof *s);
  s->nor = *nor;
  s->base = base;
  s->now.limits = (limits_t)LIMITS_DEFAULT;
  uint32_t best = 0;
  settings_rec_t r;
  for (uint32_t i = 0; i < SLOTS; i++) {
    if (!nor->read(base + i * REC, &r, REC))
      return 0;
    if (is_valid(&r) && r.number > best) {
      best = r.number;
      s->now = r;
      s->next_slot = (i + 1) % SLOTS;
    }
  }
  if (!limits_valid(&s->now.limits))
    s->now.limits = (limits_t)LIMITS_DEFAULT;
  return 1;
}

int settings_save(settings_t *s)
{
  s->now.magic = MAGIC;
  s->now.version = VERSION;
  s->now.number++;
  memset(s->now.pad, 0xFF, sizeof s->now.pad);
  s->now.crc = crc16_ccitt(&s->now, offsetof(settings_rec_t, crc));
  /* A slot damaged by a power loss fails the read-back: try the next one. */
  for (int tries = 0; tries < 3; tries++) {
    uint32_t slot = s->next_slot;
    s->next_slot = (slot + 1) % SLOTS;
    if (slot % PER_SECT == 0 && !s->nor.erase(s->base + slot * REC))
      return 0;
    settings_rec_t check;
    if (s->nor.write(s->base + slot * REC, &s->now, REC) && s->nor.read(s->base + slot * REC, &check, REC) &&
        memcmp(&check, &s->now, REC) == 0)
      return 1;
  }
  return 0;
}
