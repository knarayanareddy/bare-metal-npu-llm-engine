/* s23_iface.h -- CPU <-> DSP wire interface for the minimum Hexagon FastRPC spike.
 *
 * Fixed-layout request/response records exchanged through rpcmem buffers. The same header is
 * included by the CPU side (android/app/src/main/cpp) and the DSP skel (hexagon/skel), so the
 * ABI is defined once. Buffers are 64-byte aligned; scalars are little-endian.
 *
 * Status codes are explicit; measurements never silently degrade:
 *   0    ok
 *   -1   buffer too small for header + response
 *   -2   bad magic
 *   -3   unknown op
 *   -4   offset/size out of bounds
 *   -5   misaligned offset (all payload offsets must be 64-byte aligned)
 *   -6   inconsistent shape (rows/K/m/groups vs buffer size)
 *   -10  cycle counter unsupported on this build (a measurement is never faked)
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

enum {
  S23_OK            = 0,
  S23_ERR_TOO_SMALL = -1,
  S23_ERR_MAGIC     = -2,
  S23_ERR_OP        = -3,
  S23_ERR_BOUNDS    = -4,
  S23_ERR_ALIGN     = -5,
  S23_ERR_SHAPE     = -6,
  S23_ERR_NO_CYCLES = -10,
  S23_ERR_KERNEL    = -11,  /* requested kernel backend is not available (never
                             * silently substituted; see s23_kernel_select.h)     */
};

/* kernel backend selection (brief PR 7.1): explicit and recorded in BOTH headers.
 * Default is SCALAR -- the correctness reference, always available. HVX/HMX report
 * S23_ERR_KERNEL until their kernels carry device evidence (s23_kernel_select.h). */
enum {
  S23_KERNEL_SCALAR = 0,
  S23_KERNEL_HVX    = 1,
  S23_KERNEL_HMX    = 2,
};

enum { S23_MAGIC = 0x53323331u };     /* "S231" */
enum { S23_ALIGN = 64 };              /* payload offsets must be multiples of this */

/* bounds check for a payload region [off, off+size) inside a buffer of `len` bytes */
#define S23_OFF_OK(len, off, size) \
  ((size) <= (len) && (off) >= sizeof(s23_req_hdr_t) && \
   (off) <= (len) - (size) && (off) + (size) <= (len))

typedef struct {
  uint32_t magic;      /* S23_MAGIC */
  uint32_t op;         /* S23_OP_*  */
  uint32_t flags;      /* bit0: run parity self-check on DSP side                    */
  uint32_t kernel;     /* S23_KERNEL_*: requested backend (default SCALAR); recorded
                        * back in s23_resp_hdr_t.kernel as what ACTUALLY ran          */
} s23_req_hdr_t;

typedef struct {
  uint32_t magic;
  uint32_t op;
  int32_t  status;     /* S23_OK or S23_ERR_*                                      */
  uint32_t kernel;     /* S23_KERNEL_* that ACTUALLY ran (echo of request resolution)*/
  uint64_t cycles;     /* DSP cycle count of the op (never faked; -10 if unsupported)*/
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
