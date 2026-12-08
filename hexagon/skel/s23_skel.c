/* s23_skel.c -- DSP-side skel for the minimum Hexagon FastRPC spike.
 *
 * Contains three layers:
 *   1. s23_dispatch(): the hardened op dispatcher (bounds/alignment/shape checks, real
 *      cycle measurement, method table). Compiled and TESTED ON THE HOST via
 *      tests/hexagon_parity/skel_host_test.c (-DS23_HOST_TEST).
 *   2. s23_invoke(): the single exported FastRPC entry point; forwards its rpcmem buffer
 *      to s23_dispatch. With -DS23_HAVE_QAIC (Hexagon SDK build) it carries the standard
 *      skel export macro so the IDL-generated glue can call it.
 *   3. The op bodies: scalar REFERENCE kernels from ../kernels/ref_kernels.h. They are
 *      correctness references, NOT HVX/HMX implementations -- no acceleration claim is
 *      made from them. HVX/HMX replacements slot behind the same function boundaries.
 *
 * Build (device):  hexagon/build_skel.sh  (Hexagon SDK 6.7 clang, v73, unsigned PD)
 * Build (host):    make -C tests/hexagon_parity skel_host_test
 *
 * Cycles are measured with HAP_perf_get_pcycles() on the device build. A build without a
 * cycle counter returns S23_ERR_NO_CYCLES explicitly -- a measurement is never faked as 0.
 */
#include "s23_iface.h"
#include "../kernels/ref_kernels.h"

#include <stdint.h>
#include <string.h>

/* ---- cycle counter -------------------------------------------------------- */
#if defined(S23_HAVE_QAIC)
#include <HAP_perf.h>
static uint64_t s23_cycles_now(void) { return (uint64_t)HAP_perf_get_pcycles(); }
static int s23_cycles_supported(void) { return 1; }
#elif defined(S23_HOST_TEST)
/* host stand-in: monotonic nanoseconds; used only to prove the wiring measures *something*
 * non-zero. Device numbers come from HAP_perf_get_pcycles and are the Gate C evidence. */
