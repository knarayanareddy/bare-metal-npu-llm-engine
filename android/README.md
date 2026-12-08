# android/ — host-side scaffold for the phone engine (Phase 5)

The CPU half of the spike: an Android library that opens FastRPC sessions to the cDSP, streams
expert bytes through an rpcmem ring, and calls the skel in `../../hexagon/`.

> **Status: scaffold — it does NOT compile as checked in.** The JNI include path and the
> generated FastRPC stubs are absent, so `s23_jni.cpp` cannot be built without SDK glue
> (see `DEVICE_READINESS.md`). Do not treat this directory as a buildable device target yet.

```
app/src/main/cpp/s23_jni.cpp     JNI bridge (the only file that knows FastRPC)
app/src/main/cpp/fastrpc_ring.h  double-buffered rpcmem ring (host-compilable for tests)
```

## Java/Kotlin surface

```java
class S23Engine {
  static { System.loadLibrary("s23engine"); }
  static native long nativeOpen(int sessions);
  static native int  nativeGemm(long h, float[] x, float[] out, int rows, int k, int m);
  static native void nativeClose(long h);
}
```

## Build

1. Use the cross-toolchain container (see `../../hexagon/README.md`) or a local
   Android Studio + NDK r28b + Hexagon SDK 6.7 install.
2. CMake/ndk-build your library from `app/src/main/cpp`, linking `libcdsprpc.so`,
   `liblog.so`, and the generated FastRPC stub for `s23_iface.h`.
3. `adb push` the skel `.so` to `/data/local/tmp` (unsigned PD) and the APK/library as usual.

## P1 hooks

* The UFS measurement tools (`tools/ufs_bench`) run first — Gate A before any of this is
  performance-relevant.
* The rpcmem ring size is the P4 expert window: two slots of one layer-set (~3.5 MB at real
  scale), matching the VTCM double-buffer in `prototype/README.md`.
* Memory: watch `lmkd` while holding the 3–6 GB expert cache; the roadmap's Android memory
  risk is real and unmeasured.
