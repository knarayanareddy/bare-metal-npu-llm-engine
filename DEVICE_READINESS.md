# DEVICE_READINESS.md — what is proven, what is not, and the exact blockers

Last updated: 2026-12-08 (after the review-driven fix pass; see git log `Phase 0..5`).

**Verdict: host-ready only.** Everything below is evidence-backed. Nothing is marked
device-ready without a build AND (where possible) a run on hardware, per the brief.

## Verification matrix

| item | status | evidence / exact blocker |
|---|---|---|
| Host prototype (C, deterministic, regression) | **VERIFIED** | `bash prototype/tests/regression.sh` green; canonical hash `44f009dfe44072a6` |
| Web report (typecheck, 17 vitest, build) | **VERIFIED** | `npm run typecheck && npm test && npm run build` |
| `reproduce.sh` (idempotent) | **VERIFIED** | passes and leaves `git status` clean (CI-enforced) |
| ufs_bench host build + smoke + safety props | **VERIFIED** | `make -C tools/ufs_bench clean all`, `smoke_test.sh`, `tests/mock_adb_test.sh` (x86-refusal, direct!=1 rejection) |
| ufs_bench **on the S23** | **UNVERIFIED** | no NDK (`make android NDK=...` unrun), no adb device. Exact blocker: `error: NDK not set...`; `run_ufs_bench.sh` requires an authorized adb device |
| Routing extractor (Zipf fix, guards) | **VERIFIED** | 11 unit tests incl. ID-permutation invariance (CI) |
| Routing recorder on a real Qwen4 checkpoint | **UNVERIFIED** | needs GPU + checkpoint + `requirements-optional.txt`; exact blocker: no GPU/checkpoint in this environment |
| Hexagon skel dispatch logic (bounds, fixtures, cycles) | **VERIFIED (host)** | `tests/hexagon_parity/skel_host_test` green (incl. the IDL method contract: 0 = response written, status in `resp->status`, small-integer handles); `android/tests/s23_jni_syntax_test.sh` runs the spike `--local --parity` (gemm/gdn err 0.0, cycles non-zero) |
| Generated IDL ABI policy (s23.idl is the single source of truth) | **VERIFIED (host)** | `android/tests/no_manual_abi_test.sh` proves no manual `remote_handle64_invoke`/scalar packing/hand-written URI/`__QAIC_SKEL` remains; generated outputs are never committed. The real `s23.h`/`s23_stub.c`/`s23_skel.c` are produced by qaic (CI generation job builds QAIC from public source) or the SDK's qaic |
| Android/Hexagon **FastRPC spike built with NDK+SDK** | **UNVERIFIED** | exact blockers: `error: ANDROID_NDK_HOME is not set...` (`android/build_spike.sh`); `error: HEXAGON_SDK_ROOT is not set...` / `error: qaic ... not found` (`hexagon/build_skel.sh`) |
| Unsigned-PD offload on stock S23 | **UNVERIFIED** | the documented probe runs first in `s23_spike --fastrpc` (`remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE, CDSP_DOMAIN_ID)`) and RECORDS the return code; a refusal stops the run with an actionable message. adb-shell success does not imply an ordinary app UID has the same permission; a stock-policy refusal is a firmware-policy blocker to document (no root/remount) |
| Spike **running on the S23 (cDSP v73)** | **UNVERIFIED** | requires the two builds above + an authorized adb device (`android/deploy_spike.sh --parity`) |
| HVX/HMX kernels | **NOT IMPLEMENTED** | op bodies are labeled `REFERENCE_ONLY` scalar kernels; no acceleration claim exists |
| llama.cpp real-model baseline | **UNVERIFIED** | no GPU/llama.cpp/checkpoint here; tool + verified flags ready (`tools/llama_baseline/`), zero real numbers recorded |

## What to run on the S23 (in order)

```bash
# 0. prerequisites on your workstation
export ANDROID_NDK_HOME=/path/to/android-ndk-r28b
export HEXAGON_SDK_ROOT=/path/to/hexagon-sdk-6.7
export QAIC_EXECUTABLE=/path/to/qaic          # SDK's qaic, or one built from github.com/qualcomm/QAIC

# 1. P1 UFS measurement (decisive unknown #1) -- ~3 min on device
make -C tools/ufs_bench android NDK="$ANDROID_NDK_HOME"
bash tools/ufs_bench/run_ufs_bench.sh                                  # hot pass
bash tools/ufs_bench/run_ufs_bench.sh --load-mode both --load-seconds 60 \
    --sustained-seconds 1800 --throttle-threshold-c 40                 # post_load + sustained_load
# -> tools/ufs_bench/results/ufs_sweep.jsonl; feed hot QD>=4 median/1000 into the
#    calculator's flashGBps and QD1 p50 into flashLatUs

# 2. FastRPC bring-up (decisive unknown #3)
bash hexagon/build_skel.sh                      # -> hexagon/build/libs23_skel.so (v73, unsigned PD;
                                                #    qaic generates the ABI from skel/s23.idl;
                                                #    the name matches the generated s23_URI)
bash android/build_spike.sh                     # -> android/build/s23_spike (ARM64, generated stub)
bash android/deploy_spike.sh --parity           # -> DEVICE PARITY JSON + recorded unsigned_pd_rc

# 3. real-model baseline (decisive unknown #2 grounding) -- on a GPU box
bash tools/llama_baseline/run_baseline.sh \
    --model /path/to/Qwen4-35B-A3B-Q4_K_M.gguf \
    --bench /path/to/llama.cpp/build/bin/llama-bench --backend cpu
```

## Known-broken-before-this-pass items (all fixed)

tracked x86 ELF; `make clean all` missing targets; `reproduce.sh` dirtying tracked files;
ufs_bench identical worker seeds; silent buffered-I/O fallback; fake "warm" thermal label;
nlat overflow; unchecked `pthread_create`; `fit_zipf` ID/rank bug; recorder sketch-quality
gates; JNI include-path bug; missing s23_open/close/call; nativeGemm on uninitialized
buffers; ring without rpcmem_init/atomics/bounds; skel without entry points/method table/
bounds checks/cycle counter; doc contradictions. See the `Phase 0..5` commit messages.
