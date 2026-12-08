# hexagon/ — the minimum Hexagon FastRPC spike (DSP side)

The smallest DSP program that answers the Gate C questions: can an int4 expert GEMM and a
GDN decode step run on the SM8550 cDSP (v73) at useful efficiency, behind a FastRPC
session, with numbers that match the host reference?

```
skel/s23.idl          THE ABI: remote_handle64 interface with `inrout sequence<octet>`.
                      qaic generates s23.h / s23_stub.c / s23_skel.c (never checked in).
skel/s23_iface.h      the wire protocol INSIDE the buffer (request head, response tail)
skel/s23_impl.c       our IDL method bodies (s23_open/s23_close/s23_invoke) + hardened
                      dispatch + op method table. Host-tested via
                      tests/hexagon_parity/skel_host_test.
skel/s23_idl_api.h    hand-transcribed contract of the generated s23.h (host tests only;
                      real builds compile s23_impl.c against the GENERATED header)
kernels/ref_kernels.h scalar REFERENCE kernels (REFERENCE_ONLY -- no HVX/HMX claim)
kernels/s23_fixture.h seeded real-weight fixture shared by CPU + DSP (never uninitialized)
build_skel.sh         Hexagon SDK 6.7 build: qaic + hexagon-clang v73 -> libs23_skel.so
                      (unsigned PD; the output name matches the generated s23_URI)
```

## What is verified on the host (CI)

`make -C tests/hexagon_parity skel_host_test` compiles `s23_impl.c` in host mode and
proves: fixture GEMM/GDN dispatch matches the reference kernels exactly; every
bounds/alignment/shape/magic/opcode error is rejected with the right code; the response
lands at the buffer tail; PING reports a non-zero cycle count; the IDL method contract
holds (method return 0 whenever a response was written, op status in resp->status, small
integer handles). `android/tests/s23_jni_syntax_test.sh` additionally builds and runs the
CPU-side spike end-to-end against this dispatch (LOCAL_REFERENCE `--local --parity`), and
`android/tests/no_manual_abi_test.sh` proves the hand-written ABI (manual
remote_handle64_invoke, scalar packing, hand-written URIs, manual __QAIC_SKEL) stays
deleted. When QAIC can be built in CI, the qaic-generation job generates the real
s23.h/s23_stub.c/s23_skel.c from s23.idl and compiles `s23_impl.c` against the generated
header so signature drift fails the build.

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
