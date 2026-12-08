# Implementation plan — from feasibility lab to an S23 Ultra engine

**Status:** approved (review verdict below), execution in progress on this branch.
**Basis:** end-to-end review of `bare-metal-npu-llm-engine.zip` (8 Dec 2026) and of the
attached `review-report.md`. Every check in the review was independently reproduced before
this plan was written: `npm ci` / `tsc` / `vite build` pass, the C prototype builds with
exactly one `-Wmisleading-indentation` warning, `bash prototype/run_demo.sh` reproduces the
determinism hash `617cd50133791b51` and the bundled mechanism metrics on a second host, and
every analytic figure in the review (8.6 tok/s decode, 58.7% hit, 234 MB/tok, 566 MB full-miss
token, 4.4 tok/s floor, 15.1 vs 17.1 tok/s ceilings, 318 tok/s prefill @2048, 6.1 s TTFT,
fold8 ≈ 22/520) was re-derived from `src/lib/model.ts` and matches.

## Review verdict: agree

The review is accurate, complete, and its recommendation is right. Summary of the agreement:

1. **Correct characterization.** The archive is a working host-side feasibility lab plus a
   static web report — not a working phone workflow. The mechanism results are real and
   deterministic; the target workflow (Android app, Hexagon skel, checkpoint loader, device
   numbers) does not exist yet.
2. **Correct feasibility reading.** Memory math is credible (18.1 GB routed + 11.5 GB Engram +
   ~2.3 GB dense at 4.5 bpw; ~3.2 GB cache ≈ 18% of experts). Decode is flash/DRAM-bound:
   ~8.6 tok/s under default S23 assumptions; 22 tok/s is not supported by this assumption set
   (DRAM ceiling ~17 tok/s even at 100% hits). Prefill is only fast with ≥2k-token chunks;
   the 22/520 figures come from the reverse-engineered `fold8` preset and are not validation.
3. **Correct bug list.** All of §4 verified in code: `dramCeilingTps` mislabeled (it includes
   current miss traffic, not the 100%-hit case), TTFT counts a final partial chunk as full,
   `flopsPerToken = 6e9` is optimistic (~3.32B active matrix weights → 6.64e9), the prefill
   overlap `0.15` factor is uncalibrated, `hitRate()` is an oracle cache while the prototype
   uses global LRU, `decode_hit_rate` counts in-flight as "did not stall", the "1.7 MB"
   determinism claim doesn't match the tested configs (smallest tested = 37 slots ≈ 3.94 MB),
   `run_demo.sh` loses its executable bit in ZIP exports, and the Engram geometry (10M×2048
   rows, one 4 KiB read per "row") is wrong versus the real packed 128-value rows
   (128 × 160,003,584) — the naive read pattern is ~64 KiB/token moved vs ~1.15 KiB useful.
4. **Small refinements (not disagreements).**
   * The TTFT partial-chunk bug is *conservative* (over-estimates TTFT) — fix it, but it does
     not weaken the report's argument.
   * Counting in-flight expert loads as "not stalled" is a defensible *overlap* metric; the fix
     is to expose ready/in-flight/demand splits and make tracked stall time the headline.
   * `fold8` lands at ~23 tok/s / ~511 tok/s in a re-run (≈ the quoted 22/520), consistent
     with "reverse-engineered to approximately reproduce".
   * The `sessions` parameter exists in `Params` but is unused by the math (minor dead code).

**Bottom line:** treat the project exactly as the review says — a good feasibility study and a
real mechanism prototype that justifies a focused spike, not an MVP and not evidence that the
phone workflow works.

## Pathway to realization (the review's §6, made executable)

The review's next steps in order, with what can be done *in this repository now* versus what
needs a device/SDK/checkpoint:

| Review step | Where | Status |
|---|---|---|
| 1. Fix the artifact (perms, README, tests, pinned sources, one-command repro) | this repo | **this plan, Phase 0/3** |
| 2. Measure the decisive phone parameters first | `tools/ufs_bench`, `tools/routing_trace`, `measurements/` | harness built here (Phase 4); runs on device |
| 3. Baseline on llama.cpp/ggml-hexagon before a custom engine | `IMPLEMENTATION_PLAN.md` gate below | policy adopted; needs device |
| 4. Validate fidelity with a tiny real Qwen4 checkpoint | `tools/routing_trace/record_routing.py`, parity harness | tooling here; needs checkpoint |
| 5. Minimum Hexagon slice (FastRPC, rpcmem, int4 GEMM, GDN step, parity) | `hexagon/`, `android/`, `tests/hexagon_parity/` | scaffold here (Phase 5); compiles under Hexagon SDK |
| 6. Only then the full streaming scheduler | P4/P5 after spike | gated on 2–5 |

### Decision gates (kill criteria, not just milestones)

* **Gate A (after P1 measurements):** if sustained 1.8 MB random-read UFS throughput at
  temperature is < 1.5 GB/s, or routing locality shows LRU hit rates < 40% at a 3 GB cache,
  the 8–10 tok/s decode story dies for 4.5 bpw — stop and re-scope (smaller model, more
  aggressive quant, or v81 hardware) before any kernel work.
