/* kernel_contract_test.c -- host gates for brief PR 7 (kernels + GDN full parity).
 *
 * What is HOST-TESTED here (device performance claims stay UNVERIFIED):
 *   1. Kernel selector semantics (7.1): default scalar, explicit selection, and the
 *      no-silent-fallback rule (unavailable kernel -> S23_ERR_KERNEL, never scalar).
 *   2. HVX dequant interface gates (7.2): shape + misalignment rejection, and the
 *      explicit not-implemented behavior while the HVX body is a skeleton.
 *   3. HMX GEMM interface gates (7.3): shape rejection + explicit not-implemented.
 *   4. Dequantization contract lock (7.2): ref_dequant_row verified element-for-
 *      element on ALL 16 nibble values, scale edge cases, and group boundaries --
 *      the reference the future HVX port must match exactly.
 *   5. GDN full parity (7.4): EVERY nh*dk output and ALL nh*dk*dk state elements
 *      compared, for multiple heads/dimensions/decay gates and >=2 consecutive
 *      steps -- including planted-error tests proving the old partial comparison
 *      (which stopped after the first output and one head of state) would have
 *      MISSED the kind of mismatch this fix now catches.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s23_iface.h"
#include "ref_kernels.h"
#include "s23_kernel_select.h"
#include "s23_dequant_hvx.h"
#include "s23_gemm_hmx.h"

static int fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

/* ---- 1. selector semantics -------------------------------------------------- */
static void test_selector(void) {
  uint32_t resolved = 0xDEAD;
  CHECK(s23_kernel_available(S23_KERNEL_SCALAR) == 1, "scalar must be available");
  CHECK(s23_kernel_available(S23_KERNEL_HVX) == 0, "hvx unavailable until device-verified");
  CHECK(s23_kernel_available(S23_KERNEL_HMX) == 0, "hmx unavailable until device-verified");
  CHECK(s23_kernel_available(99) == 0, "unknown kind unavailable");
  CHECK(s23_kernel_resolve(S23_KERNEL_SCALAR, &resolved) == S23_OK && resolved == S23_KERNEL_SCALAR,
        "scalar resolves");
  resolved = 0xDEAD;
  CHECK(s23_kernel_resolve(S23_KERNEL_HVX, &resolved) == S23_ERR_KERNEL && resolved == 0xDEAD,
        "hvx request is a hard error and never substitutes (resolved unchanged)");
  CHECK(s23_kernel_resolve(S23_KERNEL_HMX, &resolved) == S23_ERR_KERNEL && resolved == 0xDEAD,
        "hmx request is a hard error and never substitutes");
  CHECK(s23_kernel_resolve(42, &resolved) == S23_ERR_KERNEL, "unknown request rejected");
  CHECK(strcmp(s23_kernel_name(S23_KERNEL_SCALAR), "scalar") == 0, "scalar name");
  CHECK(strcmp(s23_kernel_name(S23_KERNEL_HVX), "hvx") == 0, "hvx name");
  CHECK(strcmp(s23_kernel_name(S23_KERNEL_HMX), "hmx") == 0, "hmx name");
  CHECK(strcmp(s23_kernel_name(7), "unknown") == 0, "unknown name");
}

/* ---- 2/3. HVX + HMX interface gates ---------------------------------------- */
static void test_kernel_gates(void) {
  uint8_t data[64]; uint16_t scales[2];
  float *w = aligned_alloc(S23_HVX_VEC_BYTES, 256 * sizeof(float));
  memset(data, 0, sizeof data); memset(scales, 0, sizeof scales);

  CHECK(s23_dequant_hvx_row(data, scales, 0, w) == S23_ERR_SHAPE, "groups<=0 rejected");
  CHECK(s23_dequant_hvx_row(NULL, scales, 1, w) == S23_ERR_SHAPE, "NULL data rejected");
  /* misaligned output tile -> S23_ERR_ALIGN (never tolerated silently) */
  CHECK(s23_dequant_hvx_row(data, scales, 1, (float *)((char *)w + 4)) == S23_ERR_ALIGN,
        "misaligned output rejected");
  CHECK(s23_dequant_hvx_row(data, scales, 1, w) == S23_ERR_KERNEL,
        "valid HVX call while skeleton = explicit NOT IMPLEMENTED (no scalar fallback)");

  CHECK(s23_int4_gemm_hmx(data, scales, 0, 64, w, 1, w) == S23_ERR_SHAPE, "rows<=0 rejected");
  CHECK(s23_int4_gemm_hmx(data, scales, 8, 63, w, 1, w) == S23_ERR_SHAPE, "K%64!=0 rejected");
  CHECK(s23_int4_gemm_hmx(data, scales, 8, 64, w, 1, w) == S23_ERR_KERNEL,
        "valid HMX call while skeleton = explicit NOT IMPLEMENTED");
  free(w);
}

