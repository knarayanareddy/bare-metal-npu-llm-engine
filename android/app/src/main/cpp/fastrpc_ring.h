/* fastrpc_ring.h -- rpcmem ring for streaming expert bytes to the DSP (P2 groundwork).
 *
 * Every slot is an s23_rpcmem_buf_t (rpcmem_buffer.h): the ONE shared-buffer
 * abstraction. No malloc/aligned_alloc/free touches a DSP-bound byte; rpcmem lifetime
 * (rpcmem_init/rpcmem_deinit) is centralized in rpcmem_buffer.c, which REFUSES to
 * deinitialize while any buffer is live. This header keeps:
 *   - producer/consumer state as C/C++-portable atomics;
 *   - bounds- and alignment-checked pushes against the slot's LOGICAL length
 *     (the padded capacity is never a wire length);
 *   - allocation-failure cleanup that leaves nothing dangling;
 *   - idempotent destroy.
 *
 * Host verification: tests/fastrpc_ring_host_test.c links rpcmem_buffer.c WITHOUT
 * S23_HAVE_RPCMEM (explicit shim with the real rpcmem signatures) and exercises the
 * state machine, fd validity, capacity-vs-logical rounding, per-slot allocation
 * failure, destroy idempotence and the no-deinit-while-live rule. Real rpcmem/FastRPC
 * behavior is device-unverified.
 */
#ifndef S23_FASTRPC_RING_H
#define S23_FASTRPC_RING_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rpcmem_buffer.h"

/* C/C++-portable atomics (the header is shared with the JNI C++ translation unit) */
#if defined(__cplusplus)
#include <atomic>
typedef std::atomic<uint32_t> s23_atomic_u32;
#define S23_ALOAD(p)  ((p)->load())
#define S23_ASTORE(p, v) ((p)->store(v))
#define S23_ACAS(p, exp, des) ((p)->compare_exchange_strong(*(exp), (des)))
#else
#include <stdatomic.h>
typedef _Atomic uint32_t s23_atomic_u32;
#define S23_ALOAD(p)  atomic_load(p)
#define S23_ASTORE(p, v) atomic_store((p), (v))
#define S23_ACAS(p, exp, des) atomic_compare_exchange_strong((p), (exp), (des))
#endif

enum { S23_RING_SLOTS = 4 };

typedef struct {
  s23_rpcmem_buf_t mem;           /* rpcmem slot: fd valid, capacity >= logical_len   */
  s23_atomic_u32 state;           /* 0 free, 1 in flight, 2 done                      */
} s23_ring_slot_t;

typedef struct {
  s23_ring_slot_t slot[S23_RING_SLOTS];
  uint32_t slot_bytes;            /* logical length per slot                          */
  int inited;
} s23_ring_t;

/* field-wise reset (memset is not valid for the C++ atomics in the slot state) */
static inline void s23_ring_reset(s23_ring_t *r) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    memset(&r->slot[i].mem, 0, sizeof r->slot[i].mem);
    S23_ASTORE(&r->slot[i].state, 0u);
  }
  r->slot_bytes = 0;
  r->inited = 0;
}

/* Allocate the ring. Returns 0 on success; on ANY allocation failure every partial
 * allocation is destroyed and nothing is left dangling.
 *   -1 invalid slot size   -2 global init   -3 slot allocation */
static inline int s23_ring_init(s23_ring_t *r, uint32_t slot_bytes) {
  s23_ring_reset(r);
  if (slot_bytes < 64 || slot_bytes > 0x40000000u) return -1;
  if (s23_rpcmem_global_init() != 0) return -2;
  r->slot_bytes = slot_bytes;
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if (s23_rpcmem_buf_init(&r->slot[i].mem, slot_bytes) != 0) {
      for (int j = 0; j < i; j++) s23_rpcmem_buf_destroy(&r->slot[j].mem);
      s23_rpcmem_global_deinit();     /* safe: no buffer is live */
      s23_ring_reset(r);
      return -3;
    }
    S23_ASTORE(&r->slot[i].state, 0u);
  }
  r->inited = 1;
  return 0;
}

static inline void s23_ring_destroy(s23_ring_t *r) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    s23_rpcmem_buf_destroy(&r->slot[i].mem);   /* idempotent */
    S23_ASTORE(&r->slot[i].state, 0u);
  }
  if (r->inited) s23_rpcmem_global_deinit();   /* only after every slot is dead */
  s23_ring_reset(r);
}

/* Acquire a free slot to fill (NULL if all busy). cap_out = LOGICAL length. */
static inline uint8_t *s23_ring_acquire(s23_ring_t *r, uint32_t *cap_out) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    uint32_t expect = 0;
    if (S23_ACAS(&r->slot[i].state, &expect, 1u)) {
      if (cap_out) *cap_out = (uint32_t)r->slot[i].mem.logical_len;
      return (uint8_t *)r->slot[i].mem.ptr;
    }
  }
  return NULL;
}

/* Bounds-checked fill: fails unless the slot is owned (in flight == freshly acquired),
 * off+len fits the LOGICAL length, and off is 64-byte aligned. */
static inline int s23_ring_push(s23_ring_t *r, uint8_t *buf, uint32_t off,
                                const void *data, uint32_t len) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if ((uint8_t *)r->slot[i].mem.ptr != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 1u) return -1;         /* not owned */
    if (off & 63u) return -2;                                    /* misaligned */
    uint32_t logical = (uint32_t)r->slot[i].mem.logical_len;
    if (off > logical || len > logical - off) return -3;  /* out of logical bounds */
    memcpy(buf + off, data, len);
    return 0;
  }
  return -4;   /* unknown slot */
}

/* Mark a slot done (DSP finished) or free it again (CPU aborts). */
static inline int s23_ring_complete(s23_ring_t *r, uint8_t *buf, int ok) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if ((uint8_t *)r->slot[i].mem.ptr != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 1u) return -1;
    S23_ASTORE(&r->slot[i].state, ok ? 2u : 0u);
    return 0;
  }
  return -4;
}

/* Harvest a finished slot; returns it to the free pool. */
static inline int s23_ring_release(s23_ring_t *r, uint8_t *buf) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if ((uint8_t *)r->slot[i].mem.ptr != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 2u) return -1;
    S23_ASTORE(&r->slot[i].state, 0u);
    return 0;
  }
  return -4;
}

#endif /* S23_FASTRPC_RING_H */
