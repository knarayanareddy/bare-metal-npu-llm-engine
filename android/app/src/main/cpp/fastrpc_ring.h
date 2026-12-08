/* fastrpc_ring.h -- double-buffered rpcmem ring for CPU -> DSP expert streaming.
 *
 * SCAFFOLD for the Phase 5 spike / P4 scheduler: the CPU I/O thread fills the back buffer
 * with streamed expert bytes (or Engram pages), flips it to the DSP, and refills the other
 * one -- the host analogue of the UDMA double-buffer described in prototype/README.md.
 *
 * On device, buffers come from rpcmem (Qualcomm) so they are physically contiguous and
 * mappable into the DSP VA window; on host they are plain aligned allocations and the same
 * logic runs in tests. See ../../../../hexagon/README.md.
 */
#ifndef S23_FASTRPC_RING_H
#define S23_FASTRPC_RING_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include "AEEStdDef.h"
#include "rpcmem.h"
#include "remote.h"
#define S23_RING_ALLOC(sz)   rpcmem_alloc(RPCMEM_HEAP_ID_SYSTEM, RPCMEM_DEFAULT_FLAGS, (sz))
#define S23_RING_FREE(p)     rpcmem_free(p)
#else
#define S23_RING_ALLOC(sz)   aligned_alloc(64, (sz))
#define S23_RING_FREE(p)     free(p)
#endif

typedef struct {
  uint8_t *buf[2];   /* two identical slots */
  uint64_t slot_bytes;
  int front;         /* slot the DSP reads */
  volatile int busy; /* front slot in flight */
} s23_ring_t;

static inline int s23_ring_init(s23_ring_t *r, uint64_t slot_bytes) {
  memset(r, 0, sizeof *r);
  r->slot_bytes = (slot_bytes + 63) & ~63ull;
  for (int i = 0; i < 2; i++) {
    r->buf[i] = (uint8_t *)S23_RING_ALLOC(r->slot_bytes);
    if (!r->buf[i]) return -1;
    memset(r->buf[i], 0, r->slot_bytes);
  }
  return 0;
}

static inline void s23_ring_destroy(s23_ring_t *r) {
  for (int i = 0; i < 2; i++) { S23_RING_FREE(r->buf[i]); r->buf[i] = NULL; }
}

/* Producer (CPU I/O thread): returns the writable slot (the one NOT in flight). */
static inline uint8_t *s23_ring_back(s23_ring_t *r) { return r->buf[1 - r->front]; }

/* Producer: publish the back slot to the DSP. Returns the slot handed over. */
static inline uint8_t *s23_ring_flip(s23_ring_t *r) {
  uint8_t *p = r->buf[1 - r->front];
  r->front = 1 - r->front;
  r->busy = 1;
  return p;
}

/* Consumer/completion: DSP finished the front slot. */
static inline void s23_ring_done(s23_ring_t *r) { r->busy = 0; }

#endif /* S23_FASTRPC_RING_H */