* **Gate B (after llama.cpp baseline):** the custom engine must beat — or enable something
  ggml-hexagon cannot do (streamed experts + always-flash Engram) — by a stated margin
  (≥ 1.5× decode tok/s at equal RAM, or Engram support at all). Otherwise contribute upstream
  and stop.
* **Gate C (after Phase 5 spike):** if the int4→HMX GEMM + GDN step parity slice cannot hit
  ≥ 30% of HMX peak in the microbenchmark on v73, the compute story needs rework before the
  streaming scheduler is worth building.

## Work phases (execution order)

### Phase 0 — Repository & artifact repair *(review §6.1, §4-M5/M6/M7)*
- [x] Import the report + prototype into git with executable bits (`run_demo.sh`)
- [x] Root `README.md` with the accurate scope statement and working quickstart
      (`bash prototype/run_demo.sh` fallback documented)
- [x] `LICENSE` (MIT), `.gitignore` (weights, node_modules, dist)
- [x] `SOURCES.md` with pinned links for every external claim
- [x] `reproduce.sh`: one command = install + typecheck + unit tests + C regression + demo

### Phase 1 — Analytic model corrections *(review §4-H2, M9)*
- [x] `dramCeilingTps` split into `dramCeilingAllHitTps` (matches the "100% hits" label) and
      `dramCeilingCurrentTps` (old behavior); Hero/Calculator updated
- [x] TTFT: final partial chunk costed at its real size
- [x] `flopsPerToken` 6e9 → 6.64e9 (3.32B active matrix weights × 2 FLOPs)
- [x] Prefill overlap `0.15` → named `prefillResidualFraction`, documented as uncalibrated
- [x] `cacheEfficiency` parameter derates the oracle hit rate (LRU reality, calibrate from P1)
- [x] `dramFactor` parameter for mixed-precision DRAM traffic (Q4_K_M hint ≈ 1.7)
- [x] Engram geometry: 160,003,584 rows × 128 values, 72 B rows @ 4.5 bpw, 16 rows/token,
      page-granular reads → useful vs moved bytes and read-amplification (~57×) reported
- [x] UI language softened per §4-M9 ("not supported by the current assumption set",
      "plausible but unmeasured")

### Phase 2 — C prototype corrections *(review §4-H1, H3, M4, M8)*
- [x] `run_demo.sh`: `set -euo pipefail`, executable bit, plus a true 1.7 MB (16-slot floor)
      determinism config so the "1.7 MB or 400 MB" claim is honest
- [x] Misleading-indentation warning fixed; build is `-Werror` clean
- [x] JSON exposes `decode_ready_frac` / `decode_inflight_frac` / `decode_demand_frac`;
      stall seconds are the primary metric in the UI copy
- [x] Engram re-laid-out to real packed 128-value rows (68 B stride, page-straddling reads,
      16 rows/token) so read amplification and IOPS behave like the real tensor
- [x] README relabelled: "mechanism prototype", with the omitted structures enumerated
      (Hyper-Connections, sparse attention + indexer, real GDN gate/head mapping, MTP,
      vision, exact Engram table geometry)

### Phase 3 — Tests + CI *(review §6.1, M6)*
- [x] Vitest unit tests for the model (regression tests for every fixed bug)
- [x] `prototype/tests/regression.sh`: sanitizer build, `-Werror`, determinism across 5
      cache/prefetch/worker configs, mechanism-metric expectations, JSON well-formedness
- [x] GitHub Actions: web (typecheck + tests + build) and prototype (regression + demo) jobs

### Phase 4 — P1 measurement harness *(review §6.2 — "measure the decisive unknowns first")*
- [x] `tools/ufs_bench`: UFS 1.8 MB random-read benchmark (O_DIRECT, QD sweep via threads,
      JSON output; host-testable + adb driver for the phone, hot and thermal protocol)
- [x] `tools/routing_trace`: per-token expert-routing trace recorder (transformers sketch) and
      pure-Python extractor: popularity curve, Zipf fit, LRU vs oracle hit-rate curves
- [x] `measurements/`: JSON schema + written protocol for the three decisive measurements
      (UFS throughput at temperature, NPU-visible DRAM bandwidth, routing locality)

### Phase 5 — Minimum Hexagon slice scaffold *(review §6.5)*
- [x] `hexagon/skel/`: interface + skel source for PING, int4 expert GEMM, GDN step
      (compiles under Hexagon SDK 6.7; unsigned PD, VTCM budget documented)
- [x] `android/`: JNI bridge + rpcmem double-buffer ring header + Gradle/NDK build notes
- [x] `tests/hexagon_parity/`: host parity harness — reference int4 GEMM and GDN step vs
      float64 oracle with tolerances (runs in CI; the DSP kernels must match it)

