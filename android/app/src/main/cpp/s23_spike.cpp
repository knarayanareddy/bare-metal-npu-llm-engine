/* s23_spike.cpp -- CLI FastRPC spike for the minimum Hexagon slice (preferred over an APK).
 *
 * Answers the Gate C questions end-to-end:
 *   --ping N    round-trip latency + DSP cycles for N pings (cycles must be non-zero)
 *   --gemm R K M int4 expert GEMM on a REAL seeded weight fixture, compared against the
 *             fp64-oracle quant tolerance; prints DSP cycles
 *   --gdn H D   one GDN decode step on a seeded fixture, compared against fp64 oracle
 *   --parity    the full battery -> JSON (this is the DEVICE PARITY HARNESS; deploy_spike.sh
 *               --parity runs it on the phone and returns the JSON for measurements/)
 *
 * Backends (see s23_rpc.h):
 *   default      LOCAL_REFERENCE: in-process dispatch on host (s23_impl.c) -- CI-verifiable
 *                ONLY. Never FastRPC, never device evidence.
 *   --fastrpc    the real device path: QAIC-generated stub (s23_stub.c) -> libs23_skel.so,
 *                opened with the generated URI (s23_URI "&_dom=cdsp"; never a hand-made
 *                "file://...:/s23_invoke"). Requests unsigned-PD offload first via
 *                remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE) and RECORDS the
 *                return code; an unavailable unsigned PD is a policy failure that STOPS
 *                the run with an actionable message (no root/remount workaround).
 *
 * The spike NEVER reports a fabricated measurement: a zero-cycle response aborts the
 * affected check with S23_ERR_NO_CYCLES semantics. Device status is UNVERIFIED until a
 * real S23 run produces raw evidence (DEVICE_READINESS.md).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "s23_rpc.h"
#include "rpcmem_buffer.h"
#include "s23_ops.h"   /* shared PING/GEMM/GDN ops (also used by s23_jni.cpp) */

static int failures = 0;
long unsigned_pd_rc = -9999;          /* recorded rc of the unsigned-PD request (-9999 = not requested) */
static const char *backend_name = "local-reference";

#if defined(S23_HAVE_FASTRPC)
/* Unsigned PD request: run the unmodified skel from adb shell without signing.
 * Follows the SDK "request signature-free offload" sample: remote_session_control with
 * DSPRPC_CONTROL_UNSIGNED_MODULE for CDSP_DOMAIN_ID, BEFORE s23_open. Verified against
 * public fastrpc sources (qualcomm/fastrpc inc/remote.h). */
static int request_unsigned_pd(void) {
  struct remote_rpc_control_unsigned_module p;
  memset(&p, 0, sizeof p);
  p.domain = CDSP_DOMAIN_ID;
  p.enable = 1;
  unsigned_pd_rc = (long)remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE, &p, sizeof p);
  return (int)unsigned_pd_rc;
}
#endif

static void usage(void) {
  fprintf(stderr,
    "usage: s23_spike [--fastrpc | --local] <command> [args]\n"
    "  --fastrpc             real FastRPC via the generated stub (s23_URI \"&_dom=cdsp\");\n"
    "                        requests unsigned-PD offload first and records its return code\n"
    "  --local               LOCAL_REFERENCE in-process dispatch (host tests only)\n"
    "  --ping [iters]        round-trip latency + DSP cycles (default 100)\n"
    "  --gemm rows K m       int4 GEMM on a seeded fixture vs reference\n"
    "  --gdn nh dk           GDN step on a seeded fixture vs reference\n"
    "  --parity              full battery, JSON to stdout (device parity harness)\n");
}

