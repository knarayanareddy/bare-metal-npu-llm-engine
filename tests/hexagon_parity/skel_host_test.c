/* skel_host_test -- host verification of the DSP implementation + IDL method contract.
 *
 * Compiles hexagon/skel/s23_impl.c with -DS23_HOST_TEST (the DSP entry layer downgraded to
 * plain C) and proves the logic that MUST work before any device run:
 *   - fixture GEMM/GDN produce exactly the reference-kernel output (dispatch + offsets
 *     + real weights wired correctly -- never uninitialized memory);
 *   - every bounds/alignment/shape/magic/opcode error is rejected with the right code;
 *   - the response lands at the buffer tail and the request is not clobbered;
 *   - PING measures a NON-ZERO cycle count (counter wiring works; 0 would mean the Gate C
 *     measurement would silently report garbage);
 *   - the IDL method contract (s23_open/s23_close/s23_invoke as the generated skel calls
 *     them): small-integer handle; method returns 0 whenever a response header was
 *     written (expected op errors travel in resp->status -- FastRPC may discard rout
 *     data on nonzero method return); nonzero only when no response can be written.
 *
 * This is NOT a device run: cycles here are monotonic-ns stand-ins and DSP/HVX behavior is
 * unverified until hexagon/build_skel.sh + deploy_spike.sh run on real hardware. The
 * generated marshalling (s23_skel.c/s23_stub.c from qaic) is NOT exercised here either --
 * CI compiles those separately when QAIC is available (the qaic-generation job).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s23_idl_api.h"
#include "../../hexagon/kernels/s23_fixture.h"

int s23_dispatch(uint8_t *buf, uint64_t len);

static int failures = 0;
#define CHECK(cond, ...) do { \
  if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

static int test_ping_cycles(void) {
  uint64_t len = 128;
  uint8_t *buf = aligned_alloc(64, (size_t)len);
  memset(buf, 0, (size_t)len);
  s23_req_hdr_t *hdr = (s23_req_hdr_t *)buf;
  hdr->magic = S23_MAGIC; hdr->op = S23_OP_PING;
  int rc = s23_invoke(0, buf, (int)len);
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  CHECK(rc == 0, "ping method return %d (0 = response written)", rc);
  CHECK(resp->status == S23_OK, "ping op status %d", resp->status);
  CHECK(resp->magic == S23_MAGIC && resp->op == S23_OP_PING, "ping resp header");
  CHECK(resp->cycles > 0, "ping cycles must be non-zero (got %llu)",
        (unsigned long long)resp->cycles);
  free(buf);
  return 0;
}

static int test_gemm_fixture(void) {
  enum { rows = 12, K = 128, m = 3 };   /* K = 2 groups of 64 */
  uint64_t len = s23_fixture_gemm_bytes(rows, K, m);
  uint8_t *buf = aligned_alloc(64, (size_t)len);
  s23_fixture_gemm(buf, len, rows, K, m, 42);

  /* expected output: run the same reference kernel on a pristine copy */
  uint8_t *ref = aligned_alloc(64, (size_t)len);
  memcpy(ref, buf, (size_t)len);
  const s23_gemm_req_t *rq = (const s23_gemm_req_t *)buf;
  ref_int4_gemm(ref + rq->wdata_off, (const uint16_t *)(ref + rq->wscales_off),
                rows, K, (const float *)(ref + rq->x_off), m, (float *)(ref + rq->out_off));

  s23_req_hdr_t hdr_before;
  memcpy(&hdr_before, buf, sizeof hdr_before);
  int st = s23_dispatch(buf, len);
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  CHECK(st == S23_OK, "gemm status %d", st);
  CHECK(resp->status == S23_OK && resp->cycles > 0, "gemm resp status/cycles");
  CHECK(memcmp(&hdr_before, buf, sizeof hdr_before) == 0, "request header must not be clobbered");
  const float *out = (const float *)(buf + rq->out_off);
  const float *exp = (const float *)(ref + rq->out_off);
  double max_err = 0;
  for (int i = 0; i < rows * m; i++) {
    double d = fabs((double)out[i] - (double)exp[i]);
    if (d > max_err) max_err = d;
    CHECK(isfinite(out[i]), "output %d not finite", i);
  }
  CHECK(max_err == 0.0, "dispatch output must equal the reference kernel exactly (err %g)", max_err);
  /* sanity: fixture values are real (not the all-zero output of an uninitialized buffer) */
  double mag = 0; for (int i = 0; i < rows * m; i++) mag += fabs((double)out[i]);
  CHECK(mag > 1.0, "fixture output suspiciously small (%g) -- weights look uninitialized", mag);
  free(buf); free(ref);
  return 0;
}

static int test_gdn_fixture(void) {
  enum { nh = 2, dk = 8 };
  uint64_t len = s23_fixture_gdn_bytes(nh, dk);
  uint8_t *buf = aligned_alloc(64, (size_t)len);
  s23_fixture_gdn(buf, len, nh, dk, 7);
  uint8_t *ref = aligned_alloc(64, (size_t)len);
  memcpy(ref, buf, (size_t)len);
  const s23_gdn_req_t *rq = (const s23_gdn_req_t *)buf;
  ref_gdn_step((float *)(ref + rq->s_off), (const float *)(ref + rq->q_off),
               (const float *)(ref + rq->k_off), (const float *)(ref + rq->v_off),
               (const float *)(ref + rq->b_off), (const float *)(ref + rq->a_off),
               (const float *)(ref + rq->dtb_off), (const float *)(ref + rq->alog_off),
               nh, dk, (float *)(ref + rq->o_off));
  int st = s23_dispatch(buf, len);
  CHECK(st == S23_OK, "gdn status %d", st);
  CHECK(memcmp(buf + rq->s_off, ref + rq->s_off, (size_t)nh * dk * dk * 4) == 0, "state mismatch");
  CHECK(memcmp(buf + rq->o_off, ref + rq->o_off, (size_t)nh * dk * 4) == 0, "output mismatch");
  free(buf); free(ref);
  return 0;
}

