/* s23_iface.h -- CPU <-> DSP wire interface for the minimum Hexagon slice (Phase 5).
 *
 * Fixed-layout request/response records exchanged through rpcmem buffers. The same header is
 * included by the CPU side (android/app/src/main/cpp) and the DSP skel (hexagon/skel), so the
 * ABI is defined once. Buffers are 64-byte aligned; scalars are little-endian.
 */
#ifndef S23_IFACE_H
#define S23_IFACE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ops */
enum {
  S23_OP_PING      = 1,  /* round-trip latency + session sanity                     */
  S23_OP_INT4_GEMM = 2,  /* expert GEMM: out[m][rows] = X[m][K] * W^T (int4 weights) */
  S23_OP_GDN_STEP  = 3,  /* one Gated DeltaNet decode step (state in/out)            */
};

enum { S23_MAGIC = 0x53323331u }; /* "S231" */

typedef struct {
  uint32_t magic;      /* S23_MAGIC */
  uint32_t op;         /* S23_OP_*  */
  uint32_t flags;      /* bit0: run parity self-check on DSP side                    */
  uint32_t reserved;
} s23_req_hdr_t;

typedef struct {
  uint32_t magic;
  uint32_t op;
  int32_t  status;     /* 0 ok, negative AEE error */
  uint32_t reserved;
  uint64_t cycles;     /* DSP cycle count of the op (for the Gate C microbenchmark)  */
} s23_resp_hdr_t;
/* ABI note: the response is written at the TAIL of the shared buffer
 * (offset len - sizeof(s23_resp_hdr_t)), never over the request. */

/* S23_OP_INT4_GEMM args (all offsets into the shared buffer) */
typedef struct {
  s23_req_hdr_t hdr;
  uint32_t rows, K, m;          /* W is [rows][K] int4; X is [m][K]; out is [m][rows] */
  uint32_t groups;              /* K / 64 (bf16 scales per row)                       */
  uint64_t wdata_off;           /* row-major K/2 bytes per row                        */
  uint64_t wscales_off;         /* groups bf16 per row                                */
  uint64_t x_off;               /* m*K fp32                                           */
  uint64_t out_off;             /* m*rows fp32                                        */
} s23_gemm_req_t;

/* S23_OP_GDN_STEP args */
typedef struct {
  s23_req_hdr_t hdr;
  uint32_t nh, dk;              /* heads x head dim; state S is nh*dk*dk fp32         */
  uint64_t s_off;               /* state in/out (updated in place)                    */
  uint64_t q_off, k_off, v_off; /* nh*dk fp32 each                                    */
  uint64_t b_off, a_off, dtb_off, alog_off; /* nh fp32 each                            */
  uint64_t o_off;               /* nh*dk fp32 out                                     */
} s23_gdn_req_t;

#ifdef __cplusplus
}
#endif
#endif /* S23_IFACE_H */
