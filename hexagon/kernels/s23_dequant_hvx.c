/* s23_dequant_hvx.c -- HVX int4 dequantization: INTERFACE + validation skeleton.
 *
 * The validation gates below (shape + alignment rejection) are real and host-
 * tested. The kernel body itself is NOT IMPLEMENTED: when the gates pass, the
 * call returns S23_ERR_KERNEL. Per the project's honesty rules this is the only
 * legal behavior -- a request for HVX work must never be served by scalar code.
 *
 * Port plan (SDK HVX intrinsics, -mcpu=v73 -mv73 -mhvx=v73 -mhmx):
 *   1. vectorize the nibble unpack (vand/vlsr on .ub vectors),
 *   2. apply (nibble - 8) * bf16 scale per group of 64,
 *   3. store fp32 tiles at S23_HVX_VEC_BYTES alignment, no malloc in the loop;
 * then flip s23_kernel_select.c's `implemented`/`verified` ONLY after a device
 * parity run (every element vs ref_dequant_row) + microbench are recorded.
 */
#include "s23_dequant_hvx.h"
#include "../skel/s23_iface.h"

#include <stdint.h>

int s23_dequant_hvx_row(const uint8_t *data, const uint16_t *scales,
                        int groups, float *w) {
  if (groups <= 0 || !data || !scales || !w) return S23_ERR_SHAPE;
  if (((uintptr_t)w % S23_HVX_VEC_BYTES) != 0) return S23_ERR_ALIGN;
  /* HVX intrinsic body: NOT IMPLEMENTED (skeleton). */
  return S23_ERR_KERNEL;
}
