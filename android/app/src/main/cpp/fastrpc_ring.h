/* fastrpc_ring.h -- rpcmem ring for streaming expert bytes to the DSP (P2 groundwork).
 *
 * Fixes over the review draft (github-repo-review.md 3.4):
 *   - calls rpcmem_init()/rpcmem_term() once (the draft skipped init);
 *   - producer/consumer state is _Atomic (the draft used a volatile busy flag);
 *   - every push is bounds- and alignment-checked against the slot size;
 *   - an allocation failure frees everything already allocated (the draft leaked).
 *
 * The ring owns N rpcmem slots shared with the DSP through FastRPC. Ownership is a small
 * atomic state machine per slot:
 *   0 = free (CPU may fill), 1 = in flight (DSP side may read), 2 = done (CPU may harvest).
 * A slot's payload is bounded by `cap` bytes; the response tail convention of s23_iface.h
 * is enforced by the caller (see s23_call).
 *
 * Host verification: tests/fastrpc_ring_host_test.c compiles this header with
 * S23_RING_HOST_TEST (rpcmem shimmed to malloc) and exercises the state machine, bounds
 * rejection and failure cleanup. The real rpcmem/FastRPC behavior is device-unverified.
 */
#ifndef S23_FASTRPC_RING_H
#define S23_FASTRPC_RING_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

#if defined(S23_HAVE_RPCMEM)
#include "rpcmem.h"     /* Hexagon SDK: rpcmem_init/rpcmem_term/rpcmem_alloc/rpcmem_free */
#else
/* host-test shim: malloc-backed slots with the same signatures. Setting
 * S23_SHIM_ALLOC_FAIL_AT=<n> makes the (n+1)-th rpcmem_alloc call fail, so the ring's
 * allocation-failure cleanup path can be tested. */
#include <stdio.h>
static inline int rpcmem_init(void) { return 0; }
static inline void rpcmem_term(void) {}
static inline void *rpcmem_alloc(int heapid, unsigned int flags, int size) {
  (void)heapid; (void)flags;
  static int call = 0;
  const char *fail = getenv("S23_SHIM_ALLOC_FAIL_AT");
  int is_fail = fail && atoi(fail) == call;
  call++;
  if (is_fail) return NULL;
  void *p = NULL;
  if (size <= 0) return NULL;
  if (posix_memalign(&p, 4096, (size_t)size) != 0) return NULL;
  return p;
}
static inline void rpcmem_free(void *p) { free(p); }
#endif

enum { S23_RING_SLOTS = 4 };

typedef struct {
  uint8_t *buf;                     /* slot_bytes, 64-byte aligned                    */
  uint32_t cap;                     /* usable bytes per slot                          */
  s23_atomic_u32 state;           /* 0 free, 1 in flight, 2 done                    */
} s23_ring_slot_t;

typedef struct {
  s23_ring_slot_t slot[S23_RING_SLOTS];
  uint32_t slot_bytes;
  int inited;                       /* rpcmem_init called                             */
} s23_ring_t;

/* field-wise reset (memset is not valid for the C++ atomics in the slot state) */
static inline void s23_ring_reset(s23_ring_t *r) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    r->slot[i].buf = NULL;
    r->slot[i].cap = 0;
    S23_ASTORE(&r->slot[i].state, 0u);
  }
  r->slot_bytes = 0;
  r->inited = 0;
}

/* Allocate the ring. Returns 0 on success; on ANY allocation failure every partial
 * allocation is freed and nothing is left dangling. */
static inline int s23_ring_init(s23_ring_t *r, uint32_t slot_bytes) {
  s23_ring_reset(r);
  if (slot_bytes < 64) return -1;
  if (rpcmem_init() != 0) return -2;          /* must be called before any rpcmem_alloc */
  r->inited = 1;
  r->slot_bytes = slot_bytes;
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    r->slot[i].buf = (uint8_t *)rpcmem_alloc(25 /* HEAPID_SYSTEM */, 1 /* RPCMEM_DEFAULT */, (int)slot_bytes);
    if (!r->slot[i].buf) {
      for (int j = 0; j < i; j++) rpcmem_free(r->slot[j].buf);
      rpcmem_term();
      s23_ring_reset(r);
      return -3;
    }
    r->slot[i].cap = slot_bytes;
    S23_ASTORE(&r->slot[i].state, 0u);
  }
  return 0;
}

static inline void s23_ring_destroy(s23_ring_t *r) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if (r->slot[i].buf) rpcmem_free(r->slot[i].buf);
    r->slot[i].buf = NULL;
  }
  if (r->inited) rpcmem_term();
  s23_ring_reset(r);
}

/* Acquire a free slot to fill (NULL if all busy). */
static inline uint8_t *s23_ring_acquire(s23_ring_t *r, uint32_t *cap_out) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    uint32_t expect = 0;
    if (S23_ACAS(&r->slot[i].state, &expect, 1u)) {
      if (cap_out) *cap_out = r->slot[i].cap;
      return r->slot[i].buf;
    }
  }
  return NULL;
}

/* Bounds-checked fill: fails unless the slot is owned (in flight == freshly acquired),
 * off+len fits the slot, and off is 64-byte aligned. */
static inline int s23_ring_push(s23_ring_t *r, uint8_t *buf, uint32_t off,
                                const void *data, uint32_t len) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if (r->slot[i].buf != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 1u) return -1;         /* not owned */
    if (off & 63u) return -2;                                    /* misaligned */
    if (off > r->slot[i].cap || len > r->slot[i].cap - off) return -3;  /* out of bounds */
    memcpy(buf + off, data, len);
    return 0;
  }
  return -4;   /* unknown slot */
}

/* Mark a slot done (DSP finished) or free it again (CPU aborts). */
static inline int s23_ring_complete(s23_ring_t *r, uint8_t *buf, int ok) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if (r->slot[i].buf != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 1u) return -1;
    S23_ASTORE(&r->slot[i].state, ok ? 2u : 0u);
    return 0;
  }
  return -4;
}

/* Harvest a finished slot; returns it to the free pool. */
static inline int s23_ring_release(s23_ring_t *r, uint8_t *buf) {
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    if (r->slot[i].buf != buf) continue;
    if (S23_ALOAD(&r->slot[i].state) != 2u) return -1;
    S23_ASTORE(&r->slot[i].state, 0u);
    return 0;
  }
  return -4;
}

#endif /* S23_FASTRPC_RING_H */
