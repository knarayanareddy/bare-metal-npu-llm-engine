# hexagon/ — the minimum Hexagon FastRPC spike (DSP side)

The smallest DSP program that answers the Gate C questions: can an int4 expert GEMM and a
GDN decode step run on the SM8550 cDSP (v73) at useful efficiency, behind a FastRPC
session, with numbers that match the host reference?

```
skel/s23_iface.h      CPU <-> DSP wire ABI (one header, both sides)
skel/s23_skel.c       hardened dispatch + real skel entry (__QAIC_SKEL(s23_invoke)) + op
                      method table. Host-tested via tests/hexagon_parity/skel_host_test.
skel/s23.idl          FastRPC interface for qaic-generated glue (optional; build_skel.sh)
kernels/ref_kernels.h scalar REFERENCE kernels (REFERENCE_ONLY -- no HVX/HMX claim)
kernels/s23_fixture.h seeded real-weight fixture shared by CPU + DSP (never uninitialized)
build_skel.sh         Hexagon SDK 6.7 build: hexagon-clang -mv73, unsigned PD
```

## What is verified on the host (CI)

`make -C tests/hexagon_parity skel_host_test` compiles `s23_skel.c` in host mode and
proves: fixture GEMM/GDN dispatch matches the reference kernels exactly; every
bounds/alignment/shape/magic/opcode error is rejected with the right code; the response
lands at the buffer tail; PING reports a non-zero cycle count. `android/tests/
s23_jni_syntax_test.sh` additionally builds and runs the CPU-side spike end-to-end against
this dispatch (`--local --parity`).

## What is UNVERIFIED (needs the S23 + SDK)

Everything below this line has **not** been compiled or run in this environment (no Hexagon
SDK, no device). The code paths exist and follow the community HTP library patterns
(htp-ops-lib, ggml-hexagon), but until `build_skel.sh` and `deploy_spike.sh --parity`
succeed on hardware there is **no device evidence**:

1. `bash build_skel.sh` (needs `HEXAGON_SDK_ROOT`, Hexagon SDK 6.7; exact error messages
   name the missing piece).
2. `bash ../android/build_spike.sh` (needs `ANDROID_NDK_HOME`, `HEXAGON_SDK_ROOT`).
3. `bash ../android/deploy_spike.sh --parity` (needs an authorized adb device).

The dispatch measures cycles with `HAP_perf_get_pcycles()` on the device build and returns
an explicit `-10` (never a fake zero) when no counter exists. The op bodies are scalar
**reference** kernels; HVX/HMX replacements slot behind the same function boundaries and
require their own device evidence before any acceleration claim.
