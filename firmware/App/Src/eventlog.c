/* eventlog.c - see eventlog.h. Settings and events live just below the last 256 KB of the W25Q flash
 * (that area holds the Lab 4 log of this board and is left alone). */
#include "eventlog.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "event_groups.h"
#include "queue.h"
#include "rtc_clock.h"
#include "semphr.h"
#include "settings.h"
#include "task.h"
#include "utc_clock.h"
#include "w25q.h"

#define KEEP_AT_END     (256u * 1024u)
#define FLASH_SECTORS   32u                 /* 4096 events */
#define RAM_SECTORS     2u                  /* 256 events, lost at a reset */
#define RAM_HANDLE      0x80000000u
#define REOPEN_AFTER_MS 10000u
#define READY           (1u << 0)

typedef struct {
  uint8_t type;
  float value;
  uint32_t uptime_ms;
} post_t;

static QueueHandle_t queue;
static SemaphoreHandle_t mutex;             /* evstore and settings: logger, net and console use them */
static EventGroupHandle_t ready;
static evstore_t flash_log, ram_log;
static settings_t settings;
static int flash_ready, flash_opened, write_failures;
static uint32_t queue_full;
static uint8_t ram[RAM_SECTORS * NOR_SECTOR];

/* ------------------------------------------------------------------ memory drivers ---- */
static int injected(void) { return (g_status.inject & INJECT_FLASH) != 0; }
static int flash_read(uint32_t addr, void *buf, size_t len) { return !injected() && w25q_read(addr, buf, len); }
static int flash_write(uint32_t addr, const void *buf, size_t len) { return !injected() && w25q_write_page(addr, buf, len); }
static int flash_erase(uint32_t addr) { return !injected() && w25q_erase_sector(addr); }
static const nor_t flash_nor = {flash_read, flash_write, flash_erase};

static int ram_read(uint32_t addr, void *buf, size_t len) { memcpy(buf, ram + addr, len); return 1; }
static int ram_write(uint32_t addr, const void *buf, size_t len)
{
  const uint8_t *p = buf;
  for (size_t i = 0; i < len; i++)
    ram[addr + i] &= p[i];                  /* same rule as NOR flash */
  return 1;
}
static int ram_erase(uint32_t addr) { memset(ram + addr, 0xFF, NOR_SECTOR); return 1; }
static const nor_t ram_nor = {ram_read, ram_write, ram_erase};

/* ----------------------------------------------------------------------- public ---- */
void eventlog_init(void)
{
  queue = xQueueCreate(16, sizeof(post_t));
  mutex = xSemaphoreCreateMutex();
  ready = xEventGroupCreate();
  memset(ram, 0xFF, sizeof ram);
}

void eventlog_post(event_type_t type, float value)
{
  post_t p = {(uint8_t)type, value, xTaskGetTickCount()};
  if (xQueueSend(queue, &p, 0) != pdTRUE)
    queue_full++;
}

int eventlog_wait_ready(uint32_t timeout_ms)
{
  return (xEventGroupWaitBits(ready, READY, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms)) & READY) != 0;
}

static void lock(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(mutex); }

uint32_t eventlog_pending(void) { return (flash_ready ? flash_log.pending : 0) + ram_log.pending; }

int eventlog_next_unsent(event_rec_t *r, uint32_t *handle)
{
  lock();
  int found = flash_ready && evstore_next_unsent(&flash_log, r, handle);
  if (!found && evstore_next_unsent(&ram_log, r, handle)) {
    *handle |= RAM_HANDLE;
    found = 1;
  }
  unlock();
  return found;
}

void eventlog_mark_sent(uint32_t handle)
{
  lock();
  evstore_t *s = (handle & RAM_HANDLE) ? &ram_log : &flash_log;
  if (!evstore_mark_sent(s, handle & ~RAM_HANDLE) && s->pending)
    app_log("event log: could not mark a record as sent, it may be sent twice");
  unlock();
}

int eventlog_save_limits(const limits_t *l)
{
  lock();
  settings.now.limits = *l;
  int ok = flash_ready && settings_save(&settings);
  unlock();
  return ok;
}

/* ------------------------------------------------------------------------ logger ---- */
/* Opens the settings and the event log. The caller holds the mutex. */
static int open_flash(void)
{
  uint32_t size = w25q_size();
  if (size < 2u * KEEP_AT_END)
    return 0;
  uint32_t log_base = size - KEEP_AT_END - FLASH_SECTORS * NOR_SECTOR;
  uint32_t settings_base = log_base - 2u * NOR_SECTOR;
  if (!evstore_open(&flash_log, &flash_nor, log_base, FLASH_SECTORS))
    return 0;
  if (!flash_opened) {                      /* first time since the reset: count this boot */
    if (!settings_open(&settings, &flash_nor, settings_base))
      return 0;
    settings.now.boot++;
    if (!settings_save(&settings))
      return 0;
    flash_opened = 1;
  }
  return 1;
}

static void set_flash_fault(int bad)
{
  app_lock();
  g_status.flash_ok = (uint8_t)!bad;
  g_status.faults = bad ? g_status.faults | FAULT_BIT_FLASH : g_status.faults & ~FAULT_BIT_FLASH;
  app_unlock();
  net_status_changed();
}

