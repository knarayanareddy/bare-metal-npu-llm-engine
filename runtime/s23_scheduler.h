/* s23_scheduler.h -- expert/Engram scheduling (brief PR 8.2.4), host-testable.
 *
 * Pure accounting logic for the WeightStore cache policy:
 *   - LRU eviction over resident expert/Engram entries,
 *   - in-flight prefetch is tracked SEPARATELY and is NEVER counted as
 *     cache-resident (brief 8.2.4: "Never counts in-flight data as
 *     cache-resident"),
 *   - byte accounting for every read (feeds the evidence model).
 * The device I/O path itself (O_DIRECT streaming) lives in the WeightStore and
 * is measured by tools/ufs_bench; this module is the policy the host tests pin.
 */
#ifndef S23_SCHEDULER_H
#define S23_SCHEDULER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S23_SCHED_MAX_ENTRIES 128

typedef struct {
  uint64_t id;             /* expert-row id (routing target)                  */
  size_t bytes;
  int resident;            /* fully in cache                                  */
  int in_flight;           /* requested, not yet arrived                      */
  uint64_t lru_tick;       /* higher = more recently used                     */
} s23_sched_entry_t;

typedef struct {
  s23_sched_entry_t entries[S23_SCHED_MAX_ENTRIES];
  int n;
  size_t capacity_bytes;
  size_t resident_bytes;   /* NEVER includes in-flight bytes                  */
  size_t in_flight_bytes;
  uint64_t tick;
  uint64_t bytes_read;     /* cumulative accounted I/O                        */
  uint64_t evictions;
} s23_sched_t;

void s23_sched_init(s23_sched_t *s, size_t capacity_bytes);

/* Mark `bytes` of `id` as requested (in flight). Returns 0, or -1 on bad args,
 * or -2 when the entry alone exceeds the cache capacity (never admitted). */
int s23_sched_prefetch(s23_sched_t *s, uint64_t id, size_t bytes);

/* Prefetch completion: in-flight becomes resident (bytes_read += bytes),
 * evicting LRU entries as needed to honor the capacity. */
void s23_sched_arrive(s23_sched_t *s, uint64_t id);

/* Touch a resident entry (LRU update). Returns 1 if resident, 0 otherwise. */
int s23_sched_touch(s23_sched_t *s, uint64_t id);

/* Drop every state of `id`. */
void s23_sched_drop(s23_sched_t *s, uint64_t id);

#ifdef __cplusplus
}
#endif
#endif /* S23_SCHEDULER_H */
