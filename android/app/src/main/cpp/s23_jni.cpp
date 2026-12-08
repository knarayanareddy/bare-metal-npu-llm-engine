/* s23_jni.cpp -- Android JNI bridge for the s23 engine slice (future app integration).
 *
 * Fixes over the review draft (github-repo-review.md 3.2/3.3):
 *   - include path to hexagon/ is corrected (the draft's ../../../../hexagon resolved to
 *     a nonexistent android/hexagon/; it needs FIVE levels up to the repo root);
 *   - s23_open/s23_close/s23_call now exist (the draft referenced but never defined them);
 *   - nativeGemm takes REAL weights + bf16 scales + activations with full bounds checks --
 *     the draft fed uninitialized buffers and ignored its `sessions` argument;
 *   - nativeGdnStep is implemented (the draft claimed it existed);
 *   - `sessions` opens that many independent FastRPC sessions (for the llama.cpp-style
 *     multi-session layer split) and every native call is routed through one of them.
 *
 * Compile status: syntax-verified on host (android/tests/jni_stub + s23_jni_syntax_test.sh);
 * linking against the real NDK jni.h + libcdsprpc is DEVICE-UNVERIFIED (needs the NDK).
 */
#include <jni.h>
#include <stdlib.h>
#include <string.h>

#include "s23_rpc.h"
#include "fastrpc_ring.h"
#include "rpcmem_buffer.h"
#include "s23_ops.h"   /* shared PING/GEMM/GDN ops (identical to the CLI) */
#include "../../../../../hexagon/kernels/s23_fixture.h"

#define S23_MAX_SESSIONS 4

typedef struct {
  s23_rpc_t rpc[S23_MAX_SESSIONS];
  int n_sessions;
  int open;
  s23_ring_t ring;
  int ring_ok;
} s23_ctx_t;

static s23_ctx_t g_ctx;

