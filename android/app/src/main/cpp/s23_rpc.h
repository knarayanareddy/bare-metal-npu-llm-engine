/* s23_rpc.h -- one call seam between the CPU side and the DSP skel.
 *
 * Two backends behind the same 3-function API:
 *   - S23_HAVE_FASTRPC: the real device path. remote_handle64_open/invoke/close against
 *     the skel library (libcdsprpc.so on the CPU side). UNVERIFIED until built with the
 *     NDK + Hexagon SDK and run on the S23 (see DEVICE_READINESS.md).
 *   - S23_LOCAL_DISPATCH (default): calls s23_dispatch() in-process (the skel compiled
 *     for host). This is how the spike's CPU-side flow -- fixture fill, request layout,
 *     response-tail handling, parity math -- is verified without a device.
 *
 * The buffer contract is the same in both backends (s23_iface.h): request at offset 0,
 * response at the tail.
 */
#ifndef S23_RPC_H
#define S23_RPC_H

#include <stdint.h>
#include <string.h>

#include "s23_iface.h"   /* via -I<repo>/hexagon/skel (see CMakeLists.txt / tests) */

#if defined(S23_HAVE_FASTRPC)
/* Device build: raw FastRPC handle interface from the Hexagon SDK's remote.h.
 * One exported skel method (s23_invoke) receiving the shared buffer; the scalars-in /
 * buffer-inout packing below matches the hand-rolled pattern used by community HTP libs. */
#include <remote.h>
#include "rpcmem.h"

typedef struct { remote_handle64_t h; } s23_rpc_t;

static inline int s23_rpc_open(s23_rpc_t *r, const char *uri) {
  r->h = (remote_handle64_t)-1;
  if (rpcmem_init() != 0) return -1;
  /* uri form: "file://s23_skel.so:/s23_invoke" -- the DSP skel library + entry symbol */
  return remote_handle64_open(uri, &r->h) == 0 ? 0 : -2;
}

static inline int s23_rpc_call(s23_rpc_t *r, uint8_t *buf, uint64_t len) {
  /* one in-out buffer: request in at the head, response out at the tail */
  remote_arg args[2];
  memset(args, 0, sizeof args);
  args[0].buf.pv = (void *)buf;
  args[0].buf.nLen = (uint32_t)len;
  /* scalars: method 1 == s23_invoke(buf, len) */
  uint32_t sc = 0x00010001u;   /* 1 in, 1 in/out buffer (ADSPRPC scalar packing) */
  int rc = remote_handle64_invoke(r->h, sc, args);
  return rc == 0 ? 0 : -3;
}

static inline void s23_rpc_close(s23_rpc_t *r) {
  if (r->h != (remote_handle64_t)-1) remote_handle64_close(r->h);
  r->h = (remote_handle64_t)-1;
  rpcmem_term();
}
#else
/* Host build: the skel dispatcher runs in-process (s23_skel.c compiled with -DS23_HOST_TEST
 * semantics). Byte-identical to the device path from the buffer contract's point of view. */
typedef struct { int dummy; } s23_rpc_t;

#ifdef __cplusplus
extern "C"
#endif
int s23_dispatch(uint8_t *buf, uint64_t len);   /* from hexagon/skel/s23_skel.c */

static inline int s23_rpc_open(s23_rpc_t *r, const char *uri) {
  (void)r; (void)uri;
  return 0;
}

static inline int s23_rpc_call(s23_rpc_t *r, uint8_t *buf, uint64_t len) {
  (void)r;
  /* contract: 0 = the call round-tripped and the response tail is valid; the OP status
   * is read from resp->status by the caller. Only "no response written" is a transport error. */
  int st = s23_dispatch(buf, len);
  return st == S23_ERR_TOO_SMALL ? -3 : 0;
}

static inline void s23_rpc_close(s23_rpc_t *r) { (void)r; }
#endif

#endif /* S23_RPC_H */
