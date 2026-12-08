# llama_baseline — the real-model llama.cpp baseline (review §7 / brief Phase 4)

The repo's web prototype computes hypotheses from fixed numbers. This tool records what a
real model actually does with **llama.cpp** on **your** machine and **your** checkpoint, so
the calculator's `measuredTps` and the Gate-A comparisons get grounded values. It never
downloads a checkpoint (pass `--model`), and every flag is verified against the pinned
llama.cpp docs — nothing is guessed.

## Pinned llama.cpp

```
commit 7b9a6d7ec0d29416186e768d3e8c3800f7f06821  (master, 2026-12-08)
```

Build it yourself (`cmake -B build && cmake --build build --target llama-bench`) and pass
the binary with `--bench`. The build commit is also echoed by llama-bench itself in every
JSON row (`build_commit`), so recorded results are self-describing.

## Flag provenance

Every flag used by `run_baseline.sh`, verified against
`tools/llama-bench/README.md` at the pinned commit (usage block + Output-formats section):

| flag | used as | verified meaning |
|---|---|---|
| `-m, --model` | `--model PATH` | model filename (user-supplied GGUF) |
| `-p, --n-prompt` | `-p 2048` (default; `--n-prompt`) | prompt-processing test size (prefill) |
| `-n, --n-gen` | `-n 256` (default; `--n-gen`) | text-generation test size (decode) |
| `-t, --threads` | `-t N` (`--threads`) | thread count |
| `-ngl, --n-gpu-layers` | `-ngl 0` (cpu) / `-ngl -1` (gpu) | layers on GPU; `-1` = all, `0` = CPU only |
| `-r, --repetitions` | `-r 3` (`--reps`) | repetitions per test (averaged) |
| `-o, --output` | `-o jsonl` | JSONL result rows (fields: build_commit, backends, model_type, model_size, avg_ts, stddev_ts, ...) |
| `--list-devices` | preflight | lists available devices (recorded as metadata) |

## CPU-fallback detection

llama-bench's JSON reports the backend that **actually ran** in `backends` (e.g. `CPU`,
`CUDA`, `Vulkan`). If you request `--backend vulkan` and the run lands on CPU, the script
**fails with an explicit error** and records nothing. `--allow-cpu-fallback` records the
rows anyway with `fallback_detected: true` — a GPU measurement that silently fell back to
CPU is never recorded as a GPU number.

## Usage

```bash
bash tools/llama_baseline/run_baseline.sh \
  --model /path/to/your-Qwen4-35B-A3B-Q4_K_M.gguf \
  --bench /path/to/llama.cpp/build/bin/llama-bench \
  --backend cpu --threads 8            # honest CPU number (the S23 comparison base)
# -> measurements/llama_baseline.<ts>.json
```

Options: `--n-prompt`/`--n-gen`/`--reps` tune the workload; `--sha256` hashes the model
file (slow for 20 GB, off by default — `model_bytes` and llama-bench's `model_size` are
always recorded); `--out` names the output file.

The output JSON is `{"meta": {...provenance, pin, model, device list, fallback flag...},
"results": [ ...raw llama-bench JSONL rows... ]}`. Copy `avg_ts` of the `n_gen` rows into
the calculator's `measuredTps` and compare against Gate A in `IMPLEMENTATION_PLAN.md`.

## UNVERIFIED here

This environment has no GPU, no llama.cpp build, and no checkpoint: the tool itself is
`bash -n`-clean and its parsing/fallback logic is mock-tested
(`tests/mock_bench_test.sh`), but **no real baseline number has been recorded yet**. The
first real-model run is still outstanding (see `DEVICE_READINESS.md`).

## Android/HTP baseline (brief PR 6) -- reproduce recipe

The Android leg lives in this same system (same schema `llama-baseline`, same pin, same
CPU-fallback rules). Status: **UNVERIFIED until a maintainer runs it** -- no Hexagon
SDK/NDK/device exists in the development environment; every command and field below is
exact so the run IS reproducible.

```bash
# 1. build llama-bench for Android with the Snapdragon/HTP backend at the pinned commit
git -C /path/to/llama.cpp checkout 7b9a6d7ec0d29416186e768d3e8c3800f7f06821
export ANDROID_NDK_HOME=... HEXAGON_SDK_ROOT=...   # SDK 6.7
bash tools/llama_baseline/build_android_baseline.sh /path/to/llama.cpp
#    the recipe (v73 flags, hexagon-clang, SDK include/link lines) is VERIFIED against
#    the pinned ggml/src/ggml-hexagon/{CMakeLists.txt,htp/CMakeLists.txt,
#    htp/cmake-toolchain.cmake}; the script re-checks the pin and refuses any other
#    commit. A CPU-only build is never substituted silently.

# 2. run + record (CPU/HTP fallback is detected and rejected unless labeled)
bash tools/llama_baseline/run_android_baseline.sh \
    --model /path/Qwen4-35B-A3B-Q4_K_M.gguf \
    --tokenizer /path/ggml-vocab.gguf \
    --engram /path/engram.bin --quant Q4_K_M \
    --ctx 4096 --sessions 1 --quality \
    --bench-android ./llama-bench.android
#    records: model/tokenizer/engram SHA-256, quantization, ctx, sessions, device
#    identity (serial/model/SoC/fingerprint), prefill+decode tok/s, the JSONL
#    `backends`+`build_commit` fields, and the quality prompt corpus
#    (quality_prompts.txt) for the Gate B comparison. Nothing is auto-downloaded.

# 3. CPU comparison number (explicitly separate from the HTP row)
bash tools/llama_baseline/run_baseline.sh --model ... --bench /host/llama-bench \
    --backend cpu --threads 8 --sha256 --quant Q4_K_M --tokenizer ...
```

**Gate B:** evaluate BEFORE major custom-runtime work -- beat this baseline (prefill,
decode, quality on the fixed prompt set) or enable a capability it lacks; otherwise
upstream to llama.cpp and stop. HTP and CPU rows are always labeled separately; a
fallback row is never recorded as an HTP number.
