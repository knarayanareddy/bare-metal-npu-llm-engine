/* rpcmem_buffer.h -- the ONE shared-buffer abstraction for every CPU<->DSP buffer.
 *
 * Every buffer that crosses FastRPC must be SDK rpcmem (never malloc/aligned_alloc):
 * rpcmem_alloc(RPCMEM_HEAP_ID_SYSTEM, RPCMEM_DEFAULT_FLAGS, capacity) + rpcmem_to_fd.
 * This wrapper owns:
 *   - size validation (logical_len > 0; padded capacity within the rpcmem_alloc int limit);
 *   - 64-byte capacity rounding (fixes the aligned_alloc-with-non-multiple-size contract
 *     bug in the old code);
 *   - the distinction between padded `capacity` and `logical_len`: the wire length, the
 *     response tail, and every payload offset use LOGICAL_LEN, never the padded capacity;
 *   - fd validity (rpcmem_to_fd must yield fd >= 0 for the duration of the call);
 *   - process-wide rpcmem lifetime (rpcmem_init once; rpcmem_deinit only when NO buffer
 *     is live -- enforced, not assumed).
 *
 * API verified against the public rpcmem.h (qualcomm/fastrpc inc/rpcmem.h):
 *   void  rpcmem_init(void);      void  rpcmem_deinit(void);
 *   void *rpcmem_alloc(int heapid, uint32_t flags, int size);   -- >2 GiB needs alloc2
 *   void  rpcmem_free(void *po);  int   rpcmem_to_fd(void *po);
 *   RPCMEM_HEAP_ID_SYSTEM, RPCMEM_DEFAULT_FLAGS
 * ("When rpcmem symbols come from libcdsprpc.so, rpcmem_init/deinit are not required"
 * -- but calling them once per process is correct for the static-library case too.)
 *
 * Host tests compile rpcmem_buffer.c WITHOUT S23_HAVE_RPCMEM: an EXPLICIT shim with the
 * real API signatures backs the same wrapper and tracks allocator pairing (every alloc
 * has exactly one free; to_fd/free only accept known pointers; S23_SHIM_ALLOC_FAIL_AT=<n>
 * fails the n-th allocation). Host results report buffer_kind "shim" -- NEVER "rpcmem".
 * Device behavior (real rpcmem/fd mapping) remains UNVERIFIED until hardware evidence.
 */
#ifndef S23_RPCMEM_BUFFER_H
#define S23_RPCMEM_BUFFER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { S23_RPCMEM_ALIGN = 64 };

typedef struct {
  void *ptr;          /* padded capacity bytes, S23_RPCMEM_ALIGN-aligned            */
  int fd;             /* rpcmem_to_fd result (>= 0 while the buffer is live)        */
  size_t capacity;    /* logical_len rounded up to S23_RPCMEM_ALIGN                 */
  size_t logical_len; /* the wire length: offsets/response tail use THIS, not cap   */
} s23_rpcmem_buf_t;

/* Process-wide rpcmem lifetime (refcounted; call deinit only after all buffers are
 * destroyed -- the wrapper REFUSES to deinit while any buffer is live). */
int s23_rpcmem_global_init(void);
int s23_rpcmem_global_deinit(void);   /* 0 = deinitialized; -1 = refused (live buffers) */
size_t s23_rpcmem_live_count(void);   /* buffers currently allocated                  */

/* "rpcmem"        -- real rpcmem allocation has succeeded (device build only);
 * "shim"          -- host-test shim (NOT real rpcmem, never device evidence);
 * "rpcmem-none"   -- device build but no real allocation has succeeded yet. */
const char *s23_rpcmem_kind(void);

/* Owning buffer ops. init returns 0 on success:
 *   -1 invalid logical_len (0, or padded capacity beyond the rpcmem_alloc int limit)
 *   -2 global init failed
 *   -3 rpcmem_alloc failed
 *   -4 rpcmem_to_fd invalid (< 0) -- the allocation is freed again, nothing leaks
 * destroy is idempotent (a second call is a no-op). */
int s23_rpcmem_buf_init(s23_rpcmem_buf_t *buf, size_t logical_len);
void s23_rpcmem_buf_destroy(s23_rpcmem_buf_t *buf);

#ifdef __cplusplus
}
#endif
#endif /* S23_RPCMEM_BUFFER_H */