int main(int argc, char **argv) {
  s23_rpc_t rpc;
  int use_fastrpc = 0, argi = 1;
  if (argi < argc && !strcmp(argv[argi], "--fastrpc")) { use_fastrpc = 1; argi++; }
  else if (argi < argc && !strcmp(argv[argi], "--local")) { argi++; }
#if defined(S23_HAVE_FASTRPC)
  if (use_fastrpc) backend_name = "fastrpc-generated-stub";
  /* unsigned PD first: record the return code; an unavailable unsigned PD stops the run */
  if (use_fastrpc && request_unsigned_pd() != 0) {
    printf("{\"unsigned_pd_rc\":%ld,\"requested_domain\":\"cdsp\",\"enabled\":false}\n", unsigned_pd_rc);
    fprintf(stderr,
      "error: unsigned-PD offload request failed (remote_session_control "
      "DSPRPC_CONTROL_UNSIGNED_MODULE returned %ld).\n"
      "This is a device policy/firmware limitation on this unit or build -- do NOT root "
      "or remount to hide it.\n"
      "Record this return code as the FastRPC bring-up result and see DEVICE_READINESS.md "
      "(unsigned PD section): the options are a signed skel via the SDK signing flow, a\n"
      "test device/Engineering build that permits unsigned PD, or a supported backend.\n",
      unsigned_pd_rc);
    return 5;
  }
  if (use_fastrpc) printf("{\"unsigned_pd_rc\":%ld,\"requested_domain\":\"cdsp\",\"enabled\":true}\n", unsigned_pd_rc);
#else
  if (use_fastrpc) {
    fprintf(stderr, "error: this binary was built without S23_HAVE_FASTRPC "
                    "(LOCAL_REFERENCE host build only)\n");
    return 2;
  }
#endif
  /* the URI is GENERATED (s23_URI from s23.idl); never a hand-written
   * "file://<so>:/<symbol>" string (enforced by android/tests/no_manual_abi_test.sh) */
  if (s23_rpc_open(&rpc, s23_URI "&_dom=cdsp") != 0) {
    fprintf(stderr, "error: cannot open FastRPC session to %s (is libs23_skel.so installed? "
                    "see deploy_spike.sh)\n", s23_URI "&_dom=cdsp");
    return 2;
  }
  if (argi >= argc) { usage(); return 1; }
  const char *cmd = argv[argi++];

  if (!strcmp(cmd, "--ping")) {
    int iters = argi < argc ? atoi(argv[argi]) : 100;
    double rtt; uint64_t cycles = 0;
    int rc = ping_bench(&rpc, iters, &rtt, &cycles);
    if (rc != 0) { fprintf(stderr, "error: ping failed (rc %d)%s\n", rc, rc == -4 ? " -- zero cycle count" : ""); s23_rpc_close(&rpc); return 3; }
    printf("{\"op\":\"ping\",\"buffer_kind\":\"%s\",\"iters\":%d,\"rtt_ms\":%.4f,\"dsp_cycles\":%llu}\n",
           s23_rpcmem_kind(), iters, rtt, (unsigned long long)cycles);
  } else if (!strcmp(cmd, "--gemm")) {
    if (argi + 2 >= argc) { usage(); return 1; }
    uint32_t rows = (uint32_t)atoi(argv[argi]), K = (uint32_t)atoi(argv[argi + 1]), m = (uint32_t)atoi(argv[argi + 2]);
    double err = 0; uint64_t cycles = 0;
    int rc = gemm_check(&rpc, rows, K, m, &err, &cycles);
    if (rc != 0) { fprintf(stderr, "error: gemm failed (rc %d)\n", rc); s23_rpc_close(&rpc); return 3; }
    /* same-reference tolerance: exactly 0 on this scaffold (both sides run the scalar
     * reference kernel). A future HVX/HMX kernel is allowed the quant noise ceiling
     * (rel L2 ~7.4e-2, see tests/hexagon_parity). */
    printf("{\"op\":\"gemm\",\"buffer_kind\":\"%s\",\"rows\":%u,\"K\":%u,\"m\":%u,\"max_abs_err\":%.3e,\"dsp_cycles\":%llu}\n",
           s23_rpcmem_kind(),
           rows, K, m, err, (unsigned long long)cycles);
    if (err > 1e-5) { fprintf(stderr, "error: reference parity exceeded (%g)\n", err); s23_rpc_close(&rpc); return 4; }
  } else if (!strcmp(cmd, "--gdn")) {
    if (argi + 1 >= argc) { usage(); return 1; }
    uint32_t nh = (uint32_t)atoi(argv[argi]), dk = (uint32_t)atoi(argv[argi + 1]);
    double err = 0; uint64_t cycles = 0;
    int rc = gdn_check(&rpc, nh, dk, &err, &cycles);
    if (rc != 0) { fprintf(stderr, "error: gdn failed (rc %d)\n", rc); s23_rpc_close(&rpc); return 3; }
    printf("{\"op\":\"gdn\",\"buffer_kind\":\"%s\",\"nh\":%u,\"dk\":%u,\"max_abs_err\":%.3e,\"dsp_cycles\":%llu}\n",
           s23_rpcmem_kind(),
           nh, dk, err, (unsigned long long)cycles);
    if (err > 1e-5) { fprintf(stderr, "error: reference parity exceeded (%g)\n", err); s23_rpc_close(&rpc); return 4; }
  } else if (!strcmp(cmd, "--parity")) {
    double rtt = 0, gerr = 0, derr = 0;
    uint64_t pcyc = 0, gcyc = 0, dcyc = 0;
    int rc = 0;
    rc |= ping_bench(&rpc, 100, &rtt, &pcyc);
    rc |= gemm_check(&rpc, 12, 128, 3, &gerr, &gcyc);
    rc |= gdn_check(&rpc, 2, 8, &derr, &dcyc);
    printf("{\"schema\":\"s23-spike-parity\",\"backend\":\"%s\",\"buffer_kind\":\"%s\",\"unsigned_pd_rc\":%ld,"
           "\"ping_rtt_ms\":%.4f,\"ping_cycles\":%llu,"
           "\"gemm_max_abs_err\":%.3e,\"gemm_cycles\":%llu,"
           "\"gdn_max_abs_err\":%.3e,\"gdn_cycles\":%llu,\"rc\":%d}\n",
           backend_name, s23_rpcmem_kind(), unsigned_pd_rc,
           rtt, (unsigned long long)pcyc, gerr, (unsigned long long)gcyc,
           derr, (unsigned long long)dcyc, rc);
    if (rc != 0 || gerr > 1e-5 || derr > 1e-5) { s23_rpc_close(&rpc); return 4; }
  } else {
    usage();
    s23_rpc_close(&rpc);
    return 1;
  }
  s23_rpc_close(&rpc);
  (void)failures;
  return 0;
}
