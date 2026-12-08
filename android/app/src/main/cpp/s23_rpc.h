/* s23_rpc.h -- one call seam between the CPU side and the DSP skel.
 *
 * Two backends behind the same 3-function API (s23_rpc_open/s23_rpc_call/s23_rpc_close):
 *
 *   - S23_HAVE_FASTRPC (device build): the real FastRPC path through the QAIC-GENERATED
 *     stub (s23_stub.c) -- s23_open(s23_URI "&_dom=cdsp", &h) / s23_invoke(h, buf, len) /
 *     s23_close(h). The generated stub owns method indices, scalar packing, buffer
 *     lengths and cache operations; NO manual remote_handle64_invoke or scalar constants
 *     exist in this repo (enforced by android/tests/no_manual_abi_test.sh). UNVERIFIED
 *     until built with the NDK + Hexagon SDK and run on the S23 (DEVICE_READINESS.md).
 *
 *   - LOCAL_REFERENCE (host build, the default): calls s23_dispatch() in-process (the DSP
 *     implementation compiled for host). This backend exists ONLY to verify the CPU-side
 *     flow -- fixture fill, request layout, response-tail handling, parity math -- without
 *     a device. It does NOT exercise FastRPC, the generated stub, rpcmem, or the DSP, and
 *     nothing measured through it may be presented as device evidence.
 *
 * The buffer contract is the same in both backends (s23_iface.h): request at offset 0,
 * response at the tail. Every CPU<->DSP buffer is SDK rpcmem via the shared wrapper
 * (rpcmem_buffer.h); this header stays allocation-agnostic and only moves caller bytes.
 */
#ifndef S23_RPC_H
#define S23_RPC_H

#include <stdint.h>
#include <string.h>

#include "s23_iface.h"     /* via -I<repo>/hexagon/skel (see CMakeLists.txt / tests) */
#include "s23_idl_api.h"   /* generated-API contract + s23_URI (both backends reference it) */

#if defined(S23_HAVE_FASTRPC)
/* Device build: the generated API from s23.idl (s23.h is produced by qaic into the build
 * dir; s23_idl_api.h mirrors its signatures when building outside the QAIC flow). */
#if defined(S23_USE_GENERATED_HEADER)
#include "s23.h"
#endif

typedef struct { remote_handle64 h; } s23_rpc_t;

static inline int s23_rpc_open(s23_rpc_t *r, const char *uri) {
  r->h = (remote_handle64)-1;
  return s23_open(uri ? uri : s23_URI "&_dom=cdsp", &r->h) == 0 ? 0 : -2;
}

static inline int s23_rpc_call(s23_rpc_t *r, uint8_t *buf, uint64_t len) {
  /* one in-out buffer: request in at the head, response out at the tail. The generated
   * stub owns the wire format. Contract: 0 = the call round-tripped and the response
   * tail is valid; the OP status is read from resp->status by the caller. */
  int rc = s23_invoke(r->h, buf, (int)len);
  return rc == 0 ? 0 : -3;
}

static inline void s23_rpc_close(s23_rpc_t *r) {
  if (r->h != (remote_handle64)-1) s23_close(r->h);
  r->h = (remote_handle64)-1;
}
#else
/* LOCAL_REFERENCE build: the DSP implementation runs in-process (s23_impl.c compiled
 * with -DS23_HOST_TEST). Byte-identical to the device path from the buffer contract's
 * point of view -- but NOT FastRPC and never device evidence. */
typedef struct { int dummy; } s23_rpc_t;

#ifdef __cplusplus
extern "C"
#endif
int s23_dispatch(uint8_t *buf, uint64_t len);   /* from hexagon/skel/s23_impl.c */

static inline int s23_rpc_open(s23_rpc_t *r, const char *uri) {
  (void)r; (void)uri;
  return 0;
}

static inline int s23_rpc_call(s23_rpc_t *r, uint8_t *buf, uint64_t len) {
  (void)r;
  /* contract: 0 = the call round-tripped and the response tail is valid; the OP status
   * is read from resp->status by the caller. Only "no response written" (too-small
   * buffer / untrusted request) is a transport error -- same as the IDL method return. */
  int st = s23_dispatch(buf, len);
  return (st == S23_ERR_TOO_SMALL || st == S23_ERR_MAGIC) ? -3 : 0;
}

static inline void s23_rpc_close(s23_rpc_t *r) { (void)r; }
#endif

#endif /* S23_RPC_H */