/* field-wise reset: the ring holds C++ atomics, so memset(&g_ctx, ...) is not legal */
static void ctx_reset(void) {
  memset(g_ctx.rpc, 0, sizeof g_ctx.rpc);   /* trivial POD part */
  g_ctx.n_sessions = 0;
  g_ctx.open = 0;
  g_ctx.ring_ok = 0;
  s23_ring_reset(&g_ctx.ring);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_s23engine_s23_S23Native_nativeOpen(JNIEnv *, jclass, jint sessions) {
  if (g_ctx.open) return 0;                       /* one context per process for the spike */
  int n = (int)sessions;
  if (n < 1 || n > S23_MAX_SESSIONS) return 0;
  ctx_reset();
  /* generated URI from s23.idl -- never a hand-written "file://<so>:/<symbol>" */
  const char *uri = s23_URI "&_dom=cdsp";
  for (int i = 0; i < n; i++) {
    if (s23_rpc_open(&g_ctx.rpc[i], uri) != 0) {
      for (int j = 0; j < i; j++) s23_rpc_close(&g_ctx.rpc[j]);
      return 0;                                   /* partial failure: close what we opened */
    }
  }
  g_ctx.n_sessions = n;
  if (s23_ring_init(&g_ctx.ring, 8u << 20) == 0) g_ctx.ring_ok = 1;
  g_ctx.open = 1;
  return (jlong)(uintptr_t)&g_ctx;
}

extern "C" JNIEXPORT void JNICALL
Java_com_s23engine_s23_S23Native_nativeClose(JNIEnv *, jclass) {
  if (!g_ctx.open) return;
  for (int i = 0; i < g_ctx.n_sessions; i++) s23_rpc_close(&g_ctx.rpc[i]);
  if (g_ctx.ring_ok) s23_ring_destroy(&g_ctx.ring);
  ctx_reset();
}

/* bounds-checked buffer placement: [off, off+size) must fit the buffer and be 64-aligned */
static int place(uint64_t *off, uint64_t size, uint64_t len) {
  if (*off & 63u) return -1;
  if (size > len || *off > len - size) return -1;
  *off += size;
  return 0;
}

/* nativeGemm(weights, scales, x, out, rows, K, m, sessionId):
 *   weights int8 [rows*K/2] (packed int4), scales [rows*K/64] (bf16 bits as jshort),
 *   x float [m*K], out float [m*rows]. Runs through session `sessionId`. */
extern "C" JNIEXPORT jint JNICALL
Java_com_s23engine_s23_S23Native_nativeGemm(JNIEnv *env, jclass, jbyteArray jw, jshortArray js,
                                            jfloatArray jx, jfloatArray jo,
                                            jint rows, jint K, jint m, jint sessionId) {
  if (!g_ctx.open) return -100;
  if (rows <= 0 || K <= 0 || m <= 0 || K % 64 != 0) return -6;         /* S23_ERR_SHAPE */
  if (sessionId < 0 || sessionId >= g_ctx.n_sessions) return -101;
  uint32_t groups = (uint32_t)K / 64;
  jsize wlen = (jsize)((int64_t)rows * K / 2), slen = (jsize)((int64_t)rows * groups),
        xlen = (jsize)((int64_t)m * K), olen = (jsize)((int64_t)m * rows);
  if (env->GetArrayLength(jw) < wlen || env->GetArrayLength(js) < slen ||
      env->GetArrayLength(jx) < xlen || env->GetArrayLength(jo) < olen) return -4;  /* S23_ERR_BOUNDS */

  uint64_t len = s23_fixture_gemm_bytes((uint32_t)rows, (uint32_t)K, (uint32_t)m);
  s23_rpcmem_buf_t rmem;
  if (s23_rpcmem_buf_init(&rmem, (size_t)len) != 0) return -102;   /* rpcmem: padded
      capacity 64-byte rounded; the wire length below stays the LOGICAL len */
  uint8_t *buf = (uint8_t *)rmem.ptr;
  memset(buf, 0, (size_t)len);
  s23_gemm_req_t *req = (s23_gemm_req_t *)buf;
  req->hdr.magic = S23_MAGIC; req->hdr.op = S23_OP_INT4_GEMM;
  req->rows = (uint32_t)rows; req->K = (uint32_t)K; req->m = (uint32_t)m; req->groups = groups;
  uint64_t off = (sizeof(s23_gemm_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  req->wdata_off = off;
  if (place(&off, (uint64_t)wlen, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->wscales_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)slen * 2, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->x_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)xlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->out_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)olen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }

  jbyte *w = env->GetByteArrayElements(jw, NULL);
  jshort *s = env->GetShortArrayElements(js, NULL);
  jfloat *x = env->GetFloatArrayElements(jx, NULL);
  jfloat *o = env->GetFloatArrayElements(jo, NULL);
  memcpy(buf + req->wdata_off, w, (size_t)wlen);
  memcpy(buf + req->wscales_off, s, (size_t)slen * 2);
  memcpy(buf + req->x_off, x, (size_t)xlen * 4);

  int rc = s23_rpc_call(&g_ctx.rpc[sessionId], buf, len);
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  int status = (rc == 0) ? resp->status : -3;
  if (status == S23_OK) memcpy(o, buf + req->out_off, (size_t)olen * 4);

  env->ReleaseByteArrayElements(jw, w, JNI_ABORT);
  env->ReleaseShortArrayElements(js, s, JNI_ABORT);
  env->ReleaseFloatArrayElements(jx, x, JNI_ABORT);
  env->ReleaseFloatArrayElements(jo, o, status == S23_OK ? 0 : JNI_ABORT);
  s23_rpcmem_buf_destroy(&rmem);
  return status;
}

/* nativeGdnStep(state, q, k, v, b, a, dtb, alog, out, nh, dk, sessionId): state updated
 * in place; all arrays bounds-checked against the computed sizes. */
extern "C" JNIEXPORT jint JNICALL
Java_com_s23engine_s23_S23Native_nativeGdnStep(JNIEnv *env, jclass,
                                               jfloatArray js_, jfloatArray jq, jfloatArray jk,
                                               jfloatArray jv, jfloatArray jb, jfloatArray ja,
                                               jfloatArray jdtb, jfloatArray jalog, jfloatArray jo,
                                               jint nh, jint dk, jint sessionId) {
  if (!g_ctx.open) return -100;
  if (nh <= 0 || dk <= 0) return -6;
  if (sessionId < 0 || sessionId >= g_ctx.n_sessions) return -101;
  jsize slen = (jsize)((int64_t)nh * dk * dk), vlen = (jsize)((int64_t)nh * dk), hlen = nh;
  if (env->GetArrayLength(js_) < slen || env->GetArrayLength(jq) < vlen ||
      env->GetArrayLength(jk) < vlen || env->GetArrayLength(jv) < vlen ||
      env->GetArrayLength(jb) < hlen || env->GetArrayLength(ja) < hlen ||
      env->GetArrayLength(jdtb) < hlen || env->GetArrayLength(jalog) < hlen ||
      env->GetArrayLength(jo) < vlen) return -4;

  uint64_t len = s23_fixture_gdn_bytes((uint32_t)nh, (uint32_t)dk);
  s23_rpcmem_buf_t rmem;
  if (s23_rpcmem_buf_init(&rmem, (size_t)len) != 0) return -102;   /* rpcmem: padded
      capacity 64-byte rounded; the wire length below stays the LOGICAL len */
  uint8_t *buf = (uint8_t *)rmem.ptr;
  memset(buf, 0, (size_t)len);
  s23_gdn_req_t *req = (s23_gdn_req_t *)buf;
  req->hdr.magic = S23_MAGIC; req->hdr.op = S23_OP_GDN_STEP;
  req->nh = (uint32_t)nh; req->dk = (uint32_t)dk;
  uint64_t off = (sizeof(s23_gdn_req_t) + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  req->s_off = off;
  if (place(&off, (uint64_t)slen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->q_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)vlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->k_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)vlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->v_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)vlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->b_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)hlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->a_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)hlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->dtb_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)hlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->alog_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)hlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }
  req->o_off = (off + S23_ALIGN - 1) & ~(uint64_t)(S23_ALIGN - 1);
  if (place(&off, (uint64_t)vlen * 4, len) != 0) { s23_rpcmem_buf_destroy(&rmem); return -4; }

  struct { jfloatArray a; jsize n; uint64_t off; } copy[] = {
    { js_, slen, req->s_off }, { jq, vlen, req->q_off }, { jk, vlen, req->k_off },
    { jv, vlen, req->v_off }, { jb, hlen, req->b_off }, { ja, hlen, req->a_off },
    { jdtb, hlen, req->dtb_off }, { jalog, hlen, req->alog_off },
  };
  jfloat *elems[8];
  for (int i = 0; i < 8; i++) {
    elems[i] = env->GetFloatArrayElements(copy[i].a, NULL);
    memcpy(buf + copy[i].off, elems[i], (size_t)copy[i].n * 4);
  }
  jfloat *o = env->GetFloatArrayElements(jo, NULL);

  int rc = s23_rpc_call(&g_ctx.rpc[sessionId], buf, len);
  s23_resp_hdr_t *resp = (s23_resp_hdr_t *)(buf + len - sizeof(s23_resp_hdr_t));
  int status = (rc == 0) ? resp->status : -3;
  if (status == S23_OK) {
    memcpy(elems[0], buf + req->s_off, (size_t)slen * 4);   /* state updated in place */
    memcpy(o, buf + req->o_off, (size_t)vlen * 4);
  }
  for (int i = 0; i < 8; i++)
    env->ReleaseFloatArrayElements(copy[i].a, elems[i], (status == S23_OK && i == 0) ? 0 : JNI_ABORT);
  env->ReleaseFloatArrayElements(jo, o, status == S23_OK ? 0 : JNI_ABORT);
  s23_rpcmem_buf_destroy(&rmem);
  return status;
}

