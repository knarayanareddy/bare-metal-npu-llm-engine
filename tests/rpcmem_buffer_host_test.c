/* rpcmem_buffer_host_test -- host verification of the shared-buffer wrapper (PR 3).
 *
 * Links android/app/src/main/cpp/rpcmem_buffer.c WITHOUT S23_HAVE_RPCMEM (the explicit
 * shim with the real rpcmem API signatures) and verifies:
 *   - size validation: logical_len == 0 rejected; padded capacity beyond the rpcmem_alloc
 *     int limit rejected;
 *   - 64-byte capacity rounding with logical_len preserved (65 -> cap 128 / len 65);
 *   - fd validity (rpcmem_to_fd >= 0) while the buffer is live;
 *   - allocator pairing: every alloc has exactly one free (rpcmem_free of a foreign
 *     pointer aborts -- that contract is exercised implicitly by the pairing counts);
 *   - destroy idempotence; live_count bookkeeping;
 *   - rpcmem_deinit is refused while a buffer is live, allowed when none is.
 *
 * Real rpcmem/device behavior remains UNVERIFIED. Host results report "shim", never
 * "rpcmem".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../android/app/src/main/cpp/rpcmem_buffer.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
  if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

extern int s23_rpcmem_shim_live(void);
extern int s23_rpcmem_shim_calls(void);
extern int s23_rpcmem_shim_allocs(void);
extern int s23_rpcmem_shim_frees(void);

int main(void) {
  CHECK(strcmp(s23_rpcmem_kind(), "shim") == 0, "host test must report shim, got %s", s23_rpcmem_kind());

  /* size validation */
  s23_rpcmem_buf_t b;
  CHECK(s23_rpcmem_buf_init(&b, 0) == -1, "zero length must be rejected");
  CHECK(s23_rpcmem_buf_init(&b, (size_t)INT32_MAX + 64) == -1, "beyond rpcmem_alloc int limit must be rejected");
  CHECK(s23_rpcmem_live_count() == 0, "rejected inits must not count as live");

  /* rounding + fd + logical */
  CHECK(s23_rpcmem_buf_init(&b, 65) == 0, "init(65)");
  CHECK(b.capacity == 128, "capacity must round up to 128, got %zu", b.capacity);
  CHECK(b.logical_len == 65, "logical must stay 65, got %zu", b.logical_len);
  CHECK(b.fd >= 0, "fd invalid");
  CHECK(((uintptr_t)b.ptr & 63u) == 0, "ptr must be 64-byte aligned");
  CHECK(s23_rpcmem_live_count() == 1, "live count");

  /* global init refcounts with the buffer still live */
  CHECK(s23_rpcmem_global_deinit() == -1, "deinit must be refused while a buffer is live");
  CHECK(s23_rpcmem_global_init() == 0, "extra global init is fine (refcounted)");

  /* destroy idempotence + pairing */
  s23_rpcmem_buf_destroy(&b);
  s23_rpcmem_buf_destroy(&b);   /* no-op */
  CHECK(s23_rpcmem_live_count() == 0, "live count after destroy");
  CHECK(s23_rpcmem_shim_live() == 0, "shim live");
  CHECK(s23_rpcmem_global_deinit() == 0, "deinit when nothing is live");
  s23_rpcmem_global_deinit();   /* idempotent */

  /* exact-multiple stays exact */
  CHECK(s23_rpcmem_buf_init(&b, 64) == 0, "init(64)");
  CHECK(b.capacity == 64 && b.logical_len == 64, "64 -> 64/64");
  s23_rpcmem_buf_destroy(&b);

  /* allocator pairing across the whole run */
  CHECK(s23_rpcmem_shim_allocs() == s23_rpcmem_shim_frees(), "pairing: %d allocs vs %d frees",
        s23_rpcmem_shim_allocs(), s23_rpcmem_shim_frees());

  if (failures) { printf("rpcmem_buffer_host_test: %d FAILURES\n", failures); return 1; }
  printf("rpcmem_buffer_host_test: all checks passed (rpcmem itself remains device-unverified)\n");
  return 0;
}
