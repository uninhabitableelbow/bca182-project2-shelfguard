/*
 * evstore.h - event log and send buffer in NOR flash: a ring of 32-byte records with a CRC.
 * Hardware independent: the flash is reached through nor_t, so the same code runs on the W25Q64, on a
 * RAM area (fallback when the flash fails) and in the PC tests.
 *
 * Each event is stored first and sent afterwards. When the broker has confirmed it (PUBACK), its last
 * byte is programmed from 0xFF to 0x00, which NOR flash allows without an erase. After a network loss
 * or a reset, the events that are not marked yet are sent.
 */
#ifndef EVSTORE_H
#define EVSTORE_H

#include <stddef.h>
#include <stdint.h>

#define NOR_SECTOR 4096u

typedef struct {
  int (*read)(uint32_t addr, void *buf, size_t len);         /* all return 1 on success */
  int (*write)(uint32_t addr, const void *buf, size_t len);  /* inside one 256-byte page */
  int (*erase)(uint32_t addr);                               /* one 4 KB sector */
} nor_t;

typedef struct __attribute__((packed)) {
  uint16_t magic;
  uint8_t type;           /* event_type_t */
  uint8_t version;
  uint32_t seq;           /* grows over reboots */
  uint32_t boot;
  uint32_t uptime_ms;
  uint32_t utc_s;         /* 0 = clock was not set */
  uint16_t utc_ms;
  float value;
  uint8_t pad[3];
  uint16_t crc;           /* CRC-16/CCITT of the bytes before it */
  uint8_t sent;           /* 0xFF = not confirmed yet, 0x00 = confirmed; not in the CRC */
} event_rec_t;

typedef struct {
  nor_t nor;
  uint32_t base, sectors;
  uint32_t head;          /* index of the next free slot */
  uint32_t tail;          /* index of the oldest slot that may be unsent */
  uint32_t pending;       /* unsent records */
  uint32_t next_seq;
  uint32_t lost;          /* unsent records overwritten by newer ones */
} evstore_t;

/* Finds the newest record and the unsent ones. Returns 0 if the memory cannot be read. */
int evstore_open(evstore_t *s, const nor_t *nor, uint32_t base, uint32_t sectors);
/* Fills in magic, seq and CRC, then writes and reads back. Returns 1 on success. */
int evstore_append(evstore_t *s, event_rec_t *r);
/* Oldest unsent record. Returns 1 and its slot, or 0 if there is none. */
int evstore_next_unsent(evstore_t *s, event_rec_t *r, uint32_t *slot);
int evstore_mark_sent(evstore_t *s, uint32_t slot);
/* The n-th newest record (0 = newest). Returns 1 if it exists. */
int evstore_newest(const evstore_t *s, uint32_t n, event_rec_t *r);
uint32_t evstore_capacity(const evstore_t *s);

uint16_t crc16_ccitt(const void *data, size_t n);

#endif
