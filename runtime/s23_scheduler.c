/* s23_scheduler.c -- LRU + in-flight accounting (see s23_scheduler.h). */
#include "s23_scheduler.h"

#include <string.h>

void s23_sched_init(s23_sched_t *s, size_t capacity_bytes) {
  memset(s, 0, sizeof *s);
  s->capacity_bytes = capacity_bytes;
}

static s23_sched_entry_t *find_entry(s23_sched_t *s, uint64_t id) {
  for (int i = 0; i < s->n; i++)
    if (s->entries[i].id == id) return &s->entries[i];
  return 0;
}

int s23_sched_prefetch(s23_sched_t *s, uint64_t id, size_t bytes) {
  if (!s || bytes == 0) return -1;
  if (bytes > s->capacity_bytes) return -2;
  s23_sched_entry_t *e = find_entry(s, id);
  if (e) {
    if (e->resident || e->in_flight) return 0;   /* already covered */
  } else {
    if (s->n >= S23_SCHED_MAX_ENTRIES) return -1;
    e = &s->entries[s->n++];
    memset(e, 0, sizeof *e);
    e->id = id;
    e->bytes = bytes;
  }
  e->in_flight = 1;
  e->lru_tick = ++s->tick;
  s->in_flight_bytes += bytes;
  return 0;
}

static void evict_lru(s23_sched_t *s) {
  while (s->resident_bytes > s->capacity_bytes && s->n > 0) {
    int victim = -1;
    for (int i = 0; i < s->n; i++)
      if (s->entries[i].resident &&
          (victim < 0 || s->entries[i].lru_tick < s->entries[victim].lru_tick))
        victim = i;
    if (victim < 0) break;
    s->resident_bytes -= s->entries[victim].bytes;
    s->evictions++;
    s->entries[victim] = s->entries[s->n - 1];
    s->n--;
  }
}

void s23_sched_arrive(s23_sched_t *s, uint64_t id) {
  s23_sched_entry_t *e = find_entry(s, id);
  if (!e || !e->in_flight) return;
  e->in_flight = 0;
  e->resident = 1;
  e->lru_tick = ++s->tick;
  s->in_flight_bytes -= e->bytes;
  s->resident_bytes += e->bytes;
  s->bytes_read += e->bytes;
  evict_lru(s);
}

int s23_sched_touch(s23_sched_t *s, uint64_t id) {
  s23_sched_entry_t *e = find_entry(s, id);
  if (!e || !e->resident) return 0;
  e->lru_tick = ++s->tick;
  return 1;
}

void s23_sched_drop(s23_sched_t *s, uint64_t id) {
  for (int i = 0; i < s->n; i++)
    if (s->entries[i].id == id) {
      if (s->entries[i].resident) s->resident_bytes -= s->entries[i].bytes;
      if (s->entries[i].in_flight) s->in_flight_bytes -= s->entries[i].bytes;
      s->entries[i] = s->entries[s->n - 1];
      s->n--;
      return;
    }
}
