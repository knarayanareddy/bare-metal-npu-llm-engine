/* s23_gemm_hmx.c -- HMX tiled GEMM: INTERFACE + validation skeleton.
 * Gates below are real and host-tested; the HMX body is NOT IMPLEMENTED and
 * returns S23_ERR_KERNEL (explicit, never a silent scalar fallback).
 */
#include "s23_gemm_hmx.h"
#include "../skel/s23_iface.h"

int s23_int4_gemm_hmx(const uint8_t *wdata, const uint16_t *wscales,
                      int rows, int K, const float *x, int m, float *out) {
  if (rows <= 0 || K <= 0 || m <= 0 || (K % 64) != 0) return S23_ERR_SHAPE;
  if (!wdata || !wscales || !x || !out) return S23_ERR_SHAPE;
  /* HMX tiled body: NOT IMPLEMENTED (skeleton). */
  return S23_ERR_KERNEL;
}