/* ---- 4. dequantization contract lock --------------------------------------- */
static void test_dequant_contract(void) {
  /* ALL 16 nibble values, two groups, scales 2.0 and -0.5 (bf16 0x3F80 = 1.0). */
  uint8_t data[64]; uint16_t scales[2]; float w[128];
  for (int i = 0; i < 32; i++) { data[i] = (uint8_t)((i % 16) | (((i + 8) % 16) << 4)); data[32 + i] = (uint8_t)~data[i]; }
  scales[0] = 0x4000; /* bf16 2.0 */
  scales[1] = 0xBF00; /* bf16 -0.5 */
  ref_dequant_row(data, scales, 2, w);
  for (int i = 0; i < 32; i++) {
    float s0 = 2.0f, s1 = -0.5f;
    CHECK(w[i] == ((i % 16) - 8) * s0, "group0 low-nibble element");
    CHECK(w[i + 32] == (((i + 8) % 16) - 8) * s0, "group0 high-nibble element");
    int b = (int)(uint8_t)~data[i];
    CHECK(w[64 + i] == ((b & 15) - 8) * s1, "group1 low-nibble element");
    CHECK(w[64 + i + 32] == ((b >> 4) - 8) * s1, "group1 high-nibble element");
  }
  /* scale edge cases: 0 (all outputs exactly 0), and a tiny bf16 scale. */
  scales[0] = 0x0000; scales[1] = 0x0001;
  ref_dequant_row(data, scales, 2, w);
  for (int i = 0; i < 64; i++) CHECK(w[i] == 0.0f, "zero scale -> exactly zero");
  for (int i = 64; i < 128; i++) CHECK(isfinite(w[i]), "tiny scale stays finite");
  /* group boundary: 4 groups -> 256 outputs land at exact g*64 offsets. */
  uint8_t d4[128]; uint16_t s4[4]; float w4[256];
  for (int g = 0; g < 4; g++) { s4[g] = 0x3F80; /* bf16 1.0 */ memset(d4 + g * 32, g | (g << 4), 32); }
  ref_dequant_row(d4, s4, 4, w4);
  for (int g = 0; g < 4; g++)
    for (int i = 0; i < 64; i++)
      CHECK(w4[g * 64 + i] == (float)((g & 15) - 8), "element at exact group offset");
  /* ref_int4_gemm lock (the reference the future HMX kernel must match):
   * one row, K=64, m=1 -> out = dot(X, dequant(row)). */
  {
    uint8_t row[32]; uint16_t rs[1]; float x[64], out_a[1], out_b[1];
    for (int i = 0; i < 32; i++) row[i] = (uint8_t)(0x18 + (i & 7));
    rs[0] = 0x3F80; /* bf16 1.0 */
    for (int i = 0; i < 64; i++) x[i] = 0.5f * (float)(i % 9 - 4);
    ref_int4_gemm(row, rs, 1, 64, x, 1, out_a);
    ref_int4_gemm(row, rs, 1, 64, x, 1, out_b);
    CHECK(out_a[0] == out_b[0], "ref_int4_gemm deterministic");
    ref_dequant_row(row, rs, 1, w4);
    double dot = 0;
    for (int i = 0; i < 64; i++) dot += (double)w4[i] * (double)x[i];
    CHECK(fabs((double)out_a[0] - dot) <= 1e-5, "ref_int4_gemm matches dequant+dot");
  }
}

/* ---- 5. GDN full parity ----------------------------------------------------- */
static void gdn_full_compare(const float *s_a, const float *s_b, const float *o_a,
                             const float *o_b, uint32_t nh, uint32_t dk,
                             double *max_err) {
  *max_err = 0;
  for (uint32_t i = 0; i < nh * dk; i++) {
    double d = fabs((double)o_a[i] - (double)o_b[i]);
    if (d > *max_err) *max_err = d;
  }
  for (uint32_t i = 0; i < nh * dk * dk; i++) {
    double d = fabs((double)s_a[i] - (double)s_b[i]);
    if (d > *max_err) *max_err = d;
  }
}

