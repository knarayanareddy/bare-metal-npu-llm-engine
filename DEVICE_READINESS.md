# DEVICE_READINESS.md — what is proven, what is not, and the exact blockers

Last updated: 2026-12-08 (after PR 4: evidence gates; see git log).

**Verdict: host-ready only.** Everything below is evidence-backed. Nothing is marked
device-ready without a build AND (where possible) a run on hardware, per the brief.

## Readiness evidence model

Each item carries four INDEPENDENT columns that must never be collapsed into one
"works" checkbox, plus the evidence path. Allowed transitions (each requires its own
artifact):

| column | meaning | who provides it |
|---|---|---|
| **Host tested** | the local command passed on a dev machine or CI | anyone; CI runs it per push |
| **Android built** | a real NDK build produced an AArch64 artifact | CI `ndk-build` job (or `bash android/build_spike.sh --ndk`) |
| **Hexagon built** | a real SDK build produced a v73 artifact | self-hosted `hexagon-sdk-build` job (licensed SDK) or the maintainer |
| **Device run** | the artifact ran on the identified S23 and raw logs/JSON were archived | self-hosted `s23-device` job or the maintainer (`deploy_spike.sh --parity`) |

Evidence paths: CI run URLs / uploaded artifacts, or `measurements/evidence/<utc>-<commit>/`
(raw stdout/stderr/logcat + `evidence.json`, indexed in `measurements/evidence/REPORT.md`).
Every device claim links to raw evidence; the evidence JSON is an index over raw files,
never a substitute for them. "DEVICE PARITY: PASS" requires the strict gate
(`tools/strict_parity_gate.py`): rc=0, nonzero cycle counts, parity errors within
threshold.

## Verification matrix

| item | Host tested | Android built | Hexagon built | Device run | evidence / exact blocker |
|---|---|---|---|---|---|
| Host prototype (C, deterministic, regression) | **YES** | — | — | — | `bash prototype/tests/regression.sh` green; canonical hash `44f009dfe44072a6` |
| Web report (typecheck, vitest, build) | **YES** | — | — | — | `npm run typecheck && npm test && npm run build` (CI `web`) |
| `reproduce.sh` (idempotent) | **YES** | — | — | — | passes, `git status` clean (CI `prototype`) |
| ufs_bench host build + smoke + safety props | **YES** | — | — | — | `make -C tools/ufs_bench clean all`, `smoke_test.sh`, `tests/mock_adb_test.sh` (CI `tools`) |
| ufs_bench **on the S23** | **YES** (host) | **YES** (NDK `ufs_bench.android`) | — | **NO** | host: CI `tools`. Device run blocked: needs adb + phone; exact blocker `run_ufs_bench.sh: no authorized adb device`. On-device records go to `tools/ufs_bench/results/` + evidence dir |
| Routing extractor (Zipf fix, guards) | **YES** | — | — | — | 11 unit tests incl. ID-permutation invariance (CI `tools`) |
| Routing recorder on a real Qwen4 checkpoint | **NO** | — | — | — | needs GPU + checkpoint + `requirements-optional.txt`; exact blocker: no GPU/checkpoint |
| Skel dispatch logic (bounds, fixtures, cycles, IDL method contract) | **YES** | — | — | — | `tests/hexagon_parity/skel_host_test` + `parity_test` green (CI `hexagon-parity`); spike `--local --parity` gemm/gdn err 0.0 (CI `android-host`) |
| Generated IDL ABI (s23.idl = single source of truth) | **YES** | **YES** (stub compiles with pinned NDK) | — | — | CI `qaic-generation` builds QAIC from public source (`tools/build_qaic_public.sh`), generates `s23.h/s23_stub.c/s23_skel.c`, checks the contract, compiles `s23_impl.c` against the generated header; CI `ndk-build` compiles the generated stub for aarch64. `no_manual_abi_test.sh` keeps the ban list green |
| Android CLI + JNI built with the NDK | **YES** (host syntax/parity) | **YES** (AArch64 artifacts, local-reference backend) | — | — | CI `ndk-build` uploads `s23_spike` + `libs23_jni.so` (AArch64-verified). The device backend build needs the SDK's `libcdsprpc.so` (Hexagon SDK) — see next row |
| FastRPC device build (generated stub + `libcdsprpc`) | **YES** (host contract) | **NO** | **NO** | **NO** | exact blockers (any one suffices): `ANDROID_NDK_HOME is not set` / `HEXAGON_SDK_ROOT is not set` / `qaic not found` (`android/build_spike.sh`), `Hexagon SDK 6.7 is not installed` (`hexagon/build_skel.sh`). CI `hexagon-sdk-build`/`s23-device` run only on dispatched self-hosted runners and report SKIPPED otherwise |
| rpcmem shared buffers | **YES** (shim) | **NO** | — | **NO** | `tests/rpcmem_buffer_host_test.c` + `tests/fastrpc_ring_host_test.c` green against the explicit shim (real API signatures, allocator pairing). Real rpcmem fds/mapping = UNVERIFIED until a device run reports `buffer_kind:"rpcmem"` |
| Unsigned-PD offload on stock S23 | **YES** (probe logic) | — | — | **NO** | probe = `remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE, CDSP_DOMAIN_ID)` at spike start, return code recorded; refusal stops the run (exit 5). adb-shell success does NOT imply an ordinary app UID has the same permission; a stock-policy refusal is a firmware-policy blocker to document (no root/remount) |
| Spike parity **running on the S23 (cDSP v73)** | **YES** (local parity) | — | — | **NO** | `android/deploy_spike.sh --parity` is the harness (artifact gate → ping → parity → evidence JSON). Needs the two builds above + an authorized adb device. Raw outputs land in `measurements/evidence/` |
| Spike APK (JNI + app-UID probe) | **YES** (JNI contract, XML, syntax) | **NO** (gradle build needs SDK+NDK on a workstation) | **NO** | **NO** | `android/tests/jni_contract_test.sh` pins Kotlin↔JNI symbol names; `./gradlew assembleDebug` + `android/deploy_app.sh` run on a workstation. App-UID FastRPC/unsigned-PD is answered ONLY by the app run (`nativeOpen` result); a refusal is recorded as `FASTRPC_UNAVAILABLE_APP_UID` — supported paths: QNN/llama.cpp Snapdragon backend or a test device. No root/remount |
| HVX/HMX kernels | n/a | n/a | n/a | n/a | **NOT IMPLEMENTED** — op bodies are labeled `REFERENCE_ONLY` scalar kernels; no acceleration claim exists |
| llama.cpp real-model baseline | **YES** (mock) | — | — | — | `tools/llama_baseline/tests/mock_bench_test.sh`; real run UNVERIFIED (no GPU/checkpoint; pin `7b9a6d7ec0d29416186e768d3e8c3800f7f06821`) |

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
bash tools/device_preflight.sh --out /tmp/preflight.json   # read-only inventory; re-runnable
bash hexagon/build_skel.sh                      # -> hexagon/build/libs23_skel.so (v73, unsigned PD;
                                                #    qaic generates the ABI from skel/s23.idl;
                                                #    the name matches the generated s23_URI)
