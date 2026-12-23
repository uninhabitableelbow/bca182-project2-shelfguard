/* evstore.c - see evstore.h */
#include "evstore.h"

#include <string.h>

#define MAGIC     0x5347u   /* "SG" */
#define REC       ((uint32_t)sizeof(event_rec_t))
#define PER_SECT  (NOR_SECTOR / REC)

_Static_assert(sizeof(event_rec_t) == 32, "an event record must be 32 bytes");

uint16_t crc16_ccitt(const void *data, size_t n)
{
  const uint8_t *p = data;
  uint16_t crc = 0xFFFF;
  while (n--) {
    crc ^= (uint16_t)(*p++ << 8);
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

uint32_t evstore_capacity(const evstore_t *s) { return s->sectors * PER_SECT; }

static uint32_t addr_of(const evstore_t *s, uint32_t slot) { return s->base + slot * REC; }
static int read_slot(const evstore_t *s, uint32_t slot, event_rec_t *r) { return s->nor.read(addr_of(s, slot), r, REC); }
static int is_valid(const event_rec_t *r) { return r->magic == MAGIC && r->crc == crc16_ccitt(r, offsetof(event_rec_t, crc)); }

static int is_blank(const event_rec_t *r)
{
  const uint8_t *p = (const uint8_t *)r;
  for (uint32_t i = 0; i < REC; i++)
    if (p[i] != 0xFF)
      return 0;
  return 1;
}

int evstore_open(evstore_t *s, const nor_t *nor, uint32_t base, uint32_t sectors)
{
  memset(s, 0, sizeof *s);
  s->nor = *nor;
  s->base = base;
  s->sectors = sectors;
  s->next_seq = 1;

  event_rec_t r;
  uint32_t newest = 0, newest_seq = 0, oldest_unsent_seq = 0;
  for (uint32_t i = 0; i < evstore_capacity(s); i++) {
    if (!read_slot(s, i, &r))
      return 0;
    if (!is_valid(&r))
      continue;
    if (r.seq > newest_seq) {
      newest_seq = r.seq;
      newest = i;
    }
    if (r.sent == 0xFF) {
      s->pending++;
      if (oldest_unsent_seq == 0 || r.seq < oldest_unsent_seq) {
        oldest_unsent_seq = r.seq;
        s->tail = i;
      }
    }
  }
  if (newest_seq == 0)
    return 1;                       /* empty: start at slot 0, which erases its sector first */

  s->next_seq = newest_seq + 1;
  s->head = (newest + 1) % evstore_capacity(s);
  /* A power loss can leave a half-written slot after the newest record: skip to a blank one or to the
   * start of the next sector (append erases that one). */
  while (s->head % PER_SECT != 0) {
    if (!read_slot(s, s->head, &r))
      return 0;
    if (is_blank(&r))
      break;
    s->head = (s->head + 1) % evstore_capacity(s);
  }
  if (s->pending == 0)
    s->tail = s->head;
  return 1;
}

/* Erases the sector at head and accounts for unsent records in it. */
static int recycle_sector(evstore_t *s)
{
  event_rec_t r;
  uint32_t lost = 0;
  for (uint32_t i = 0; s->pending && i < PER_SECT; i++)
    if (read_slot(s, s->head + i, &r) && is_valid(&r) && r.sent == 0xFF)
      lost++;
  if (!s->nor.erase(addr_of(s, s->head)))
    return 0;
  if (lost) {
    s->lost += lost;
    s->pending -= lost < s->pending ? lost : s->pending;
    s->tail = (s->head + PER_SECT) % evstore_capacity(s);
  }
  return 1;
}

int evstore_append(evstore_t *s, event_rec_t *r)
{
  if (s->head % PER_SECT == 0 && !recycle_sector(s))
    return 0;
  r->magic = MAGIC;
  r->version = 1;
  r->seq = s->next_seq;
  memset(r->pad, 0xFF, sizeof r->pad);
  r->crc = crc16_ccitt(r, offsetof(event_rec_t, crc));
  r->sent = 0xFF;

  uint32_t slot = s->head;
  s->head = (s->head + 1) % evstore_capacity(s);   /* a slot with a failed write is not used again */
  event_rec_t check;
  if (!s->nor.write(addr_of(s, slot), r, REC) || !read_slot(s, slot, &check) || memcmp(&check, r, REC) != 0)
    return 0;
  s->next_seq++;
  if (s->pending++ == 0)
    s->tail = slot;
  return 1;
}

int evstore_next_unsent(evstore_t *s, event_rec_t *r, uint32_t *slot)
{
  for (uint32_t i = 0; s->pending && i < evstore_capacity(s); i++) {
    if (!read_slot(s, s->tail, r))
      return 0;
    if (is_valid(r) && r->sent == 0xFF) {
      *slot = s->tail;
      return 1;
    }
    s->tail = (s->tail + 1) % evstore_capacity(s);
  }
  s->pending = 0;
  return 0;
}

int evstore_mark_sent(evstore_t *s, uint32_t slot)
{
  static const uint8_t zero = 0;
  event_rec_t r;
  if (!read_slot(s, slot, &r) || !is_valid(&r) || r.sent != 0xFF)
    return 0;
  if (!s->nor.write(addr_of(s, slot) + offsetof(event_rec_t, sent), &zero, 1))
    return 0;
  if (s->pending)
    s->pending--;
  return 1;
}

int evstore_newest(const evstore_t *s, uint32_t n, event_rec_t *r)
{
  uint32_t cap = evstore_capacity(s), slot = s->head;
  for (uint32_t i = 0; i < cap; i++) {
    slot = slot ? slot - 1 : cap - 1;
    if (!read_slot(s, slot, r))
      return 0;
    if (is_valid(r) && n-- == 0)
      return 1;
  }
  return 0;
}
