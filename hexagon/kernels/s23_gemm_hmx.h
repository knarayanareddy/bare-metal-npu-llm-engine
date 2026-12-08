/* s23_gemm_hmx.h -- HMX tiled GEMM kernel interface (brief PR 7.3, skeleton).
 *
 * Contract (to be implemented on HMX with VTCM tiling, v73 tile shapes):
 *   out[m][rows] = X[m][K] * W^T with int4 weights + group-64 bf16 scales,
 *   M < tile rows padded, fp32 accumulation, numerics matching ref_int4_gemm().
 * Required evidence when implemented: VTCM usage reported; shapes M = 1/3/8/16
 * AND non-tile-multiples compared to the scalar reference; microbench with the
 * measurement method and raw output attached (no peak-% claims without both).
 *
 * Tile-shape constants are deliberately NOT invented here: they must be taken
 * from the Hexagon v73 SDK documentation with the source recorded in the
 * implementation commit. While the body is a skeleton, calls fail with
 * S23_ERR_KERNEL -- never a scalar fallback.
 */
#ifndef S23_GEMM_HMX_H
#define S23_GEMM_HMX_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tiled int4 GEMM on HMX. Arguments match ref_int4_gemm(). Returns S23_OK, or
 * S23_ERR_KERNEL while the HMX body is a skeleton; S23_ERR_SHAPE for bad shapes. */
int s23_int4_gemm_hmx(const uint8_t *wdata, const uint16_t *wscales,
                      int rows, int K, const float *x, int m, float *out);

#ifdef __cplusplus
}
#endif
#endif /* S23_GEMM_HMX_H */
