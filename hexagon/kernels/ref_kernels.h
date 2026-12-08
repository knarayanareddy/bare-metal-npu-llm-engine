/* ref_kernels.h -- the numerical reference the Hexagon kernels must match.
 *
 * These are plain C, platform-free implementations of the two Phase-5 spike kernels:
 *
 *   ref_int4_gemm  -- dequantize int4 expert weights (nibbles + bf16 group-64 scales,
 *                    the same on-flash layout as prototype/s23engine.c) and compute
 *                    out[m][rows] = X[m][K] * W^T.
 *   ref_gdn_step   -- one Gated DeltaNet decode step:
 *                        S = alpha * S;  S += beta * (v - S k) k^T;  o = S q / sqrt(dk)
 *                    with l2-normalized q/k and a softplus decay gate.
 *
 * The host parity test (tests/hexagon_parity) validates these against a float64 oracle;
 * the DSP-side implementations (hexagon/skel) must agree with these within tolerance on
 * identical inputs. Keep this header free of platform headers so both sides can include it.
 */
#ifndef S23_REF_KERNELS_H
#define S23_REF_KERNELS_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static float s23_bf16_to_f(uint16_t v) { uint32_t u = (uint32_t)v << 16; float f; memcpy(&f, &u, 4); return f; }

/* Dequantize one row of an int4 matrix.
 * Layout (matches prototype/s23engine.c): byte i of group g holds
 *   low nibble = elem g*64+i, high nibble = elem g*64+i+32; value = (nibble-8) * scale.
 * `data` points at the row's K/2 data bytes; `scales` at the row's `groups` bf16 scales. */
static void ref_dequant_row(const uint8_t *data, const uint16_t *scales, int groups, float *w) {
  for (int g = 0; g < groups; g++) {
    float s = s23_bf16_to_f(scales[g]);
    for (int i = 0; i < 32; i++) {
      uint8_t b = data[g * 32 + i];
      w[g * 64 + i] = ((int)(b & 15) - 8) * s;
      w[g * 64 + i + 32] = ((int)(b >> 4) - 8) * s;
    }
  }
}

/* out[m][rows] = X[m][K] * W^T with W stored row-major int4 (row bytes K/2, then scales). */
static void ref_int4_gemm(const uint8_t *wdata, const uint16_t *wscales,
                          int rows, int K, const float *x, int m, float *out) {
  int groups = K / 64;
  float *w = (float *)malloc((size_t)K * sizeof(float));
  for (int r = 0; r < rows; r++) {
    ref_dequant_row(wdata + (size_t)r * (K / 2), wscales + (size_t)r * groups, groups, w);
    for (int j = 0; j < m; j++) {
      const float *xj = x + (size_t)j * K;
      float a = 0.0f;
      for (int c = 0; c < K; c++) a += w[c] * xj[c];
      out[(size_t)j * rows + r] = a;
    }
  }
  free(w);
}

/* One Gated DeltaNet decode step for `nh` heads of dimension `dk` (state S: [nh][dk][dk]).
 * q,k,v are [nh*dk]; q/k are l2-normalized here; b,a are per-head scalars; o is [nh*dk].
 * Returns nothing; S is updated in place. */
static void ref_gdn_step(float *S, const float *q, const float *k, const float *v,
                         const float *b, const float *a, const float *dt_bias,
                         const float *alog, int nh, int dk, float *o) {
  for (int h = 0; h < nh; h++) {
    float qq = 0, kk = 0;
    for (int t = 0; t < dk; t++) { qq += q[h * dk + t] * q[h * dk + t]; kk += k[h * dk + t] * k[h * dk + t]; }
    float qi = 1.0f / sqrtf(qq + 1e-6f), ki = 1.0f / sqrtf(kk + 1e-6f);
    float beta = 1.0f / (1.0f + expf(-b[h]));
    float sp = logf(1.0f + expf(a[h] + dt_bias[h]));
    float alpha = expf(-expf(alog[h]) * sp);
    float *St = S + (size_t)h * dk * dk;
    for (int i = 0; i < dk; i++) {
      float *row = St + (size_t)i * dk;
      float sk = 0;
      for (int t = 0; t < dk; t++) { row[t] *= alpha; sk += row[t] * k[h * dk + t] * ki; }
      float d = (v[h * dk + i] - sk) * beta;
      float oo = 0;
      for (int t = 0; t < dk; t++) { row[t] += d * k[h * dk + t] * ki; oo += row[t] * q[h * dk + t] * qi; }
      o[h * dk + i] = oo / sqrtf((float)dk);
    }
  }
}

#endif /* S23_REF_KERNELS_H */
