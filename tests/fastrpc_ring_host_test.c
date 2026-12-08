/* fastrpc_ring_host_test -- host verification of the rpcmem ring (Phase 3).
 *
 * Compiles android/app/src/main/cpp/fastrpc_ring.h with the malloc shim (S23_RING_HOST_TEST
 * not needed: the shim is the default without S23_HAVE_RPCMEM) and verifies:
 *   - init/destroy hygiene and full-slot acquire behavior;
 *   - the push bounds/alignment/ownership rejections;
 *   - the complete/release state machine (including invalid transitions);
 *   - cleanup after a simulated mid-allocation failure leaves no dangling state.
 *
 * The real rpcmem/FastRPC behavior remains device-unverified.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../android/app/src/main/cpp/fastrpc_ring.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
  if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

int main(void) {
  s23_ring_t r;
  uint32_t cap = 0;

  CHECK(s23_ring_init(&r, 32) == -1, "tiny slot size must be rejected");
  CHECK(s23_ring_init(&r, 4096) == 0, "init failed");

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

  s23_ring_destroy(&r);
  CHECK(s23_ring_acquire(&r, &cap) == NULL, "destroyed ring must yield nothing");

  /* allocation-failure cleanup: first init made 4 alloc calls (indexes 0..3); fail index 4 */
  setenv("S23_SHIM_ALLOC_FAIL_AT", "4", 1);
  CHECK(s23_ring_init(&r, 4096) == -3, "init must report allocation failure");
  CHECK(s23_ring_acquire(&r, &cap) == NULL, "failed init must leave a zeroed ring");
  unsetenv("S23_SHIM_ALLOC_FAIL_AT");
  CHECK(s23_ring_init(&r, 4096) == 0, "init must recover after a failed attempt");
  s23_ring_destroy(&r);

  if (failures) { printf("fastrpc_ring_host_test: %d FAILURES\n", failures); return 1; }
  printf("fastrpc_ring_host_test: all checks passed (rpcmem itself remains device-unverified)\n");
  return 0;
}