static void store(const post_t *p)
{
  event_rec_t r;
  memset(&r, 0, sizeof r);
  wall_time_t t = utc_clock_at(p->uptime_ms);
  r.type = p->type;
  r.boot = g_status.boot;
  r.uptime_ms = p->uptime_ms;
  r.utc_s = t.sec;
  r.utc_ms = t.ms;
  r.value = p->value;

  lock();
  int ok = flash_ready && evstore_append(&flash_log, &r);
  if (ok) {
    write_failures = 0;
    ram_log.next_seq = flash_log.next_seq;  /* one numbering for both memories */
  } else {
    if (flash_ready && ++write_failures >= 3)
      flash_ready = 0;
    ok = evstore_append(&ram_log, &r);
    flash_log.next_seq = ram_log.next_seq;
  }
  int lost_flash = write_failures == 3 && !flash_ready;
  unlock();
  if (lost_flash) {
    write_failures = 0;
    set_flash_fault(1);
    app_log("event log: flash write failed 3 times, events are kept in RAM now");
  }
  app_log("event #%lu %s value %.2f%s", (unsigned long)r.seq, event_text(r.type), (double)r.value,
          ok ? "" : " (NOT STORED)");
}

void task_logger(void *arg)
{
  (void)arg;
  lock();
  evstore_open(&ram_log, &ram_nor, 0, RAM_SECTORS);
  int chip = w25q_init();
  flash_ready = chip && open_flash();
  if (flash_ready)
    ram_log.next_seq = flash_log.next_seq;
  unlock();

  uint32_t boot = flash_ready ? settings.now.boot : rtc_backup_boot_next();
  if (flash_ready)
    rtc_backup_boot_store(boot);
  app_lock();
  g_status.boot = boot;
  g_status.flash_jedec = w25q_jedec_id();
  g_status.flash_size = w25q_size();
  if (flash_ready)
    g_status.limits = settings.now.limits;
  app_unlock();
  set_flash_fault(!flash_ready);
  xEventGroupSetBits(ready, READY);

  if (flash_ready)
    app_log("W25Q flash: JEDEC %06lX, %lu MB, boot #%lu, event log at 0x%06lX, %lu events not sent yet",
            (unsigned long)w25q_jedec_id(), (unsigned long)(w25q_size() >> 20), (unsigned long)boot,
            (unsigned long)flash_log.base, (unsigned long)flash_log.pending);
  else
    app_log("W25Q flash: %s (JEDEC %06lX): events and limits are kept in RAM only, boot #%lu from the RTC backup",
            chip ? "read or write failed" : "NOT FOUND", (unsigned long)w25q_jedec_id(), (unsigned long)boot);
  eventlog_post(EV_BOOT, (float)boot);

  uint32_t last_try = xTaskGetTickCount();
  for (;;) {
    post_t p;
    if (xQueueReceive(queue, &p, pdMS_TO_TICKS(1000)) == pdTRUE)
      store(&p);
    if (!flash_ready && !injected() && xTaskGetTickCount() - last_try > pdMS_TO_TICKS(REOPEN_AFTER_MS)) {
      last_try = xTaskGetTickCount();
      lock();
      uint32_t seq = ram_log.next_seq;
      int ok = w25q_init() && open_flash();
      if (ok) {
        if (flash_log.next_seq < seq)
          flash_log.next_seq = seq;
        flash_ready = 1;
      }
      unlock();
      if (ok) {
        set_flash_fault(0);
        app_log("event log: flash works again");
      }
    }
  }
}

/* ----------------------------------------------------------------------- console ---- */
void eventlog_dump(int n)
{
  for (int src = 0; src < 2; src++) {
    int shown = 0;
    for (int i = 0; i < n; i++) {
      event_rec_t r;
      lock();
      const evstore_t *s = src ? &ram_log : &flash_log;
      int ok = (src || flash_ready) && evstore_newest(s, (uint32_t)i, &r);
      unlock();
      if (!ok)
        break;
      shown++;
      app_log("  #%lu boot %lu up %lu.%03lu s utc %lu.%03u %-12s value %.2f %s", (unsigned long)r.seq,
              (unsigned long)r.boot, (unsigned long)(r.uptime_ms / 1000), (unsigned long)(r.uptime_ms % 1000),
              (unsigned long)r.utc_s, r.utc_ms, event_text(r.type), (double)r.value,
              r.sent == 0xFF ? "NOT SENT YET" : "sent");
    }
    app_log("(%d events from %s, newest first)", shown, src ? "RAM" : "flash");
  }
}

void eventlog_report(void)
{
  app_log("event log: %s, capacity %lu, waiting for the broker: flash %lu + RAM %lu, overwritten unsent %lu, queue full %lu",
          flash_ready ? "flash" : "RAM (flash not usable)", (unsigned long)evstore_capacity(flash_ready ? &flash_log : &ram_log),
          (unsigned long)(flash_ready ? flash_log.pending : 0), (unsigned long)ram_log.pending,
          (unsigned long)(flash_log.lost + ram_log.lost), (unsigned long)queue_full);
}