static int expect_status(const char *what, uint8_t *buf, uint64_t len, int want) {
  int st = s23_dispatch(buf, len);
  CHECK(st == want, "%s: status %d, want %d", what, st, want);
  return 0;
}

static int test_bounds_rejections(void) {
  enum { rows = 4, K = 64, m = 1 };
  uint64_t len = s23_fixture_gemm_bytes(rows, K, m);
  uint8_t *buf = aligned_alloc(64, (size_t)len);
  s23_gemm_req_t *rq;
  uint64_t out_off;

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  expect_status("too small", buf, sizeof(s23_req_hdr_t) + sizeof(s23_resp_hdr_t) - 1, S23_ERR_TOO_SMALL);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  ((s23_req_hdr_t *)buf)->magic = 0xdead;
  expect_status("bad magic", buf, len, S23_ERR_MAGIC);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  ((s23_req_hdr_t *)buf)->op = 999;
  expect_status("unknown op", buf, len, S23_ERR_OP);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf; out_off = rq->out_off;
  rq->out_off = len - sizeof(s23_resp_hdr_t);       /* aligned, but overlaps the response tail */
  expect_status("out overlap tail", buf, len, S23_ERR_BOUNDS);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf;
  rq->out_off = out_off + 8;                        /* misaligned */
  expect_status("misaligned offset", buf, len, S23_ERR_ALIGN);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf;
  rq->K = 65; rq->groups = 1;                       /* K % 64 != 0 */
  expect_status("bad shape", buf, len, S23_ERR_SHAPE);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf;
  rq->rows = 1u << 30;                              /* computable size, cannot fit -> bounds */
  expect_status("huge rows", buf, len, S23_ERR_BOUNDS);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf;                       /* m*K*4 wraps u64 -> shape error */
  rq->rows = 1; rq->K = 0xFFFFFFC0u; rq->m = 1u << 31; rq->groups = rq->K / 64;
  expect_status("size overflow", buf, len, S23_ERR_SHAPE);

  s23_fixture_gemm(buf, len, rows, K, m, 1);
  rq = (s23_gemm_req_t *)buf;
  rq->x_off = (len + 63) & ~(uint64_t)63;           /* aligned, but completely out of range */
  expect_status("offset out of range", buf, len, S23_ERR_BOUNDS);

  free(buf);
  return 0;
}

static int test_idl_method_contract(void) {
  /* the exact contract the generated skel relies on (s23_impl.c s23_invoke):
   *   0  <=> a valid s23_resp_hdr_t was written (op status may still be an error);
   *   !0 <=> no response could be written (bad parameters / too-small buffer) */
  uint64_t len = 128;
  uint8_t *buf = aligned_alloc(64, (size_t)len);
  s23_resp_hdr_t *resp;

  /* parameter validation happens BEFORE any pointer arithmetic */
  CHECK(s23_invoke(0, NULL, (int)len) != 0, "NULL buf must be a parameter error");
  CHECK(s23_invoke(0, buf, 0) != 0, "len 0 must be a parameter error");
  CHECK(s23_invoke(0, buf, -5) != 0, "negative len must be a parameter error");
  CHECK(s23_invoke(0, buf, (int)(sizeof(s23_req_hdr_t) + sizeof(s23_resp_hdr_t) - 1)) != 0,
        "too-small buffer must be a parameter error (no response possible)");

  /* expected op errors: method returns 0, status travels in the response tail */
  memset(buf, 0, (size_t)len);
  ((s23_req_hdr_t *)buf)->magic = S23_MAGIC;
  ((s23_req_hdr_t *)buf)->op = 999;                       /* unknown op */
  CHECK(s23_invoke(0, buf, (int)len) == 0, "unknown op: method must return 0 (resp written)");
  resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  CHECK(resp->status == S23_ERR_OP, "unknown op status %d", resp->status);

  memset(buf, 0, (size_t)len);
  ((s23_req_hdr_t *)buf)->magic = 0xdead;                 /* untrusted request: no resp */
  CHECK(s23_invoke(0, buf, (int)len) != 0, "bad magic: method must NOT claim a response");

  /* open/close: small integer handle, never a heap pointer */
  remote_handle64 h = (remote_handle64)-1;
  CHECK(s23_open("unused", &h) == 0, "open must succeed");
  CHECK(h == 0, "handle must be the small integer 0 (got %llu)", (unsigned long long)h);
  CHECK(s23_close(h) == 0, "close must succeed");
  CHECK(s23_open("unused", NULL) != 0, "open with NULL out must be a parameter error");
  free(buf);
  return 0;
}

int main(void) {
  test_ping_cycles();
  test_gemm_fixture();
  test_gdn_fixture();
  test_bounds_rejections();
  test_idl_method_contract();
  if (failures) { printf("skel_host_test: %d FAILURES\n", failures); return 1; }
  printf("skel_host_test: all checks passed (host dispatch + IDL contract verified; "
         "generated marshalling and DSP/HVX behavior remain unverified here) \n");
  return 0;
}