bash android/build_spike.sh                     # -> android/build/s23_spike (ARM64, generated stub)
bash android/deploy_spike.sh --parity           # staged: artifact gate -> push -> PING -> parity,
                                                # evidence JSON + raw logs under measurements/evidence/
                                                # exit 5 = unsigned PD refused (record the rc; no root),
                                                # exit 4 = parity failed (strict gate), exit 3 = ping failed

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

## Phases 6–7 status (brief PRs 6–7, host-tested skeletons + gates)

- **llama.cpp Android/HTP baseline tooling** (`tools/llama_baseline/`) is complete and
  host-tested: pinned-pin build recipe verified against the pinned `ggml-hexagon`
  sources, device runner with SHA-256/quant/ctx/session provenance + device identity,
  CPU-fallback rejection (rows without Hexagon/HTP in `backends` are rejected or
  explicitly labeled), Gate B quality corpus. **All on-device runs UNVERIFIED** (no
  Hexagon SDK/NDK/checkpoint/device in the build sandbox); exact commands are recorded
  in `tools/llama_baseline/README.md`.
- **Kernel layer (brief PR 7)**: explicit `kernel` selector (`scalar|hvx|hmx`) recorded
  in the request AND response headers (`s23_iface.h`); an unavailable backend is a hard
  `S23_ERR_KERNEL` — there is no silent-fallback path. HVX dequant + HMX GEMM
  interfaces carry real shape/alignment rejection gates and explicit not-implemented
  behavior while their bodies are skeletons. The dequantization contract is locked
  against `ref_dequant_row` (all 16 nibble values, scale edge cases, group boundaries)
  in `tests/hexagon_parity/kernel_contract_test.c`.
- **GDN full parity fix**: the parity comparison now covers EVERY `nh*dk` output and
  ALL `nh*dk*dk` state elements (the early-`break` partial check is removed) across
  multiple heads/dimensions/decay gates and >=2 consecutive steps, with planted-error
  regressions proving mismatches in the last output element, the last state element,
  and a second head's state are all detected.
- **UNVERIFIED until device evidence exists**: HVX/HMX kernel bodies (intrinsics ports),
  v73 tile shapes and VTCM constants (must come from SDK documentation with provenance),
  every device microbench number, and Gates A/B/C measurements. Per the brief, Gate C
  (int4/HMX + GDN >= 30% of v73 HMX peak, with measurement method + raw evidence) is
  evaluated before any full-runtime work; the scalar reference path remains available
  and tested.

## Phase 8 status (brief PR 8: runtime skeleton, host-tested gates)

- **GGUF loader + pinned Qwen4 text-only contract** (`runtime/`): a minimal
  read-only GGUF reader and the model validator enforce the brief's fail-closed
  gates — unsupported architecture, missing Engram tensor (a missing table FAILS,
  it never silently disables Engram), wrong tensor layout, quantization mismatch
  (pinned `int4_g64_bf16` = int4 + bf16 group-64 scales), and explicit rejection
  of vision/MTP tensors (out of scope). Unset pinned fields (`S23_PIN_UNVERIFIED`)
  fail closed rather than guessing numbers. Provenance hashes (SHA-256, verified
  against FIPS known-answer vectors) record model/tensor identity.
- **Runtime modules (brief 8.2)** as host-testable skeletons: ModelRepository
  (validation + hashes; never downloads), Scheduler (LRU + byte accounting;
  in-flight prefetch is NEVER counted cache-resident), Backend interface
  (cpu_reference / hexagon_scalar / hexagon_hvx / hexagon_hmx with explicit
  capability + selection result and no silent fallback), Tokenizer seam (the
  pinned llama.cpp tokenizer only; every entry fails explicitly until it is
  linked — no hand-written tokenizer exists in this repo).
- **UNVERIFIED until real checkpoint + device runs** (the brief's 8.3/8.4
  acceptance items): tiny-real-checkpoint load, greedy token match vs the
  llama.cpp baseline, logits tolerance runs, Engram rows actually read on
  device, prefill/decode on the S23, TTFT/tok/s/memory/UFS/thermal archives,
  baseline comparison. Vision/MTP remain out of scope by design.
