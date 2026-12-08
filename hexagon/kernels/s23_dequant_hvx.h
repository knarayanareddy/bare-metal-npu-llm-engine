/* s23_dequant_hvx.h -- HVX int4 dequantization kernel interface (brief PR 7.2).
 *
 * Contract (to be implemented with SDK HVX intrinsics, v73 flags):
 *   dequantize one row of packed int4 + bf16 group-64 scales into an fp32 tile,
 *   matching ref_dequant_row() element-for-element:
 *     byte i of group g -> low nibble = elem g*64+i, high nibble = elem g*64+i+32,
 *     value = (nibble - 8) * bf16_to_f(scales[g]).
 *
 * Rules: no dynamic allocation in the hot loop; a misaligned output tile is
 * rejected with S23_ERR_ALIGN (never tolerated silently); while the kernel body is
 * a skeleton, calls fail with S23_ERR_KERNEL -- never a scalar fallback.
 *
 * Device microbench numbers are UNVERIFIED until a device run is recorded.
 */
#ifndef S23_DEQUANT_HVX_H
#define S23_DEQUANT_HVX_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Output tiles must be HVX-vector aligned (128 B on v73). */
#define S23_HVX_VEC_BYTES 128

/* Dequantize `groups` groups (64 elements each) of one weight row.
 * `data`  : groups*32 packed int4 bytes (2 nibbles/byte)
 * `scales`: groups bf16 group scales
 * `w`     : groups*64 floats, S23_HVX_VEC_BYTES-aligned
 * Returns S23_OK, S23_ERR_ALIGN (misaligned w), S23_ERR_SHAPE (groups <= 0),
 * or S23_ERR_KERNEL while the HVX body is a skeleton. */
int s23_dequant_hvx_row(const uint8_t *data, const uint16_t *scales,
                        int groups, float *w);

#ifdef __cplusplus
}
#endif
#endif /* S23_DEQUANT_HVX_H */