/* ---- UI helpers (Phase 5): same ops as the CLI, JSON in / JSON out ------------- */

extern "C" JNIEXPORT jstring JNICALL
Java_com_s23engine_s23_S23Native_nativeBackend(JNIEnv *env, jclass) {
  char out[128];
  snprintf(out, sizeof out, "{\"backend\":\"%s\",\"buffer_kind\":\"%s\"}",
           s23_ops_backend_name(), s23_rpcmem_kind());
  return env->NewStringUTF(out);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_s23engine_s23_S23Native_nativePing(JNIEnv *env, jclass, jint iters, jint sessionId) {
  char out[256];
  if (!g_ctx.open || sessionId < 0 || sessionId >= g_ctx.n_sessions || iters < 1) {
    snprintf(out, sizeof out, "{\"op\":\"ping\",\"rc\":-100}");
    return env->NewStringUTF(out);
  }
  double rtt; uint64_t cyc = 0;
  int rc = ping_bench(&g_ctx.rpc[sessionId], (int)iters, &rtt, &cyc);
  snprintf(out, sizeof out,
           "{\"op\":\"ping\",\"buffer_kind\":\"%s\",\"iters\":%d,\"rtt_ms\":%.4f,\"dsp_cycles\":%llu,\"rc\":%d}",
           s23_rpcmem_kind(), (int)iters, rtt, (unsigned long long)cyc, rc);
  return env->NewStringUTF(out);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_s23engine_s23_S23Native_nativeGemmParity(JNIEnv *env, jclass, jint rows, jint K,
                                                  jint m, jint sessionId) {
  char out[256];
  if (!g_ctx.open || sessionId < 0 || sessionId >= g_ctx.n_sessions ||
      rows <= 0 || K <= 0 || m <= 0 || K % 64 != 0) {
    snprintf(out, sizeof out, "{\"op\":\"gemm\",\"rc\":-100}");
    return env->NewStringUTF(out);
  }
  double err = -1; uint64_t cyc = 0;
  int rc = gemm_check(&g_ctx.rpc[sessionId], (uint32_t)rows, (uint32_t)K, (uint32_t)m, &err, &cyc);
  snprintf(out, sizeof out,
           "{\"op\":\"gemm\",\"buffer_kind\":\"%s\",\"rows\":%u,\"K\":%u,\"m\":%u,\"max_abs_err\":%.3e,\"dsp_cycles\":%llu,\"rc\":%d}",
           s23_rpcmem_kind(), (unsigned)rows, (unsigned)K, (unsigned)m, err,
           (unsigned long long)cyc, rc);
  return env->NewStringUTF(out);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_s23engine_s23_S23Native_nativeGdnParity(JNIEnv *env, jclass, jint nh, jint dk,
                                                 jint sessionId) {
  char out[256];
  if (!g_ctx.open || sessionId < 0 || sessionId >= g_ctx.n_sessions || nh <= 0 || dk <= 0) {
    snprintf(out, sizeof out, "{\"op\":\"gdn\",\"rc\":-100}");
    return env->NewStringUTF(out);
  }
  double err = -1; uint64_t cyc = 0;
  int rc = gdn_check(&g_ctx.rpc[sessionId], (uint32_t)nh, (uint32_t)dk, &err, &cyc);
  snprintf(out, sizeof out,
           "{\"op\":\"gdn\",\"buffer_kind\":\"%s\",\"nh\":%u,\"dk\":%u,\"max_abs_err\":%.3e,\"dsp_cycles\":%llu,\"rc\":%d}",
           s23_rpcmem_kind(), (unsigned)nh, (unsigned)dk, err,
           (unsigned long long)cyc, rc);
  return env->NewStringUTF(out);
}