#include <time.h>
static uint64_t s23_cycles_now(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
static int s23_cycles_supported(void) { return 1; }
#else
static uint64_t s23_cycles_now(void) { return 0; }
static int s23_cycles_supported(void) { return 0; }
#endif

/* ---- op bodies (REFERENCE_ONLY kernels; HVX/HMX slots go here) ------------- */

static int s23_ping(const void *req, uint8_t *buf, uint64_t len) {
  (void)req; (void)buf; (void)len;
  return S23_OK;
}

static int s23_int4_gemm(const void *req_v, uint8_t *buf, uint64_t len) {
  /* TODO(HVX/HMX): dequant on HVX into VTCM tiles + HMX tile GEMM (Gate C target:
   * >= 30% of HMX peak on v73). Until then: the scalar REFERENCE kernel. */
  const s23_gemm_req_t *req = (const s23_gemm_req_t *)req_v;
  (void)len;
  ref_int4_gemm(buf + req->wdata_off, (const uint16_t *)(buf + req->wscales_off),
                (int)req->rows, (int)req->K, (const float *)(buf + req->x_off),
                (int)req->m, (float *)(buf + req->out_off));
  return S23_OK;
}

static int s23_gdn_step(const void *req_v, uint8_t *buf, uint64_t len) {
  /* TODO(HVX): chunked WY-form GDN on HMX for prefill; this is the scalar decode step. */
  const s23_gdn_req_t *req = (const s23_gdn_req_t *)req_v;
  (void)len;
  ref_gdn_step((float *)(buf + req->s_off),
               (const float *)(buf + req->q_off), (const float *)(buf + req->k_off),
               (const float *)(buf + req->v_off), (const float *)(buf + req->b_off),
               (const float *)(buf + req->a_off), (const float *)(buf + req->dtb_off),
               (const float *)(buf + req->alog_off), (int)req->nh, (int)req->dk,
               (float *)(buf + req->o_off));
  return S23_OK;
}

/* ---- bounds / alignment validation ---------------------------------------- */

static int range_ok(uint64_t len, uint64_t off, uint64_t size) {
  /* payload must clear the request header, stay before the response tail, and not overflow */
  uint64_t payload_end = len - sizeof(s23_resp_hdr_t);
  if (off < sizeof(s23_req_hdr_t) || off > payload_end) return 0;
  if (size > payload_end - off) return 0;
  return 1;
}

static int aligned_ok(uint64_t off) { return (off & (S23_ALIGN - 1)) == 0; }

/* overflow-safe a*b*c: returns 0 (and leaves *out untouched) on wraparound, so a crafted
 * shape can never shrink a size to squeeze past the bounds check. */
static int mul3_ok(uint64_t a, uint64_t b, uint64_t c, uint64_t *out) {
  if (b && a > UINT64_MAX / b) return 0;
  uint64_t p = a * b;
  if (c && p > UINT64_MAX / c) return 0;
  *out = p * c;
  return 1;
}

static int s23_check_gemm(const void *req_v, uint64_t len) {
  const s23_gemm_req_t *req = (const s23_gemm_req_t *)req_v;
  if (req->rows == 0 || req->K == 0 || req->m == 0) return S23_ERR_SHAPE;
  if (req->K % 64 != 0 || req->groups != req->K / 64) return S23_ERR_SHAPE;
  uint64_t wsize, ssize, xsize, osize;
  if (!mul3_ok(req->rows, req->K / 2, 1, &wsize) ||
      !mul3_ok(req->rows, req->groups, 2, &ssize) ||
      !mul3_ok(req->m, req->K, 4, &xsize) ||
      !mul3_ok(req->m, req->rows, 4, &osize)) return S23_ERR_SHAPE;
  if (!aligned_ok(req->wdata_off) || !aligned_ok(req->wscales_off) ||
      !aligned_ok(req->x_off) || !aligned_ok(req->out_off)) return S23_ERR_ALIGN;
  if (!range_ok(len, req->wdata_off, wsize) || !range_ok(len, req->wscales_off, ssize) ||
      !range_ok(len, req->x_off, xsize) || !range_ok(len, req->out_off, osize))
    return S23_ERR_BOUNDS;
  return S23_OK;
}

static int s23_check_gdn(const void *req_v, uint64_t len) {
  const s23_gdn_req_t *req = (const s23_gdn_req_t *)req_v;
  if (req->nh == 0 || req->dk == 0) return S23_ERR_SHAPE;
  uint64_t ssize, vec, head;
  if (!mul3_ok(req->nh, req->dk, req->dk * 4ull, &ssize) ||
      !mul3_ok(req->nh, req->dk, 4, &vec) ||
      !mul3_ok(req->nh, 1, 4, &head)) return S23_ERR_SHAPE;
  if (!aligned_ok(req->s_off) || !aligned_ok(req->q_off) || !aligned_ok(req->k_off) ||
      !aligned_ok(req->v_off) || !aligned_ok(req->b_off) || !aligned_ok(req->a_off) ||
      !aligned_ok(req->dtb_off) || !aligned_ok(req->alog_off) || !aligned_ok(req->o_off))
    return S23_ERR_ALIGN;
  if (!range_ok(len, req->s_off, ssize) || !range_ok(len, req->q_off, vec) ||
      !range_ok(len, req->k_off, vec) || !range_ok(len, req->v_off, vec) ||
      !range_ok(len, req->b_off, head) || !range_ok(len, req->a_off, head) ||
      !range_ok(len, req->dtb_off, head) || !range_ok(len, req->alog_off, head) ||
      !range_ok(len, req->o_off, vec))
    return S23_ERR_BOUNDS;
  return S23_OK;
}

/* ---- method table + dispatch ---------------------------------------------- */

typedef int (*s23_check_fn)(const void *req, uint64_t len);
typedef int (*s23_op_fn)(const void *req, uint8_t *buf, uint64_t len);

typedef struct {
  uint32_t op;
  const char *name;
  s23_check_fn check;   /* NULL for ops with no payloads */
  s23_op_fn run;
} s23_method_t;

static const s23_method_t s23_methods[] = {
  { S23_OP_PING,      "ping",      NULL,           s23_ping      },
  { S23_OP_INT4_GEMM, "int4_gemm", s23_check_gemm, s23_int4_gemm },
  { S23_OP_GDN_STEP,  "gdn_step",  s23_check_gdn,  s23_gdn_step  },
};

int s23_dispatch(uint8_t *buf, uint64_t len) {
  if (!buf || len < sizeof(s23_req_hdr_t) + sizeof(s23_resp_hdr_t)) return S23_ERR_TOO_SMALL;
  s23_req_hdr_t *hdr = (s23_req_hdr_t *)buf;
  if (hdr->magic != S23_MAGIC) return S23_ERR_MAGIC;

  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  memset(resp, 0, sizeof *resp);
  resp->magic = S23_MAGIC;
  resp->op = hdr->op;

  const s23_method_t *m = 0;
  for (unsigned i = 0; i < sizeof(s23_methods) / sizeof(s23_methods[0]); i++)
    if (s23_methods[i].op == hdr->op) m = &s23_methods[i];
  if (!m) { resp->status = S23_ERR_OP; return S23_ERR_OP; }

  if (m->check) {
    int st = m->check(buf, len);
    if (st != S23_OK) { resp->status = st; return st; }
  }

  uint64_t c0 = 0, c1 = 0;
  if (s23_cycles_supported()) { c0 = s23_cycles_now(); }
  int st = m->run(buf, buf, len);
  if (s23_cycles_supported()) { c1 = s23_cycles_now(); resp->cycles = c1 - c0; }
  else if (st == S23_OK) { st = S23_ERR_NO_CYCLES; }   /* never report 0 cycles as a result */

  resp->status = st;
  return st;
}

/* ---- FastRPC entry point -------------------------------------------------- */
#ifdef S23_HAVE_QAIC
/* The standard skel export: qaic-idl-generated glue (from s23.idl) forwards its
 * sequence<octet> buffer here. Kept to one exported method: the whole ABI fits in the
 * shared buffer, so the skel stays a thin shell around s23_dispatch. */
#include <AEEStdDef.h>
int __QAIC_SKEL(s23_invoke)(uint8_t *buf, int len, uint64_t *cycles_out);

int __QAIC_SKEL(s23_invoke)(uint8_t *buf, int len, uint64_t *cycles_out) {
  int st = s23_dispatch(buf, (uint64_t)(len < 0 ? 0 : len));
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  if (cycles_out && st != S23_ERR_TOO_SMALL) *cycles_out = resp->cycles;
  return st;
}
#else
/* host build: expose the same entry with a plain name */
int s23_invoke(uint8_t *buf, int len, uint64_t *cycles_out);

int s23_invoke(uint8_t *buf, int len, uint64_t *cycles_out) {
  int st = s23_dispatch(buf, (uint64_t)(len < 0 ? 0 : len));
  if (cycles_out && st != S23_ERR_TOO_SMALL) {
    s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
    *cycles_out = resp->cycles;
  }
  return st;
}
#endif
