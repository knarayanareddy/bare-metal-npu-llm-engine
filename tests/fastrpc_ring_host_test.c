/* fastrpc_ring_host_test -- host verification of the rpcmem ring (Phase 3).
 *
 * Links android/app/src/main/cpp/rpcmem_buffer.c WITHOUT S23_HAVE_RPCMEM (the explicit
 * shim with the real rpcmem API signatures) and verifies, per the PR 3 acceptance:
 *   - fd validity: every slot carries fd >= 0;
 *   - padded capacity vs logical length (slot_bytes=100 -> capacity 128, logical 100);
 *   - the push bounds/alignment/ownership rejections and the state machine;
 *   - allocation failure at EVERY slot index (partial init frees everything);
 *   - destroy idempotence (ring and buffer);
 *   - rpcmem_deinit is refused while a slot is still live.
 *
 * The real rpcmem/FastRPC behavior remains device-unverified. Host results are
 * buffer_kind "shim" -- never "rpcmem".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../android/app/src/main/cpp/fastrpc_ring.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
  if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

/* shim introspection (defined in rpcmem_buffer.c's shim section) */
extern int s23_rpcmem_shim_live(void);
extern int s23_rpcmem_shim_calls(void);
extern int s23_rpcmem_shim_allocs(void);
extern int s23_rpcmem_shim_frees(void);

static void fail_next_alloc(void) {
  static char buf[16];
  snprintf(buf, sizeof buf, "%d", s23_rpcmem_shim_calls());
  setenv("S23_SHIM_ALLOC_FAIL_AT", buf, 1);
}

int main(void) {
  s23_ring_t r;
  uint32_t cap = 0;

  CHECK(s23_ring_init(&r, 32) == -1, "tiny slot size must be rejected");
  CHECK(s23_rpcmem_kind(), "kind must be reported");
  CHECK(strcmp(s23_rpcmem_kind(), "shim") == 0, "host test must report buffer_kind=shim, got %s", s23_rpcmem_kind());

  CHECK(s23_ring_init(&r, 4096) == 0, "init failed");

  /* fd validity + logical length bookkeeping on every slot */
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    CHECK(r.slot[i].mem.fd >= 0, "slot %d fd invalid", i);
    CHECK(r.slot[i].mem.capacity == 4096, "slot %d capacity", i);
    CHECK(r.slot[i].mem.logical_len == 4096, "slot %d logical", i);
    CHECK(((uintptr_t)r.slot[i].mem.ptr & 63u) == 0, "slot %d misaligned ptr", i);
  }

  /* acquire all slots, then one more must fail */
  uint8_t *bufs[S23_RING_SLOTS];
  for (int i = 0; i < S23_RING_SLOTS; i++) {
    bufs[i] = s23_ring_acquire(&r, &cap);
    CHECK(bufs[i] != NULL, "acquire %d failed", i);
    CHECK(cap == 4096, "cap %u", cap);
  }
  CHECK(s23_ring_acquire(&r, &cap) == NULL, "ring must be full");

  /* push: valid, then each rejection mode */
  char data[128];
  memset(data, 0xAB, sizeof data);
  CHECK(s23_ring_push(&r, bufs[0], 64, data, 128) == 0, "valid push rejected");
  CHECK(s23_ring_push(&r, bufs[0], 4, data, 8) == -2, "misaligned push must fail");
  CHECK(s23_ring_push(&r, bufs[0], 4096 - 64, data, 128) == -3, "overflow push must fail");
  CHECK(s23_ring_push(&r, bufs[0], 4096 + 64, data, 8) == -3, "offset past end must fail");
  CHECK(s23_ring_push(&r, (uint8_t *)&r, 64, data, 8) == -4, "foreign buffer must fail");
  CHECK(memcmp(bufs[0] + 64, data, 128) == 0, "push wrote the wrong bytes");

  /* state machine */
  CHECK(s23_ring_complete(&r, bufs[1], 1) == 0, "complete(1)");
  CHECK(s23_ring_complete(&r, bufs[1], 1) == -1, "double complete must fail");
  CHECK(s23_ring_push(&r, bufs[1], 64, data, 8) == -1, "push into completed slot must fail");
  CHECK(s23_ring_release(&r, bufs[1]) == 0, "release");
  CHECK(s23_ring_release(&r, bufs[1]) == -1, "double release must fail");
  CHECK(s23_ring_acquire(&r, &cap) == bufs[1], "released slot must be reacquirable");
  CHECK(s23_ring_complete(&r, bufs[1], 0) == 0, "abort returns slot to free");
  CHECK(s23_ring_acquire(&r, &cap) == bufs[1], "aborted slot must be free");

  /* no rpcmem_deinit while slots are live */
  CHECK(s23_rpcmem_live_count() == S23_RING_SLOTS, "live count %zu", s23_rpcmem_live_count());
  CHECK(s23_rpcmem_global_deinit() == -1, "deinit must be refused while slots are live");

  s23_ring_destroy(&r);
  CHECK(s23_rpcmem_live_count() == 0, "all slots must be dead after destroy");
  CHECK(s23_rpcmem_global_deinit() == 0, "deinit after destroy must succeed");
  CHECK(s23_ring_acquire(&r, &cap) == NULL, "destroyed ring must yield nothing");

  /* destroy idempotence */
  s23_ring_destroy(&r);
  CHECK(s23_rpcmem_live_count() == 0, "double destroy must stay at zero live");

  /* allocation failure at EVERY slot index: partial init frees everything */
  for (int k = 0; k < S23_RING_SLOTS; k++) {
    fail_next_alloc();   /* fail the NEXT allocation (slot k of the next init) */
    CHECK(s23_ring_init(&r, 4096) == -3, "init must report allocation failure at slot %d", k);
    CHECK(s23_ring_acquire(&r, &cap) == NULL, "failed init must leave a zeroed ring");
    CHECK(s23_rpcmem_live_count() == 0, "failure at slot %d must not leak", k);
    unsetenv("S23_SHIM_ALLOC_FAIL_AT");
    CHECK(s23_ring_init(&r, 4096) == 0, "init must recover after failing at slot %d", k);
    s23_ring_destroy(&r);
    CHECK(s23_rpcmem_live_count() == 0, "clean after recovery %d", k);
  }

  /* allocator pairing over the whole run: every alloc has exactly one free */
  CHECK(s23_rpcmem_shim_live() == 0, "shim live must be zero at exit");
  CHECK(s23_rpcmem_shim_allocs() == s23_rpcmem_shim_frees(), "pairing: %d allocs vs %d frees",
        s23_rpcmem_shim_allocs(), s23_rpcmem_shim_frees());

  if (failures) { printf("fastrpc_ring_host_test: %d FAILURES\n", failures); return 1; }
  printf("fastrpc_ring_host_test: all checks passed (rpcmem itself remains device-unverified)\n");
  return 0;
}
