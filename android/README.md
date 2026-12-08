# android/ — the CPU side of the minimum FastRPC spike

```
app/src/main/cpp/rpcmem_buffer.h  the ONE shared-buffer abstraction: SDK rpcmem for every
app/src/main/cpp/rpcmem_buffer.c  CPU<->DSP buffer (64-byte capacity rounding, logical
                                  length vs padded capacity, fd validation, process-wide
                                  rpcmem_init/deinit with a no-deinit-while-live rule).
                                  Host tests use an explicit rpcmem shim (real API
                                  signatures, tracked allocator pairing) and report
                                  buffer_kind "shim" -- never "rpcmem".
app/src/main/cpp/fastrpc_ring.h   rpcmem ring on the same wrapper (atomics, bounds,
                                  failure cleanup)
app/src/main/cpp/s23_rpc.h        one call seam: FastRPC (device) or local dispatch (host)
app/src/main/cpp/s23_spike.cpp    CLI spike: --ping / --gemm / --gdn / --parity (device
                                  parity harness) -- preferred over an APK for bring-up
app/src/main/cpp/s23_jni.cpp      JNI bridge (nativeOpen/nativeGemm/nativeGdnStep; real
                                  weights + scales, bounds-checked, sessions honored)
CMakeLists.txt                    builds s23_spike + libs23_jni (NDK or host)
build_spike.sh                    NDK/host builds with exact missing-dependency errors
deploy_spike.sh                   adb push + run + --parity harness on the phone
deploy_app.sh                     APK build/verify/install/selftest harness (app-UID
                                  FastRPC evidence; no root workarounds)
app/ + Gradle files               the minimum spike APK (Phase 5): S23Native.kt mirrors
                                  the JNIEXPORT symbols (android/tests/jni_contract_test.sh
                                  pins the names), MainActivity shows honest backend
                                  state (LOCAL_REFERENCE / FASTRPC_UNAVAILABLE /
                                  FASTRPC_READY) and raw JSON output. The CLI remains
                                  the authoritative transport test.
tests/s23_jni_syntax_test.sh      HOST verification (CI): stub-JNI syntax check, spike
                                  build + --local parity run against the skel dispatch
tests/jni_stub/jni.h              minimal JNI surface for the syntax check only
```

## Verified here (host, CI)

`bash android/tests/s23_jni_syntax_test.sh` — compiles `s23_jni.cpp` (stub JNI; proves the
include-path fix), compiles `s23_spike.cpp`, and runs the spike end-to-end in `--local`
mode: seeded real-weight fixtures through the skel dispatch with exact reference parity and
non-zero cycle counts. `tests/fastrpc_ring_host_test` covers the ring's state machine,
bounds rejections and allocation-failure cleanup.

## UNVERIFIED (needs NDK + Hexagon SDK + device)

The real builds (`bash android/build_spike.sh` → ARM64 binaries linking `libcdsprpc.so`)
and any on-device run (`bash android/deploy_spike.sh --parity`) have **not** been executed
in this environment: no NDK, no Hexagon SDK, no adb device. Each script fails with an exact
missing-dependency message instead of half-working. The first successful `--parity` run on
the S23 is the FastRPC bring-up evidence tracked in `../DEVICE_READINESS.md`.
