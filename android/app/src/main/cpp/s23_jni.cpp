/* s23_jni.cpp -- Android JNI bridge to the Hexagon skel (Phase 5 scaffold).
 *
 * SCAFFOLD: the FastRPC session open/close and remote handle calls follow the standard
 * pattern from the Hexagon SDK and ggml-hexagon; ADAPT the generated stub headers
 * (s23_stub.c / s23.h from the IDL build) to the calls marked ADAPT below. Keep this file
 * the ONLY place that knows about FastRPC so the Java/Kotlin layer stays trivial.
 *
 * Java side (see ../README.md):
 *   class S23Engine {
 *     static { System.loadLibrary("s23engine"); }
 *     static native long nativeOpen(int sessions);
 *     static native int  nativeGemm(long h, float[] x, float[] out, int rows, int k, int m);
 *     static native int  nativeGdnStep(long h, float[] s, float[] q, float[] k, float[] v, ...);
 *     static native void nativeClose(long h);
 *   }
 */
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fastrpc_ring.h"
#include "../../../../hexagon/skel/s23_iface.h"

/* ADAPT: generated FastRPC stub for the skel (s23_stub.c) declares:
 *   int s23_open(const char *uri, remote_handle64 *h);
 *   int s23_close(remote_handle64 h);
 *   int s23_call(remote_handle64 h, uint8_t *buf, uint64_t len);   // -> s23_dispatch on DSP
 */
typedef uint64_t remote_handle64;
extern int s23_open(const char *uri, remote_handle64 *h);   /* ADAPT: generated stub */
extern int s23_close(remote_handle64 h);                    /* ADAPT: generated stub */
extern int s23_call(remote_handle64 h, uint8_t *buf, uint64_t len); /* ADAPT: generated stub */

typedef struct {
  remote_handle64 handle;
  s23_ring_t ring;
} S23Engine;

extern "C" JNIEXPORT jlong JNICALL
Java_com_example_s23_S23Engine_nativeOpen(JNIEnv *, jclass, jint sessions) {
  (void)sessions; /* P4: one session per DSP VA window half; see IMPLEMENTATION_PLAN.md */
  S23Engine *e = (S23Engine *)calloc(1, sizeof(S23Engine));
  if (!e) return 0;
  /* session URI "fastrpc:cdsp" for the compute DSP; open two sessions for the layer split */
  if (s23_open("fastrpc:cdsp", &e->handle) != 0) { free(e); return 0; } /* ADAPT */
  if (s23_ring_init(&e->ring, 2u << 20) != 0) { s23_close(e->handle); free(e); return 0; }
  return (jlong)(intptr_t)e;
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_s23_S23Engine_nativeClose(JNIEnv *, jclass, jlong h) {
  S23Engine *e = (S23Engine *)(intptr_t)h;
  if (!e) return;
  s23_ring_destroy(&e->ring);
  s23_close(e->handle);
  free(e);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_example_s23_S23Engine_nativeGemm(JNIEnv *env, jclass, jlong h,
                                          jfloatArray x, jfloatArray out,
                                          jint rows, jint k, jint m) {
  S23Engine *e = (S23Engine *)(intptr_t)h;
  if (!e) return -1;
  uint8_t *buf = s23_ring_back(&e->ring);

  s23_gemm_req_t req = {};
  req.hdr.magic = S23_MAGIC;
  req.hdr.op = S23_OP_INT4_GEMM;
  req.rows = (uint32_t)rows; req.K = (uint32_t)k; req.m = (uint32_t)m;
  req.groups = (uint32_t)k / 64;
  req.wdata_off = sizeof(req);
  req.wscales_off = req.wdata_off + (uint64_t)rows * (k / 2);
  req.x_off = (req.wscales_off + (uint64_t)rows * req.groups * 2 + 63) & ~63ull;
  req.out_off = (req.x_off + (uint64_t)m * k * sizeof(float) + 63) & ~63ull;
  memcpy(buf, &req, sizeof(req));

  env->GetFloatArrayRegion(x, 0, m * k, (jfloat *)(buf + req.x_off));
  uint8_t *slot = s23_ring_flip(&e->ring);
  int st = s23_call(e->handle, slot, e->ring.slot_bytes); /* ADAPT: blocks on the fence */
  s23_ring_done(&e->ring);
  if (st == 0) env->SetFloatArrayRegion(out, 0, m * rows, (jfloat *)(slot + req.out_off));
  return st;
}
