/* s23_ops.h -- the PING/GEMM/GDN probe operations, shared by the CLI spike (s23_spike.cpp)
 * and the JNI bridge (s23_jni.cpp) so the app's parity buttons run EXACTLY the same code
 * the CLI runs. Verbatim extraction from s23_spike.cpp (Phase 5); behavior is identical
 * (the regression suite and s23_jni_syntax_test pin it).
 *
 * Conventions kept from the CLI:
 *   - the DSP-bound buffer is always SDK rpcmem via s23_rpcmem_buf_t; the fp64-path
 *     reference copy stays ordinary host memory;
 *   - offsets and the response tail use the LOGICAL length;
 *   - a zeroed cycle count is never trusted;
 *   - the same-reference tolerance is exactly 0 on this scaffold (both sides run the
 *     scalar reference kernel); a future HVX/HMX kernel is allowed the quant-noise
 *     ceiling computed by tests/hexagon_parity (calls fail above 1e-5).
 */
#ifndef S23_OPS_H
#define S23_OPS_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "s23_rpc.h"
#include "rpcmem_buffer.h"
#include "../../../../../hexagon/kernels/s23_fixture.h"

static inline const char *s23_ops_backend_name(void) {
#if defined(S23_HAVE_FASTRPC)
  return "fastrpc-generated-idl";
#else
  return "local-reference";
#endif
}

static inline double now_ms(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static inline int ping_bench(s23_rpc_t *rpc, int iters, double *rtt_ms, uint64_t *cycles) {
  uint64_t len = 4096;
  s23_rpcmem_buf_t rmem;                       /* DSP-bound buffer: SDK rpcmem only */
  if (s23_rpcmem_buf_init(&rmem, (size_t)len) != 0) return -1;
  uint8_t *buf = (uint8_t *)rmem.ptr;          /* offsets + response tail use len
                                                * (LOGICAL), never the padded capacity */
  double t0 = now_ms();
  for (int i = 0; i < iters; i++) {
    memset(buf, 0, (size_t)len);
    s23_req_hdr_t *hdr = (s23_req_hdr_t *)buf;
    hdr->magic = S23_MAGIC; hdr->op = S23_OP_PING;
    if (s23_rpc_call(rpc, buf, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -2; }
    s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
    if (resp->status != S23_OK) { s23_rpcmem_buf_destroy(&rmem); return -3; }
    if (resp->cycles == 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }   /* never trust a zeroed cycle count */
    *cycles = resp->cycles;
  }
  *rtt_ms = (now_ms() - t0) / iters;
  s23_rpcmem_buf_destroy(&rmem);
  return 0;
}

/* GEMM on the seeded fixture; returns 0 and fills err/cycles when within tolerance. */
static inline int gemm_check(s23_rpc_t *rpc, uint32_t rows, uint32_t K, uint32_t m,
                             double *err_out, uint64_t *cycles_out) {
  uint64_t len = s23_fixture_gemm_bytes(rows, K, m);
  s23_rpcmem_buf_t rmem;                       /* DSP-bound buffer: SDK rpcmem only */
  if (s23_rpcmem_buf_init(&rmem, (size_t)len) != 0) return -1;
  uint8_t *buf = (uint8_t *)rmem.ptr;          /* offsets + response tail use len
                                                * (LOGICAL), never the padded capacity */
  uint8_t *ref = (uint8_t *)aligned_alloc(64, (size_t)len);   /* reference copy: host
                                                * memory, never sent to the DSP */
  if (!ref) { s23_rpcmem_buf_destroy(&rmem); return -1; }
  s23_fixture_gemm(buf, len, rows, K, m, 42);
  memcpy(ref, buf, (size_t)len);

  /* host fp64-path reference: the SAME scalar kernel the DSP scaffold runs (reference
   * parity) plus the quantization-noise ceiling computed by tests/hexagon_parity. */
  const s23_gemm_req_t *rq = (const s23_gemm_req_t *)buf;
  ref_int4_gemm(ref + rq->wdata_off, (const uint16_t *)(ref + rq->wscales_off),
                rows, K, (const float *)(ref + rq->x_off), m, (float *)(ref + rq->out_off));

  if (s23_rpc_call(rpc, buf, len) != 0) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -2; }
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  if (resp->status != S23_OK) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -3; }
  if (resp->cycles == 0) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -4; }

  const float *out = (const float *)(buf + rq->out_off);
  const float *exp = (const float *)(ref + rq->out_off);
  double max_err = 0;
  for (uint32_t i = 0; i < rows * m; i++) {
    double d = fabs((double)out[i] - (double)exp[i]);
    if (d > max_err) max_err = d;
    if (!isfinite(out[i])) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -5; }
  }
  *err_out = max_err;
  *cycles_out = resp->cycles;
  s23_rpcmem_buf_destroy(&rmem); free(ref);
  return 0;
}

static inline int gdn_check(s23_rpc_t *rpc, uint32_t nh, uint32_t dk, double *err_out, uint64_t *cycles_out) {
  uint64_t len = s23_fixture_gdn_bytes(nh, dk);
  s23_rpcmem_buf_t rmem;                       /* DSP-bound buffer: SDK rpcmem only */
  if (s23_rpcmem_buf_init(&rmem, (size_t)len) != 0) return -1;
  uint8_t *buf = (uint8_t *)rmem.ptr;          /* offsets + response tail use len
                                                * (LOGICAL), never the padded capacity */
  uint8_t *ref = (uint8_t *)aligned_alloc(64, (size_t)len);   /* reference copy: host
                                                * memory, never sent to the DSP */
  if (!ref) { s23_rpcmem_buf_destroy(&rmem); return -1; }
  s23_fixture_gdn(buf, len, nh, dk, 7);
  memcpy(ref, buf, (size_t)len);
  const s23_gdn_req_t *rq = (const s23_gdn_req_t *)buf;
  ref_gdn_step((float *)(ref + rq->s_off), (const float *)(ref + rq->q_off),
               (const float *)(ref + rq->k_off), (const float *)(ref + rq->v_off),
               (const float *)(ref + rq->b_off), (const float *)(ref + rq->a_off),
               (const float *)(ref + rq->dtb_off), (const float *)(ref + rq->alog_off),
               nh, dk, (float *)(ref + rq->o_off));
  if (s23_rpc_call(rpc, buf, len) != 0) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -2; }
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  if (resp->status != S23_OK) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -3; }
  if (resp->cycles == 0) { s23_rpcmem_buf_destroy(&rmem); free(ref); return -4; }
  /* Full parity (brief PR 7.4): compare EVERY one of the nh*dk outputs and ALL
   * nh*dk*dk state elements -- no early exit, no partial checks. (This loop used
   * to `break` after the first output and only scanned one head of state.) */
  double max_err = 0;
  const float *o = (const float *)(buf + rq->o_off), *e = (const float *)(ref + rq->o_off);
  for (uint32_t i = 0; i < nh * dk; i++) {
    double d = fabs((double)o[i] - (double)e[i]);
    if (d > max_err) max_err = d;
  }
  const float *so = (const float *)(buf + rq->s_off), *se = (const float *)(ref + rq->s_off);
  for (uint32_t i = 0; i < nh * dk * dk; i++) {
    double d = fabs((double)so[i] - (double)se[i]);
    if (d > max_err) max_err = d;
  }
  *err_out = max_err;
  *cycles_out = resp->cycles;
  s23_rpcmem_buf_destroy(&rmem); free(ref);
  return 0;
}

#endif /* S23_OPS_H */
