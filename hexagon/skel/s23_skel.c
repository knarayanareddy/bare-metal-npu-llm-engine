/* s23_skel.c -- DSP-side skel for the minimum Hexagon slice (Phase 5).
 *
 * SCAFFOLD: compiles under Hexagon SDK 6.7 as part of the skel library (unsigned PD). The
 * FastRPC dispatch skeleton below follows the standard hand-rolled skel pattern used by
 * community HTP libraries (htp-ops-lib, ggml-hexagon): adapt the entry points to the
 * generated skel template (`remote_skel` / IDL) that the SDK build produces for your
 * interface, keeping the op bodies below unchanged. See ../README.md for the build recipe.
 *
 * Op bodies call the shared reference kernels (../kernels/ref_kernels.h) so the DSP result
 * is bit-comparable with tests/hexagon_parity on the host. HVX/HMX replacements go behind the
 * same function boundaries (TODO markers).
 */
#include "s23_iface.h"
#include "../kernels/ref_kernels.h"

/* ADAPT: SDK skel includes (AEEStdDef.h, AEEStdDef.h, remotedefs.h, ...). */
#include <stdint.h>
#include <string.h>

#ifndef S23_SKEL_STUB_ONLY
/* ADAPT: real skel uses rpcmem/mmap of the shared buffer; this scaffold receives pointers
 * directly from the dispatch layer. VTCM acquisition (HAP_compute_res_acquire) and UDMA
 * double-buffering of expert tiles are P4 work -- see the porting map in prototype/README.md. */

static int s23_ping(const s23_req_hdr_t *req, s23_resp_hdr_t *resp, uint64_t t0, uint64_t t1) {
  (void)req;
  resp->cycles = t1 - t0;
  return 0;
}

static int s23_int4_gemm(const s23_gemm_req_t *req, uint8_t *buf, s23_resp_hdr_t *resp) {
  /* TODO(HVX/HMX): dequant on HVX into VTCM tiles + HMX tile GEMM (Phase 5 spike goal:
   * >= 30% of HMX peak on v73 -- Gate C). Until then: the reference kernel. */
  ref_int4_gemm(buf + req->wdata_off, (const uint16_t *)(buf + req->wscales_off),
                (int)req->rows, (int)req->K, (const float *)(buf + req->x_off),
                (int)req->m, (float *)(buf + req->out_off));
  resp->cycles = 0;
  return 0;
}

static int s23_gdn_step(const s23_gdn_req_t *req, uint8_t *buf, s23_resp_hdr_t *resp) {
  /* TODO(HVX): chunked WY-form GDN on HMX for prefill; this is the decode step. */
  ref_gdn_step((float *)(buf + req->s_off),
               (const float *)(buf + req->q_off), (const float *)(buf + req->k_off),
               (const float *)(buf + req->v_off), (const float *)(buf + req->b_off),
               (const float *)(buf + req->a_off), (const float *)(buf + req->dtb_off),
               (const float *)(buf + req->alog_off), (int)req->nh, (int)req->dk,
               (float *)(buf + req->o_off));
  resp->cycles = 0;
  return 0;
}

/* Single entry point shared by every FastRPC method: dispatch on hdr->op.
 * The response is written at the TAIL of the buffer (len - sizeof(s23_resp_hdr_t)) so it
 * never clobbers the request or the op outputs.
 * ADAPT: wire this into the generated skel method table (one remote method forwarding its
 * rpcmem buffer here keeps the ABI small and the dispatch trivial). */
int s23_dispatch(uint8_t *buf, uint64_t len) {
  if (len < sizeof(s23_req_hdr_t) + sizeof(s23_resp_hdr_t)) return -1;
  s23_req_hdr_t *hdr = (s23_req_hdr_t *)buf;
  if (hdr->magic != S23_MAGIC) return -2;
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  memset(resp, 0, sizeof *resp);
  resp->magic = S23_MAGIC;
  resp->op = hdr->op;
  int st;
  switch (hdr->op) {
    case S23_OP_PING:      st = s23_ping(hdr, resp, 0, 0); break;
    case S23_OP_INT4_GEMM: st = s23_int4_gemm((const s23_gemm_req_t *)buf, buf, resp); break;
    case S23_OP_GDN_STEP:  st = s23_gdn_step((const s23_gdn_req_t *)buf, buf, resp); break;
    default: st = -3; break;
  }
  resp->status = st;
  return st;
}
#endif /* S23_SKEL_STUB_ONLY */
