/* rpcmem_buffer.c -- see rpcmem_buffer.h. One translation unit so the shim's pairing
 * registry and the process-wide rpcmem lifetime have exactly one owner. */
#include "rpcmem_buffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(S23_HAVE_RPCMEM)
/* device build: the Hexagon SDK's rpcmem (linked via libcdsprpc.so / rpcmem library) */
#include <rpcmem.h>
#else
/* ---- EXPLICIT host-test shim: real rpcmem signatures, tracked allocator pairing ----
 * NOT real rpcmem. Exercises the wrapper's contract only; host results are "shim". */
#include <limits.h>

#define RPCMEM_HEAP_ID_SYSTEM 25   /* matches the public rpcmem.h */
#define RPCMEM_DEFAULT_FLAGS 1     /* RPCMEM_FLAG_CACHED          */

enum { SHIM_MAX = 64 };
static struct { void *p; int fd; int size; } shim_tab[SHIM_MAX];
static int shim_alloc_calls, shim_free_calls, shim_live, shim_failed_calls;

void rpcmem_init(void) {}
void rpcmem_deinit(void) {}

void *rpcmem_alloc(int heapid, uint32_t flags, int size) {
  (void)heapid; (void)flags;
  if (size <= 0) return NULL;
  const char *fail = getenv("S23_SHIM_ALLOC_FAIL_AT");
  if (fail && atoi(fail) == shim_alloc_calls) { shim_alloc_calls++; shim_failed_calls++; return NULL; }
  shim_alloc_calls++;
  void *p = NULL;
  if (posix_memalign(&p, S23_RPCMEM_ALIGN, (size_t)size) != 0) return NULL;
  memset(p, 0, (size_t)size);
  for (int i = 0; i < SHIM_MAX; i++) {
    if (!shim_tab[i].p) {
      shim_tab[i].p = p;
      shim_tab[i].fd = 1000 + i;      /* stable fake fd: tests check validity + pairing */
      shim_tab[i].size = size;
      shim_live++;
      return p;
    }
  }
  free(p);
  return NULL;
}

void rpcmem_free(void *po) {
  if (!po) return;
  for (int i = 0; i < SHIM_MAX; i++) {
    if (shim_tab[i].p == po) {
      shim_tab[i].p = NULL;
      free(po);
      shim_free_calls++;
      shim_live--;
      return;
    }
  }
  fprintf(stderr, "rpcmem shim: free() of a foreign pointer %p (allocator pairing broken)\n", po);
  abort();
}

int rpcmem_to_fd(void *po) {
  for (int i = 0; i < SHIM_MAX; i++)
    if (shim_tab[i].p == po) return shim_tab[i].fd;
  return -1;   /* unknown pointer: fd is invalid, exactly like the real contract on error */
}

/* pairing introspection for the host tests: `calls` counts attempts (the fail_inject
 * index space), `allocs` counts SUCCESSFUL allocations so allocs == frees is the
 * pairing invariant even when failures are injected. */
int s23_rpcmem_shim_live(void);
int s23_rpcmem_shim_live(void) { return shim_live; }
int s23_rpcmem_shim_calls(void);
int s23_rpcmem_shim_calls(void) { return shim_alloc_calls; }
int s23_rpcmem_shim_allocs(void);
int s23_rpcmem_shim_allocs(void) { return shim_alloc_calls - shim_failed_calls; }
int s23_rpcmem_shim_frees(void);
int s23_rpcmem_shim_frees(void) { return shim_free_calls; }
int s23_rpcmem_shim_failed(void);
int s23_rpcmem_shim_failed(void) { return shim_failed_calls; }
#endif

/* ---- process-wide lifetime (refcounted; one owner: this TU) ------------------ */
static int g_inited, g_refs, g_live;
#if defined(S23_HAVE_RPCMEM)
static int g_real_ok;
#endif

int s23_rpcmem_global_init(void) {
  if (g_refs == 0 && !g_inited) {
    rpcmem_init();        /* void; correct for both libcdsprpc.so and static-lib cases */
    g_inited = 1;
  }
  g_refs++;
  return 0;
}

int s23_rpcmem_global_deinit(void) {
  if (g_live > 0) return -1;      /* refused: a buffer is still live */
  if (!g_inited) return 0;        /* idempotent */
  if (g_refs > 0 && --g_refs > 0) return 0;
  rpcmem_deinit();
  g_inited = 0;
  return 0;
}

size_t s23_rpcmem_live_count(void) { return (size_t)g_live; }

const char *s23_rpcmem_kind(void) {
#if defined(S23_HAVE_RPCMEM)
  return g_real_ok ? "rpcmem" : "rpcmem-none";
#else
  return "shim";
#endif
}

int s23_rpcmem_buf_init(s23_rpcmem_buf_t *buf, size_t logical_len) {
  if (!buf) return -1;
  memset(buf, 0, sizeof *buf);
  if (logical_len == 0) return -1;
  size_t capacity = (logical_len + (S23_RPCMEM_ALIGN - 1)) & ~(size_t)(S23_RPCMEM_ALIGN - 1);
  if (capacity < logical_len) return -1;                       /* overflow */
  if (capacity > (size_t)INT32_MAX) return -1;                 /* rpcmem_alloc int limit
                                                                * (>2 GiB needs alloc2) */
  if (s23_rpcmem_global_init() != 0) return -2;
  void *p = rpcmem_alloc(RPCMEM_HEAP_ID_SYSTEM, RPCMEM_DEFAULT_FLAGS, (int)capacity);
  if (!p) { s23_rpcmem_global_deinit(); return -3; }
  int fd = rpcmem_to_fd(p);
  if (fd < 0) {
    rpcmem_free(p);
    s23_rpcmem_global_deinit();
    return -4;
  }
  buf->ptr = p;
  buf->fd = fd;
  buf->capacity = capacity;
  buf->logical_len = logical_len;
  g_live++;
#if defined(S23_HAVE_RPCMEM)
  g_real_ok = 1;   /* a REAL rpcmem allocation succeeded (device evidence gate) */
#endif
  return 0;
}

void s23_rpcmem_buf_destroy(s23_rpcmem_buf_t *buf) {
  if (!buf || !buf->ptr) return;   /* idempotent */
  rpcmem_free(buf->ptr);
  memset(buf, 0, sizeof *buf);     /* fd is invalidated with the buffer */
  if (g_live > 0) g_live--;
}
