/* s23_fixture.h -- deterministic real-weight fixture for the FastRPC spike and parity runs.
 *
 * The spike must NEVER compute on uninitialized memory (that would prove nothing): this
 * header generates seeded int4 weights + bf16 scales + fp32 activations, and the expected
 * GEMM/GDN outputs, shared by the CPU side and the DSP skel so both see identical inputs.
 *
 * Also used by tests/hexagon_parity/skel_host_test.c to verify the skel dispatch on host.
 */
#ifndef S23_FIXTURE_H
#define S23_FIXTURE_H

#include <stdint.h>
#include <string.h>
#include "s23_iface.h"
#include "ref_kernels.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline uint32_t s23_fix_rand(uint32_t *state) {  /* xorshift32 */
  uint32_t x = *state;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  *state = x;
  return x;
}

/* Fill a GEMM fixture at the standard layout:
 *   [0]                    s23_gemm_req_t
 *   [wdata_off]            rows*K/2 bytes  int4 packed (values 1..15, never all-zero rows)
 *   [wscales_off]          rows*groups u16 bf16 scales in [0.5, 2.0)
 *   [x_off]                m*K fp32 in [-1, 1)
 *   [out_off]              m*rows fp32 (zeroed before the op; fills with the result)
 *   [tail]                 s23_resp_hdr_t
 * Returns the buffer length. `buf` must be at least s23_fixture_gemm_bytes().
 */
static inline uint64_t s23_fixture_gemm_bytes(uint32_t rows, uint32_t K, uint32_t m) {
  uint32_t groups = K / 64;
  uint64_t off = (sizeof(s23_gemm_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += (uint64_t)rows * K / 2;                                        /* wdata */
  off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += (uint64_t)rows * groups * 2;                                   /* wscales */
  off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += (uint64_t)m * K * 4;                                           /* x */
  off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += (uint64_t)m * rows * 4;                                        /* out */
  /* the response sits at the tail: reserve room beyond the payload */
  return ((off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1)) + sizeof(s23_resp_hdr_t);
}

static inline void s23_fixture_gemm(uint8_t *buf, uint64_t len, uint32_t rows, uint32_t K,
                                    uint32_t m, uint32_t seed) {
  uint32_t groups = K / 64;
  memset(buf, 0, (size_t)len);
  s23_gemm_req_t *req = (s23_gemm_req_t *)buf;
  req->hdr.magic = S23_MAGIC;
  req->hdr.op = S23_OP_INT4_GEMM;
  req->rows = rows; req->K = K; req->m = m; req->groups = groups;
  uint64_t off = (sizeof(s23_gemm_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  req->wdata_off = off;             off += (uint64_t)rows * K / 2;
  req->wscales_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off = req->wscales_off + (uint64_t)rows * groups * 2;
  req->x_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off = req->x_off + (uint64_t)m * K * 4;
  req->out_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);

  uint32_t st = seed ? seed : 1u;
  uint8_t *w = buf + req->wdata_off;
  for (uint64_t i = 0; i < (uint64_t)rows * K / 2; i++) {
    uint32_t r = s23_fix_rand(&st);
    uint8_t lo = (uint8_t)(1 + (r & 15));        /* 1..15: real weights, never 0 rows */
    uint8_t hi = (uint8_t)(1 + ((r >> 4) & 15));
    w[i] = (uint8_t)(lo | (hi << 4));
  }
  uint16_t *sc = (uint16_t *)(buf + req->wscales_off);
  for (uint64_t i = 0; i < (uint64_t)rows * groups; i++) {
    /* bf16 of a real value in [0.5, 2.0): mantissa pattern from the PRNG */
    uint32_t r = s23_fix_rand(&st);
    uint32_t bits = (126u << 23) | ((r & 0x7fffff));       /* 2^0 * (1 + frac) in [1,2) */
    if (r & 0x80000000u) bits = (125u << 23) | ((r >> 8) & 0x7fffff);  /* [0.5, 1) */
    sc[i] = (uint16_t)(bits >> 16);
  }
  float *x = (float *)(buf + req->x_off);
  for (uint64_t i = 0; i < (uint64_t)m * K; i++) {
    x[i] = ((float)(s23_fix_rand(&st) & 0xffff) / 32768.0f) - 1.0f;
  }
}

/* Fill a GDN fixture: state/q/k/v/b/a/dtb/alog/o at aligned offsets, seeded real values. */
static inline uint64_t s23_fixture_gdn_bytes(uint32_t nh, uint32_t dk) {
  uint64_t vec = (uint64_t)nh * dk * 4, head = (uint64_t)nh * 4;
  uint64_t off = (sizeof(s23_gdn_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += (uint64_t)nh * dk * dk * 4;                                        /* state */
  for (int i = 1; i <= 3; i++) { off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off += vec; }  /* q,k,v */
  for (int i = 4; i <= 7; i++) { off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off += head; } /* b,a,dtb,alog */
  off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  off += vec;                                                               /* o */
  /* the response sits at the tail: reserve room beyond the payload */
  return ((off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1)) + sizeof(s23_resp_hdr_t);
}

static inline void s23_fixture_gdn(uint8_t *buf, uint64_t len, uint32_t nh, uint32_t dk,
                                   uint32_t seed) {
  memset(buf, 0, (size_t)len);
  s23_gdn_req_t *req = (s23_gdn_req_t *)buf;
  req->hdr.magic = S23_MAGIC;
  req->hdr.op = S23_OP_GDN_STEP;
  req->nh = nh; req->dk = dk;
  uint64_t vec = (uint64_t)nh * dk * 4, head = (uint64_t)nh * 4;
  uint64_t off = (sizeof(s23_gdn_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  req->s_off = off; off += (uint64_t)nh * dk * dk * 4;
  req->q_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->q_off + vec;
  req->k_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->k_off + vec;
  req->v_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->v_off + vec;
  req->b_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->b_off + head;
  req->a_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->a_off + head;
  req->dtb_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->dtb_off + head;
  req->alog_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1); off = req->alog_off + head;
  req->o_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);

  uint32_t st = seed ? seed : 1u;
  float *s = (float *)(buf + req->s_off);
  for (uint64_t i = 0; i < (uint64_t)nh * dk * dk; i++) s[i] = ((float)(s23_fix_rand(&st) & 0xffff) / 32768.0f - 0.5f) * 0.1f;
  for (int i = 1; i <= 3; i++) {
    float *v = (float *)(buf + (i == 1 ? req->q_off : i == 2 ? req->k_off : req->v_off));
    for (uint64_t j = 0; j < (uint64_t)nh * dk; j++) v[j] = ((float)(s23_fix_rand(&st) & 0xffff) / 32768.0f - 0.5f);
  }
  for (int i = 0; i < 4; i++) {
    float *v = (float *)(buf + (i == 0 ? req->b_off : i == 1 ? req->a_off : i == 2 ? req->dtb_off : req->alog_off));
    for (uint64_t j = 0; j < nh; j++) {
      v[j] = (i < 2) ? ((float)(s23_fix_rand(&st) & 0xffff) / 32768.0f - 0.5f)
                     : ((float)(s23_fix_rand(&st) & 0xff) / 512.0f + 0.1f);
    }
  }
}

#ifdef __cplusplus
}
#endif
#endif /* S23_FIXTURE_H */
