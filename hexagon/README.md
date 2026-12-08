# hexagon/ — the minimum Hexagon slice (Phase 5)

The smallest DSP program that can answer the engineering questions of Gate C: can an int4
expert GEMM and a GDN decode step run on the v73 HMX/HVX at useful efficiency, behind a
FastRPC session, with numbers that match the host reference?

```
skel/s23_iface.h     CPU <-> DSP wire ABI (one header, both sides)
skel/s23_skel.c      DSP dispatch + op bodies (calls kernels/ref_kernels.h)
kernels/ref_kernels.h  shared numerical reference (validated on host by tests/hexagon_parity)
```

## What runs where

| piece | host (CI today) | device (Phase 5 spike) |
|---|---|---|
| `kernels/ref_kernels.h` | `tests/hexagon_parity` proves it vs float64 | DSP op bodies must match it within tolerance |
| `skel/s23_skel.c` | not compiled (needs SDK headers) | compiled into `libs23_skell.so` (unsigned PD) |
| dispatch | — | via generated FastRPC stub (`s23_call`) |

## Build recipe (Hexagon SDK 6.7)

The llama.cpp snapdragon toolchain containers carry the whole cross-toolchain (Android NDK
r28b + Hexagon SDK 6.7.0.0), which is the fastest way to get a working environment:

```bash
docker run -it --rm -u $(id -u) -v $(pwd):/workspace --platform linux/amd64 \
  ghcr.io/snapdragon-toolchain/arm64-android:v0.8
```

Then, inside the container (adapt to your SDK's skel/IDL template):

1. Generate the FastRPC stub/skel from the interface (`s23_iface.h` is intentionally plain C;
   either wrap it in an IDL or hand-roll `s23_open/s23_close/s23_call` as in htp-ops-lib).
2. Build `s23_skel.c` + generated skel with `hexagon-clang` for v73
   (`-mv73 -O2`), linking `libs23_skell.so` for the unsigned PD.
3. Build the CPU side (`android/app/src/main/cpp`) with the NDK, linking `libcdsprpc.so`
   and the generated stub.
4. `adb push` both and run the parity harness on device: same inputs as
   `tests/hexagon_parity/parity_test.c`, assert `max|dsp - reference| <= tol` and record
   `resp->cycles` for the Gate C throughput check.

## Spike exit criteria (Gate C)

* `S23_OP_PING`: round-trip works with rpcmem buffers (sanity).
* `S23_OP_INT4_GEMM`: matches `ref_int4_gemm` within 1e-3 abs; throughput ≥ 30% of HMX
  FP16 peak on v73 at M ≥ 8.
* `S23_OP_GDN_STEP`: matches `ref_gdn_step` within 1e-4 abs; state stays resident in VTCM.

Only after these pass does the P4 streaming scheduler (UDMA double-buffered experts through
the `fastrpc_ring`) get built.
