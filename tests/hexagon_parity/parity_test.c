/* parity_test -- host-side numerical parity harness for the Phase 5 Hexagon spike.
 *
 * Validates the reference kernels (hexagon/kernels/ref_kernels.h) that the DSP kernels must
 * match, against float64 oracles, and bounds the int4 quantization error against unquantized
 * weights. On device, the same harness runs with the DSP kernel substituted for the
 * reference implementation (see hexagon/README.md).
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "../../hexagon/kernels/ref_kernels.h"

static uint64_t st = 42;
static uint64_t splitmix(uint64_t *s) {
  uint64_t z = (*s += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}
static float frand(void) { return (float)(splitmix(&st) >> 40) / 8388608.0f - 1.0f; }

static int failures = 0;
static void check(const char *name, double err, double tol) {
  printf("%-46s err=%.3e tol=%.3e  %s\n", name, err, tol, err <= tol ? "ok" : "FAIL");
  if (err > tol) failures++;
}

static uint16_t f_to_bf16(float f) { uint32_t u; memcpy(&u, &f, 4); return (uint16_t)(u >> 16); }

int main(void) {
  enum { ROWS = 24, K = 128, M = 3, NH = 2, DK = 16 };

  /* ---- int4 GEMM vs float64 oracle on the SAME dequantized weights (kernel correctness) ---- */
  uint8_t *data = malloc((size_t)ROWS * (K / 2));
  uint16_t *scales = malloc((size_t)ROWS * (K / 64) * 2);
  float *wf = malloc((size_t)ROWS * K * sizeof(float));      // dequantized reference
  for (int r = 0; r < ROWS; r++) {
    for (int g = 0; g < K / 64; g++) {
      float s = 0.02f + 0.01f * (float)frand();
      scales[r * (K / 64) + g] = f_to_bf16(s);
      float sf = s23_bf16_to_f(scales[r * (K / 64) + g]);
      for (int i = 0; i < 32; i++) {
        int a = (int)(splitmix(&st) & 15), b = (int)(splitmix(&st) & 15);
        data[r * (K / 2) + g * 32 + i] = (uint8_t)(a | (b << 4));
        wf[r * K + g * 64 + i] = (a - 8) * sf;
        wf[r * K + g * 64 + i + 32] = (b - 8) * sf;
      }
    }
  }
  float *x = malloc((size_t)M * K * sizeof(float));
  for (size_t i = 0; i < (size_t)M * K; i++) x[i] = frand();

  float *out = malloc((size_t)M * ROWS * sizeof(float));
  ref_int4_gemm(data, scales, ROWS, K, x, M, out);

  double e = 0;
  for (int j = 0; j < M; j++) for (int r = 0; r < ROWS; r++) {
    double acc = 0;
    for (int c = 0; c < K; c++) acc += (double)wf[r * K + c] * (double)x[j * K + c];
    double d = fabs(acc - out[(size_t)j * ROWS + r]);
    if (d > e) e = d;
  }
  check("ref_int4_gemm vs float64 oracle (kernel)", e, 1e-3);

  /* ---- quantization error: int4 GEMM vs the unquantized weights it approximates ---- */
  for (int r = 0; r < ROWS; r++) for (int c = 0; c < K; c++) wf[r * K + c] = frand() * 0.1f;
  // quantize those weights with the engine's scheme (scale = max|w|/7 per 64-group)
  for (int r = 0; r < ROWS; r++) {
    for (int g = 0; g < K / 64; g++) {
      float mx = 1e-8f;
      for (int i = 0; i < 64; i++) { float wv = fabsf(wf[r * K + g * 64 + i]); if (wv > mx) mx = wv; }
      scales[r * (K / 64) + g] = f_to_bf16(mx / 7.0f);
      float sf = s23_bf16_to_f(scales[r * (K / 64) + g]);
      for (int i = 0; i < 32; i++) {
        int lo = (int)lrintf(wf[r * K + g * 64 + i] / sf) + 8;      if (lo < 0) lo = 0; if (lo > 15) lo = 15;
        int hi = (int)lrintf(wf[r * K + g * 64 + i + 32] / sf) + 8; if (hi < 0) hi = 0; if (hi > 15) hi = 15;
        data[r * (K / 2) + g * 32 + i] = (uint8_t)(lo | (hi << 4));
      }
    }
  }
  ref_int4_gemm(data, scales, ROWS, K, x, M, out);
  double num = 0, den = 0;
  for (int j = 0; j < M; j++) for (int r = 0; r < ROWS; r++) {
    double acc = 0;
    for (int c = 0; c < K; c++) acc += (double)wf[r * K + c] * (double)x[j * K + c];
    double d = acc - out[(size_t)j * ROWS + r];
    num += d * d; den += acc * acc;
  }
  check("ref_int4_gemm quantization noise (rel L2)", sqrt(num / den), 0.12);

  /* ---- GDN step vs float64 oracle ---- */
  float *S = calloc((size_t)NH * DK * DK, sizeof(float));
  double *S64 = calloc((size_t)NH * DK * DK, sizeof(double));
  float q[NH * DK], k[NH * DK], v[NH * DK], b[NH], a[NH], dtb[NH], alog[NH], o[NH * DK];
  for (int i = 0; i < NH * DK; i++) { q[i] = frand(); k[i] = frand(); v[i] = frand(); }
  for (int h = 0; h < NH; h++) { b[h] = frand(); a[h] = frand(); dtb[h] = 0; alog[h] = logf(0.05f + 0.05f * h); }

  ref_gdn_step(S, q, k, v, b, a, dtb, alog, NH, DK, o);

  e = 0;
  for (int h = 0; h < NH; h++) {
    double qq = 0, kk = 0;
    for (int t = 0; t < DK; t++) { qq += (double)q[h * DK + t] * q[h * DK + t]; kk += (double)k[h * DK + t] * k[h * DK + t]; }
    double qi = 1.0 / sqrt(qq + 1e-6), ki = 1.0 / sqrt(kk + 1e-6);
    double beta = 1.0 / (1.0 + exp(-(double)b[h]));
    double sp = log(1.0 + exp((double)a[h] + dtb[h]));
    double alpha = exp(-exp((double)alog[h]) * sp);
    for (int i = 0; i < DK; i++) {
      double *row = S64 + ((size_t)h * DK + i) * DK;
      double sk = 0;
      for (int t = 0; t < DK; t++) { row[t] *= alpha; sk += row[t] * (double)k[h * DK + t] * ki; }
      double d = ((double)v[h * DK + i] - sk) * beta;
      double oo = 0;
      for (int t = 0; t < DK; t++) { row[t] += d * (double)k[h * DK + t] * ki; oo += row[t] * (double)q[h * DK + t] * qi; }
      oo /= sqrt((double)DK);
      double diff = fabs(oo - o[h * DK + i]);
      if (diff > e) e = diff;
    }
  }
  check("ref_gdn_step vs float64 oracle (one step)", e, 1e-4);

  /* second step exercises the decayed state */
  ref_gdn_step(S, q, k, v, b, a, dtb, alog, NH, DK, o);
  e = 0;
  for (int h = 0; h < NH; h++) {
    double qq = 0, kk = 0;
    for (int t = 0; t < DK; t++) { qq += (double)q[h * DK + t] * q[h * DK + t]; kk += (double)k[h * DK + t] * k[h * DK + t]; }
    double qi = 1.0 / sqrt(qq + 1e-6), ki = 1.0 / sqrt(kk + 1e-6);
    double beta = 1.0 / (1.0 + exp(-(double)b[h]));
    double sp = log(1.0 + exp((double)a[h] + dtb[h]));
    double alpha = exp(-exp((double)alog[h]) * sp);
    for (int i = 0; i < DK; i++) {
      double *row = S64 + ((size_t)h * DK + i) * DK;
      double sk = 0;
      for (int t = 0; t < DK; t++) { row[t] *= alpha; sk += row[t] * (double)k[h * DK + t] * ki; }
      double d = ((double)v[h * DK + i] - sk) * beta;
      double oo = 0;
      for (int t = 0; t < DK; t++) { row[t] += d * (double)k[h * DK + t] * ki; oo += row[t] * (double)q[h * DK + t] * qi; }
      oo /= sqrt((double)DK);
      double diff = fabs(oo - o[h * DK + i]);
      if (diff > e) e = diff;
    }
  }
  check("ref_gdn_step vs float64 oracle (step 2)", e, 1e-4);

  printf(failures ? "PARITY FAILURES: %d\n" : "all parity checks passed\n", failures);
  return failures ? 1 : 0;
}