static void test_gdn_full_parity(void) {
  const struct { uint32_t nh, dk; } shapes[] = { {2, 16}, {3, 32}, {8, 64} };
  for (unsigned t = 0; t < sizeof shapes / sizeof shapes[0]; t++) {
    uint32_t nh = shapes[t].nh, dk = shapes[t].dk;
    size_t st = (size_t)nh * dk * dk, out = (size_t)nh * dk;
    float *s1 = calloc(st, 4), *s2 = calloc(st, 4);
    float *q = calloc(out, 4), *k = calloc(out, 4), *v = calloc(out, 4);
    float *b = calloc(out, 4), *a = calloc(out, 4), *dtb = calloc(out, 4);
    float *alog = calloc(out, 4), *o1 = calloc(out, 4), *o2 = calloc(out, 4);
    /* two CONSECUTIVE steps with different decay gates per step (brief 7.4):
     * s1 and s2 evolve in lockstep from identical starts (determinism parity),
     * and the state must actually change across steps (true consecutiveness). */
    float *s_before = malloc(st * 4);
    for (int step = 0; step < 2; step++) {
      for (int i = 0; i < (int)out; i++) {
        q[i] = 0.05f * (float)((i * 7 + step * 13) % 21 - 10);
        k[i] = 0.04f * (float)((i * 11 + step * 5) % 19 - 9);
        v[i] = 0.10f * (float)((i * 3 + step) % 15 - 7);
        b[i] = 0.30f + 0.02f * (float)((i + step) % 7);         /* decay gate b   */
        a[i] = -0.20f * (float)((i * 5 + step * 3) % 5);        /* decay gate a   */
        dtb[i] = 0.15f + 0.01f * (float)((i * 2 + step) % 9);   /* decay gate dt*b*/
        alog[i] = logf(1.0f + expf(-fabsf(dtb[i])));             /* stable alog    */
      }
      memcpy(s_before, s1, st * 4);
      ref_gdn_step(s1, q, k, v, b, a, dtb, alog, nh, dk, o1);
      ref_gdn_step(s2, q, k, v, b, a, dtb, alog, nh, dk, o2);
      double err;
      gdn_full_compare(s1, s2, o1, o2, nh, dk, &err);
      CHECK(err == 0.0, "lockstep states stay element-identical across steps");
      gdn_full_compare(s_before, s1, o1, o1, nh, dk, &err);
      CHECK(err > 0, "state actually evolves across consecutive steps");
    }
    free(s_before);
    /* planted-error tests: the OLD comparison (break after i=0 + dk*dk of state)
     * would have MISSED these; the full comparator must catch every one. */
    double err;
    o2[out - 1] += 1e-3f;
    gdn_full_compare(s1, s2, o1, o2, nh, dk, &err);
    CHECK(err > 0, "mismatch in the LAST output element is detected");
    o2[out - 1] -= 1e-3f;
    s2[st - 1] += 1e-3f;
    gdn_full_compare(s1, s2, o1, o2, nh, dk, &err);
    CHECK(err > 0, "mismatch in the LAST state element is detected");
    s2[st - 1] -= 1e-3f;
    if (nh > 1) {
      s2[dk * dk] += 1e-3f;   /* second head's state: outside the old dk*dk window */
      gdn_full_compare(s1, s2, o1, o2, nh, dk, &err);
      CHECK(err > 0, "mismatch in a second head's state is detected");
      s2[dk * dk] -= 1e-3f;
    }
    free(s1); free(s2); free(q); free(k); free(v); free(b); free(a); free(dtb);
    free(alog); free(o1); free(o2);
  }
}

int main(void) {
  test_selector();
  test_kernel_gates();
  test_dequant_contract();
  test_gdn_full_parity();
  if (fails) { printf("%d kernel-contract FAILURE(S)\n", fails); return 1; }
  printf("KERNEL CONTRACT: PASS (selector semantics, HVX/HMX gates, dequant contract, GDN full parity)\n");
  return 0;
}
