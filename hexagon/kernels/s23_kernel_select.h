/* s23_kernel_select.h -- explicit kernel backend selection (brief PR 7.1).
 *
 * The request header (s23_iface.h) carries S23_KERNEL_* in `kernel`; the response
 * header echoes what ACTUALLY ran. Rules (same honesty rules as every backend here):
 *
 *   - SCALAR is the correctness reference and is always available.
 *   - HVX / HMX report S23_ERR_KERNEL until their kernels exist AND carry device
 *     evidence (microbench + parity run recorded per DEVICE_READINESS.md).
 *   - A request NEVER silently falls back to another backend: an unavailable kernel
 *     is a hard error, so a benchmark row can never mislabel CPU work as HVX/HMX.
 *
 * Host-testable skeleton: the resolution logic and its no-fallback semantics are
 * fully exercised by tests/hexagon_parity/kernel_contract_test.c. The HVX/HMX
 * kernel bodies themselves are UNVERIFIED (no device evidence yet).
 */
#ifndef S23_KERNEL_SELECT_H
#define S23_KERNEL_SELECT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 1 if the kernel exists AND is device-verified, 0 otherwise. */
int s23_kernel_available(uint32_t kind);

/* "scalar" / "hvx" / "hmx" / "unknown" -- for JSON/config recording. */
const char *s23_kernel_name(uint32_t kind);

/* Resolve a requested backend. On S23_OK, *resolved is what will run (== requested;
 * no substitution exists in this codebase). On failure *resolved is unchanged and
 * the caller must fail the request with S23_ERR_KERNEL. */
int s23_kernel_resolve(uint32_t requested, uint32_t *resolved);

#ifdef __cplusplus
}
#endif
#endif /* S23_KERNEL_SELECT_H */
