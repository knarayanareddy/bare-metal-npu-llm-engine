/* s23_idl_api.h -- hand-transcribed contract of the QAIC-generated s23.h.
 *
 * !!!!! NOT a generated file. !!!!!!  Generated outputs (s23.h/s23_stub.c/s23_skel.c) are
 * NEVER checked into git; they are produced from s23.idl by the qaic compiler (see
 * s23.idl, ../build_skel.sh, android/CMakeLists.txt). This header exists so the DSP
 * implementation (s23_impl.c) and its host tests can compile WITHOUT qaic installed, with
 * exactly the signatures the generated s23.h declares (verified against the public QAIC
 * generator: qualcomm/QAIC ToHeader.hs + testcases/calculator).
 *
 * Any real device build compiles s23_impl.c against the GENERATED s23.h instead
 * (-DS23_USE_GENERATED_HEADER, added by build_skel.sh); the C compiler then enforces that
 * the implementation signatures match the generated ones exactly. If they ever diverge,
 * that build fails -- this shim cannot mask a mismatch on the device path.
 */
#ifndef S23_IDL_API_H
#define S23_IDL_API_H

#include <stdint.h>

#if defined(S23_HAVE_FASTRPC)
/* device build: the SDK's remote.h provides remote_handle64 and the session APIs */
#include <remote.h>
#else
/* host-test stand-in for the SDK handle type (64-bit scalar, never a heap pointer) */
typedef uint64_t remote_handle64;
#endif
typedef remote_handle64 remote_handle64_t;   /* SDK-style alias used in docs/brief */

#ifdef __cplusplus
extern "C" {
#endif

/* exact generated signatures (interface s23 : remote_handle64; method
 * `long invoke(inrout sequence<octet> buf)`):
 *   - s23_open: inherited from remote_handle64; URI = s23_URI "&_dom=cdsp"
 *   - s23_invoke: sequence<octet> marshals as (unsigned char *buf, int bufLen)
 * The IDL method returns 0 whenever a valid s23_resp_hdr_t was written at the buffer
 * tail (even for expected op errors -- FastRPC may discard rout data on nonzero method
 * return); the op status travels in resp->status. A nonzero method return means NO
 * valid response could be written (bad parameters / too-small buffer). */
int s23_open(const char *uri, remote_handle64 *h);
int s23_close(remote_handle64 h);
int s23_invoke(remote_handle64 h, unsigned char *buf, int bufLen);

/* generated URI macro (qualcomm/QAIC Cfg.hs: skelName = "lib" ++ mod ++ "_skel.so"):
 * "file:///libs23_skel.so?s23_skel_handle_invoke&_modver=1.0" -- use as
 * s23_open(s23_URI "&_dom=cdsp", &h). NEVER append ":/s23_invoke". */
#ifndef s23_URI
#define s23_URI "file:///libs23_skel.so?s23_skel_handle_invoke&_modver=1.0"
#endif

#ifdef __cplusplus
}
#endif
#endif /* S23_IDL_API_H */