### Phase 6 — After this repo (needs device / SDK / checkpoint)
- P1 device runs on an S23 Ultra (fill `measurements/`), then **Gate A**
- llama.cpp/ggml-hexagon text-only Qwen4 + Engram-offload baseline, then **Gate B**
- Tiny real-Qwen4 checkpoint fidelity run (Hyper-Connections, sparse attention, GDN gates,
  real Engram layout) via `tools/routing_trace/record_routing.py`
- Phase 5 spike compiled with the Hexagon SDK and run on device, then **Gate C**
- Only then: the P4/P5 streaming scheduler (UDMA double-buffered experts, spec-prefetch
  budget, Engram hot-row cache, thermal governor)

## Why this order

The review's central insight is that **the decisive unknowns are physical, not architectural**:
routing locality, NPU-visible DRAM bandwidth, sustained UFS random reads at temperature, and
LMK/thermal behaviour. More calculator work cannot resolve them; only measurements can. The
prototype already validated the mechanisms, so the next engineering dollars go to (a) making
the artifact reproducible and honest, (b) building the measurement harness, and (c) the
smallest possible Hexagon slice with numerical parity — in that order, with kill criteria.

## Execution notes (deltas introduced by the fixes)

Applying the review's corrections shifts some headline numbers; the deltas are intended and
each traces to a named fix:

* **Prefill @2048: 318 → ~288 tok/s.** The review's 318 used the optimistic `flopsPerToken =
  6e9`; with the corrected 6.64e9 (3.32B active matrix weights) the same model predicts
  ~288 tok/s. Decode ~8.6 tok/s (ideal cache) is unchanged by that fix; with the new
  `cacheEfficiency = 0.9` default the S23 preset shows ~7.7 tok/s.
* **DRAM ceiling: one number → two.** `dramCeilingAllHitTps` (~17 tok/s) is the true 100%-hit
  ceiling the old label promised; `dramCeilingCurrentTps` (~15 tok/s) is the old number with
  its corrected meaning.
* **Engram I/O card now reports read amplification** (~57× naive at 4.5 bpw) instead of a
  single "4 KiB per row" figure, matching the real packed-row layout.
* **Prototype token hashes changed** (`617cd50133791b51` → `44f009dfe44072a6`): the Engram
  re-layout changes the synthetic math, and the build recipe is now canonical `-O2` without
  `-ffast-math`/`-march=native` so the hash and mechanism metrics reproduce on any host.
* **LeakSanitizer found one real leak** (`prm` buffer in `main`) the original review's
  sanitizer pass missed; fixed and now covered by `prototype/tests/regression.sh`.
* **`decode_hit_rate` semantics** kept (resident-or-overlapped) but the split
  (`decode_ready_frac` / `decode_inflight_frac` / `decode_demand_frac`) is now reported and
  the ready/in-flight split is explicitly documented as timing-dependent (only its invariant
  is regression-tested); stall seconds remain the ground-truth metric.

## Execution notes (review-fix pass, Phases 0–5)

The `github-repo-review.md` §9 minimum-work list was implemented as five phase commits
(`76ae789`…`16c84a4` + hygiene amend). Behavior-relevant deltas:

* **`fit_zipf` changed** (expert-ID-as-rank bug): the fitted `s` of any trace whose
  popularity ordering differed from ID ordering was wrong (strongly skewed traces could fit
  `s ≈ 0`). The fit now sorts counts by popularity; recorded analyses are invariant under
  expert-ID permutation. Re-extract old traces before trusting their `zipf_s`.
* **ufs_bench seeds changed**: each worker now draws from `base + 7919*i`, so queue-depth
  runs issue independent random reads. Host MB/s numbers move slightly vs the old
  correlated runs; nothing on device has been measured yet either way.
* **ufs_bench is now strict**: `--direct 1` fails instead of silently going buffered. The
  adb flow always uses the ARM64 `ufs_bench.android` (verified via readelf before push) and
  rejects any result with `direct != 1`.
* **Thermal labels are truthful**: `post_load`/`sustained_load` passes only exist after real
  on-device load (the `--thermal-load` generator with a validated JSON completion record, or
  `--device-load-cmd` via adb shell only), and `throttled` only when `--throttle-threshold-c`
  is set and the measured battery temperature met it (criterion recorded); the old
  always-"warm" mislabel is gone.
* **Trace format gained a metadata row** (`meta.experts/layers/topk/model/revision`) and a
  per-token `phase` field (`prefill`/`decode`); `extract_routing.py` refuses non-40-layer
  traces unless `--expected-layers` overrides. Old traces without `meta` still load (the
  expert count then falls back to `1 + max ID`, which undercounts never-firing experts —
  re-record with `record_routing.py` to fix).
* **The FastRPC spike now has real, host-tested dispatch** (bounds/alignment/shape checks,
  real cycle counter, method table, fixtures); see `DEVICE_READINESS.md` for the exact
  device blockers and the S23 command sequence. No HVX/HMX claim exists anywhere.
* **A llama.cpp baseline runner exists** (`tools/llama_baseline/`, pinned commit
  `7b9a6d7ec0d2`, flags verified against its README) with CPU-fallback detection; zero real
  numbers are recorded yet.
